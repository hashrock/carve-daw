#include "UtauSinger.h"
#include "InstrumentData.h"
#include "voice/VocalScore.h"

#include "voice/SungPitch.h"

namespace carve::plugins
{

namespace
{
    // A note that is no longer in the song keeps its audio this long, so an
    // undo straight after an edit plays at once instead of synthesising again.
    constexpr double keepUnwantedMs = 20000.0;

    // A snippet let go of is freed only after this long with nothing reading
    // it: the audio thread looks a snippet up and then marks it as playing,
    // and this is what makes that window harmless.
    constexpr double retireGraceMs = 5000.0;

    double nowMs()  { return juce::Time::getMillisecondCounterHiRes(); }

}

UtauSinger::UtauSinger (std::shared_ptr<UtauKernel::Shared> sharedToFill) : shared (std::move (sharedToFill))
{
    jassert (shared != nullptr);
    startTimer (2000);
}

std::shared_ptr<UtauSinger> UtauSinger::forKey (const juce::String& key)
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (auto kept = LiveShared::findObject<UtauSinger> (key))
        return kept;

    auto made = std::make_shared<UtauSinger> (LiveShared::obtain<UtauKernel> (key));
    LiveShared::addObject (key, made);
    return made;
}

UtauSinger::~UtauSinger()
{
    stopTimer();
    flushTimer.stopTimer();
    renderState->pending -= (int) queued.size();
}

//==============================================================================
// The worker threads. One pool for every singer: a song with three vocal parts
// should not start nine threads, and a synthesis is the same work whoever
// asked for it.
namespace
{
    juce::ThreadPool& renderPool()
    {
        static juce::ThreadPool pool (juce::ThreadPoolOptions{}
                                          .withThreadName ("Carve UTAU")
                                          .withNumberOfThreads (juce::jlimit (1, 4, juce::SystemStats::getNumCpus() - 1)));
        return pool;
    }
}

bool UtauSinger::waitForRenders (int timeoutMs)
{
    if (juce::MessageManager::existsAndIsCurrentThread())
        flushQueued();

    const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;

    while (renderState->pending.load() > 0)
    {
        if (juce::Time::getMillisecondCounter() > deadline)
            return false;

        juce::Thread::sleep (5);
    }

    return true;
}

juce::String UtauSinger::getLastRenderError() const
{
    const juce::ScopedLock sl (renderState->errorLock);
    return renderState->lastError;
}

//==============================================================================
void UtauSinger::setVoicebank (const juce::File& folder)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (folder == juce::File())
    {
        if (bank != nullptr || loadError.isNotEmpty())
        {
            bank.reset();
            loadError = {};
            dropAllSnippets();
        }

        return;
    }

    // The bank in use, unless the folder changed or its files have had time
    // to: looking means listing every folder of the bank -- thousands of
    // recordings, on a big one -- and this is asked on every resync, which
    // a note drag makes on every pointer move. On an iPad that look cost a
    // sixth of a second a singer. So it is made at most every so often, and
    // never while playing, where a stall is heard as well as felt.
    if (bank != nullptr && folder == bankFolder
         && (transportPlaying() || nowMs() - lastBankCheckMs < bankRecheckMs))
        return;

    juce::String error;
    auto loaded = voice::Voicebank::loadShared (folder, error);
    bankFolder = folder;
    lastBankCheckMs = nowMs();

    if (loaded == bank && error == loadError)
        return;

    bank = loaded;
    loadError = error;
    dropAllSnippets();

    // An English bank's words are looked up in the pronouncing dictionary,
    // compiled in; read into a table the first time a word is.
    if (bank != nullptr && bank->isArpasing())
        useEnglishDictionary();

    // The live-note recording, read now rather than on the first key press.
    // The one it replaces stays alive while a held key still reads it.
    std::shared_ptr<const voice::RawSample> sample;

    if (bank != nullptr)
        if (auto* entry = bank->getPreviewEntry())
        {
            juce::String sampleError;

            if (auto raw = voice::readRawSample (*entry, sampleError))
                sample = std::make_shared<const voice::RawSample> (std::move (*raw));
        }

    getShared().publishLiveRecording (sample);
    getShared().liveSample.publish (std::move (sample));
}

void UtauSinger::dropAllSnippets()
{
    ++preparedEpoch;
    lastPassResults.clear();
    thisPassResults.clear();

    for (auto& [id, slot] : slots)
        retire (id);

    slots.clear();
    idsByKey.clear();
}

void UtauSinger::retire (int id)
{
    const auto it = slots.find (id);

    if (it == slots.end())
        return;

    table[(size_t) id].store (nullptr);
    it->second.snippet->wanted.store (false);   // not synthesised if it has not started yet
    retired.push_back ({ it->second.snippet, nowMs() });
}

void UtauSinger::beginPreparing()
{
    ++generation;
    lastPassMs = nowMs();
    passNotes = 0;
    thisPassResults.clear();
}

std::uint64_t UtauSinger::fingerprintOf (const NoteContext& c)
{
    std::uint64_t h = 1469598103934665603ull;

    auto mix = [&h] (std::uint64_t v)
    {
        h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    };

    auto mixTime = [&] (double sec) { mix ((std::uint64_t) std::llround (sec * 1.0e6)); };   // to the microsecond
    auto mixTiming = [&] (const Timing& t) { mix ((std::uint64_t) (t.consonant + 1000)); mix ((std::uint64_t) (t.preutterMs + 1000));
                                             mix ((std::uint64_t) (t.overlapMs + 1000)); };

    mix ((std::uint64_t) c.lyric.hashCode64());
    mix ((std::uint64_t) c.pitch);
    mix ((std::uint64_t) c.colour);
    mix ((std::uint64_t) c.velocity);
    mixTime (c.lengthSec);
    mixTiming (c.timing);
    mix ((std::uint64_t) (c.vibrato + 1000));
    mix ((std::uint64_t) (c.portamentoMs + 1000));

    mix (c.hasPrevious ? 1u : 0u);

    if (c.hasPrevious)
    {
        mix ((std::uint64_t) c.previousLyric.hashCode64());
        mix ((std::uint64_t) c.previousPitch);
        mixTime (c.previousLengthSec);
    }

    mix (c.hasNext ? 1u : 0u);

    if (c.hasNext)
    {
        mix ((std::uint64_t) c.nextLyric.hashCode64());
        mix ((std::uint64_t) c.nextPitch);
        mix ((std::uint64_t) c.nextColour);
        mixTime (c.nextStartSec);
        mixTiming (c.nextTiming);
        mix ((std::uint64_t) (c.nextPortamentoMs + 1000));
    }

    mix (c.phones ? 1u : 0u);

    if (c.phones)
    {
        auto mixPhone = [&] (const voice::arpasing::Phone& p)
        {
            mix ((std::uint64_t) p.previous.hashCode64());
            mix ((std::uint64_t) p.symbol.hashCode64());
            mix ((std::uint64_t) p.alias.hashCode64());
            mixTime (p.anchorMs / 1000.0);
            mix (p.holds ? 1u : 0u);
        };

        mix ((std::uint64_t) c.phones->phones.size());

        for (const auto& p : c.phones->phones)
            mixPhone (p);

        for (const auto* p : { &c.phones->before, &c.phones->after })
        {
            mix (p->has_value() ? 1u : 0u);

            if (*p)
                mixPhone (**p);
        }
    }

    mix (c.pitchBefore ? (std::uint64_t) (*c.pitchBefore + 1) : 0u);
    mix (c.pitchAfter ? (std::uint64_t) (*c.pitchAfter + 1) : 0u);
    mix (c.drawnPitch ? c.pitchFingerprint : 0u);
    return h;
}

// The slot a context had last pass, kept for this one -- what prepare() does
// when it finds the key, without having to build the key.
bool UtauSinger::reuseSlot (int id)
{
    const auto it = slots.find (id);

    if (it == slots.end())
        return false;

    auto& slot = it->second;
    slot.generation = generation;
    slot.unwantedSinceMs = 0.0;
    slot.snippet->wanted.store (true);

    if (slot.snippet->skipped.exchange (false))
        submit (slot.snippet, slot.request);

    return true;
}

// Every snippet a note had last pass, kept for this one, or nothing kept:
// a note half there would sing without its VC.
bool UtauSinger::reuse (const Prepared& result)
{
    if (slots.find (result.id) == slots.end())
        return false;

    for (const auto& piece : result.more)
        if (slots.find (piece.id) == slots.end())
            return false;

    reuseSlot (result.id);

    for (const auto& piece : result.more)
        reuseSlot (piece.id);

    return true;
}

UtauSinger::Prepared UtauSinger::prepare (const NoteContext& note)
{
    JUCE_ASSERT_MESSAGE_THREAD
    ++passNotes;

    if (bank == nullptr)
        return {};

    const auto fingerprint = fingerprintOf (note);

    for (auto* results : { &thisPassResults, &lastPassResults })
        if (const auto it = results->find (fingerprint); it != results->end() && reuse (it->second))
        {
            const auto kept = it->second;
            thisPassResults[fingerprint] = kept;
            return kept;
        }

    const auto prepared = prepareAfresh (note);

    if (prepared.id >= 0)
        thisPassResults[fingerprint] = prepared;

    return prepared;
}

UtauSinger::Prepared UtauSinger::prepareAfresh (const NoteContext& note)
{
    voice::utau::NoteInput input;
    input.lyric = note.lyric;
    input.pitch = note.pitch;
    input.colour = note.colour;
    input.lengthMs = note.lengthSec * 1000.0;
    input.timing = note.timing;
    input.hasPrevious = note.hasPrevious;
    input.previousLyric = note.previousLyric;
    input.previousLengthMs = note.previousLengthSec * 1000.0;
    input.hasNext = note.hasNext;
    input.nextLyric = note.nextLyric;
    input.nextPitch = note.nextPitch;
    input.nextColour = note.nextColour;
    input.nextStartMs = note.nextStartSec * 1000.0;
    input.nextTiming = note.nextTiming;
    input.phones = note.phones;

    // Where each recording sits: voice::utau, which the piano roll's phoneme
    // band draws from too.
    const auto layout = voice::utau::layoutNote (*bank, input);

    if (! layout.main)
        return {};

    // A part as a request: its recording, entered where the note asks, and
    // sung on the note's line by the voice.
    auto requestFor = [&] (const voice::utau::Part& part)
    {
        voice::NoteRender request;
        request.entry = part.entry;
        request.entry.preutterMs = part.askedPreutterMs / part.stretch;
        request.consonantStretch = part.stretch;
        request.preutterMs = part.preutterMs;
        request.anchorMs = part.anchorMs;
        request.lengthMs = juce::jmax (10.0, part.preutterMs + part.endMs - part.anchorMs);
        request.fadeInMs = part.fadeInMs;
        request.fadeOutMs = juce::jmin (part.fadeOutMs, request.lengthMs);
        request.targetHz = voice::hzForMidiNote (note.pitch);

        if (note.hasPrevious)
            request.fromHz = voice::hzForMidiNote (note.previousPitch);

        request.gain = (float) note.velocity / 100.0f;
        request.gender = style.gender;
        request.breath = style.breath;
        request.brightness = style.brightness;
        request.modulation = style.modulation;
        request.normalize = style.normalize;
        request.vibrato = juce::jlimit (0.0, 100.0, style.vibrato + note.vibrato);
        request.vibratoRate = style.vibratoRate;
        request.portamentoMs = juce::jlimit (0.0, 200.0, style.portamento + note.portamentoMs);
        request.snap = style.snap;
        request.overshoot = style.overshoot;
        request.scoop = style.scoop;
        request.noteLengthMs = input.lengthMs;

        if (note.pitchBefore)
            request.beforeMidi = (double) *note.pitchBefore;

        if (note.pitchAfter)
            request.afterMidi = (double) *note.pitchAfter;

        // Into the next note when it follows on: the line hands over to its
        // glide (and the dip before a step up) where the roll's does.
        if (note.hasNext)
        {
            request.nextHz = voice::hzForMidiNote (note.nextPitch);
            request.nextStartMs = input.nextStartMs;
            request.nextGlideMs = juce::jlimit (0.0, 200.0, style.portamento + note.nextPortamentoMs);
        }

        return request;
    };

    auto request = requestFor (*layout.main);
    std::uint64_t pitchHash = 0;
    fillDrawnPitch (request, note, layout.main->anchorMs / 1000.0, pitchHash);

    Prepared prepared;
    prepared.id = snippetFor (keyOf (request, pitchHash), request);
    prepared.leadSec = -layout.main->startMs() / 1000.0;

    if (prepared.id < 0)
        return {};

    if (layout.vc)
    {
        // It glides into the next note as the line does (and as the next
        // note's own sound does, so the two meet on the same pitch).
        auto part = requestFor (*layout.vc);

        std::uint64_t partHash = 0;
        fillDrawnPitch (part, note, layout.vc->anchorMs / 1000.0, partHash);

        if (const auto id = snippetFor (keyOf (part, partHash), part); id >= 0)
            prepared.more.push_back ({ id, layout.vc->startMs() / 1000.0 });
    }

    // An ARPAsing or Korean bank's further steps through the word, each on the
    // note's line where it falls.
    for (const auto& piece : layout.more)
    {
        auto part = requestFor (piece);
        std::uint64_t partHash = 0;
        fillDrawnPitch (part, note, piece.anchorMs / 1000.0, partHash);

        if (const auto id = snippetFor (keyOf (part, partHash), part); id >= 0)
            prepared.more.push_back ({ id, piece.startMs() / 1000.0 });
    }

    return prepared;
}

// The drawn pitch, read every pitchStepMs of the output: none at all when
// nothing is drawn near the note, so it keeps its snippet. anchorSec is
// where the output's preutterance point falls from the note's start.
void UtauSinger::fillDrawnPitch (voice::NoteRender& request, const NoteContext& note, double anchorSec,
                                 std::uint64_t& pitchHash) const
{
    pitchHash = 0;

    if (! note.drawnPitch)
        return;

    const auto steps = (size_t) std::ceil (request.lengthMs / voice::NoteRender::pitchStepMs) + 1;
    const auto windowEnd = pitchWindowEndSec (note);
    bool any = false;
    request.pitchCents.resize (steps);

    for (size_t i = 0; i < steps; ++i)
    {
        const auto sec = ((double) i * voice::NoteRender::pitchStepMs - request.preutterMs) / 1000.0 + anchorSec;
        const auto inWindow = sec >= -pitchLookBehindSec && sec <= windowEnd;
        const auto cents = inWindow ? (float) (note.drawnPitch (sec) * 100.0) : 0.0f;
        request.pitchCents[i] = cents;

        // To the cent in the key: closer than that is not heard.
        const auto rounded = (std::int64_t) std::lround (cents);
        any = any || rounded != 0;
        pitchHash = (pitchHash ^ (std::uint64_t) rounded) * 1099511628211ull;
    }

    if (! any)
    {
        request.pitchCents.clear();
        pitchHash = 0;
    }
}

// Everything the audio depends on, so the same note in the same place finds
// the snippet it already has. The glide only happens from a note before,
// and the vibrato rate only matters with a vibrato: a note without them
// keeps its snippet when they change.
juce::String UtauSinger::keyOf (const voice::NoteRender& request, std::uint64_t pitchHash) const
{
    const auto glides = request.fromHz.has_value();
    const auto vibrates = request.vibrato > 0.0;
    const auto midi = [] (double hz) { return juce::String (voice::sung::midiForHz (hz), 3); };

    auto key = request.entry.file.getFullPathName() + "|" + request.entry.alias
               + "|" + juce::String (request.preutterMs, 2) + "|" + juce::String (request.lengthMs, 2)
               + "|" + juce::String (request.entry.preutterMs, 2) + "|" + juce::String (request.consonantStretch, 4)
               + "|" + midi (request.targetHz)
               + "|" + (glides ? midi (*request.fromHz) : juce::String ("-"))
               + "|" + juce::String (request.gain, 3)
               + "|" + juce::String (request.fadeInMs, 2) + "|" + juce::String (request.fadeOutMs, 2)
               + "|" + juce::String (request.gender, 1) + "|" + juce::String (request.breath, 1)
               + "|" + juce::String (request.brightness, 1) + "|" + juce::String (request.modulation, 1)
               + "|" + juce::String (request.normalize, 1) + "|" + juce::String (request.snap, 1)
               + "|" + juce::String (request.overshoot, 1) + "|" + juce::String (request.scoop, 1)
               + "|" + juce::String (request.noteLengthMs, 1)
               + "|" + (request.beforeMidi ? juce::String (*request.beforeMidi, 1) : juce::String ("-"))
               + "|" + (request.afterMidi ? juce::String (*request.afterMidi, 1) : juce::String ("-"))
               + "|" + juce::String (request.vibrato, 1)
               + "|" + (vibrates ? juce::String (request.vibratoRate, 2) : juce::String ("-"))
               + "|" + (glides ? juce::String (request.portamentoMs, 1) : juce::String ("-"))
               + "|" + (pitchHash != 0 ? juce::String::toHexString ((juce::int64) pitchHash) : juce::String ("-"));

    // A recording placed away from the note's start (an ARPAsing step) is
    // sung differently there: the glide and the drawn pitch fall elsewhere in it.
    if (! request.nextHz && ! juce::exactlyEqual (request.anchorMs, 0.0))
        key << "|at " << juce::String (request.anchorMs, 2);

    if (request.nextHz)
        key << "|vc " << juce::String (request.anchorMs, 2) << " " << midi (*request.nextHz)
            << " " << juce::String (request.nextStartMs, 2) << " " << juce::String (request.nextGlideMs, 1);

    return key;
}

int UtauSinger::snippetFor (const juce::String& key, const voice::NoteRender& request)
{
    if (const auto it = idsByKey.find (key); it != idsByKey.end())
    {
        auto& slot = slots[it->second];
        slot.generation = generation;
        slot.unwantedSinceMs = 0.0;
        slot.snippet->wanted.store (true);

        // Skipped while it was out of the song, and back in it now.
        if (slot.snippet->skipped.exchange (false))
            submit (slot.snippet, slot.request);

        return it->second;
    }

    // The next id whose slot is free. One that is still in use is skipped,
    // which can only happen after 65536 notes have come and gone.
    int id = -1;

    for (int tries = 0; tries < maxSnippets; ++tries)
    {
        const auto candidate = nextId;
        nextId = (nextId + 1) % maxSnippets;

        if (slots.find (candidate) == slots.end() && table[(size_t) candidate].load() == nullptr)
        {
            id = candidate;
            break;
        }
    }

    if (id < 0)
        return -1;

    auto snippet = std::make_shared<Snippet>();
    slots[id] = { key, snippet, generation, 0.0, request };
    idsByKey[key] = id;
    table[(size_t) id].store (snippet.get());

    submit (snippet, request);
    return id;
}

void UtauSinger::submit (std::shared_ptr<Snippet> snippet, const voice::NoteRender& request)
{
    // Pending from here, so a render waiting for the notes waits for these.
    ++renderState->pending;
    ++renderState->submitted;

    if (queued.empty())
        firstQueuedMs = nowMs();

    queued.push_back ({ std::move (snippet), request });

    if (! flushTimer.isTimerRunning())
        flushTimer.startTimer (15);
}

void UtauSinger::FlushTimer::timerCallback()
{
    const auto now = nowMs();

    if (now - plugin.lastPassMs >= settleMs || now - plugin.firstQueuedMs >= maxHoldMs)
        plugin.flushQueued();
}

void UtauSinger::flushQueued()
{
    flushTimer.stopTimer();
    auto jobState = renderState;

    for (auto& [snippet, request] : std::exchange (queued, {}))
    {
        // Out of the song by now: marked skipped, which is what makes
        // prepare() send it again should the song want it back.
        if (! snippet->wanted.load())
        {
            snippet->skipped.store (true);
            ++jobState->skippedCount;
            --jobState->pending;
            continue;
        }

        addJob (snippet, request);
    }
}

void UtauSinger::addJob (std::shared_ptr<Snippet> snippet, const voice::NoteRender& request)
{
    auto jobState = renderState;

    renderPool().addJob ([snippet, request, jobState]
    {
        if (! snippet->wanted.load())
        {
            // Marked skipped before looking again, so a prepare() that wants
            // it back in between sees the mark and resubmits -- or, if it
            // came before the mark, this sees it wanted and takes the mark
            // back itself. Exactly one of the two goes on to synthesise.
            snippet->skipped.store (true);

            if (! snippet->wanted.load() || ! snippet->skipped.exchange (false))
            {
                ++jobState->skippedCount;
                --jobState->pending;
                return;
            }
        }

        juce::String error;
        const BackgroundTime::Scope timed (jobState->renderTime);
        ++jobState->synthesised;

        if (auto rendered = voice::renderNote (request, error))
        {
            snippet->audio = std::move (rendered->audio);
            snippet->sampleRate = rendered->sampleRate;
            snippet->publish();
        }
        else
        {
            ++jobState->failed;
            const juce::ScopedLock sl (jobState->errorLock);
            jobState->lastError = error;
        }

        --jobState->pending;
    });
}

UtauSinger::SnippetStats UtauSinger::getSnippetStats() const
{
    SnippetStats stats;

    auto add = [&stats] (const Snippet& snippet)
    {
        if (! snippet.ready.load())
            return;

        const auto samples = (size_t) snippet.audio.getNumSamples() * (size_t) snippet.audio.getNumChannels();
        ++stats.snippets;
        stats.samples += samples;
        stats.bytes += samples * sizeof (float);
        stats.longestSec = juce::jmax (stats.longestSec, snippet.audio.getNumSamples() / snippet.sampleRate);
    };

    for (const auto& [id, slot] : slots)
        add (*slot.snippet);

    for (const auto& r : retired)
        add (*r.snippet);

    return stats;
}

void UtauSinger::endPreparing()
{
    const auto now = nowMs();
    lastPassNotes = passNotes;
    lastPassMillis = now - lastPassMs;
    lastPassResults = std::move (thisPassResults);
    thisPassResults.clear();

    for (auto& [id, slot] : slots)
        if (slot.generation != generation && juce::exactlyEqual (slot.unwantedSinceMs, 0.0))
        {
            slot.unwantedSinceMs = now;
            slot.snippet->wanted.store (false);
        }
}

void UtauSinger::timerCallback()
{
    const auto now = nowMs();

    for (auto it = slots.begin(); it != slots.end();)
    {
        if (it->second.unwantedSinceMs > 0.0 && now - it->second.unwantedSinceMs > keepUnwantedMs)
        {
            retire (it->first);
            idsByKey.erase (it->second.key);
            it = slots.erase (it);
        }
        else
        {
            ++it;
        }
    }

    retired.erase (std::remove_if (retired.begin(), retired.end(), [now] (const Retired& r)
    {
        return now - r.sinceMs > retireGraceMs && r.snippet->playing.load() == 0;
    }), retired.end());

    getShared().collectLiveRecordings();
}

} // namespace carve::plugins

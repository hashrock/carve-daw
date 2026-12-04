#include "UtauPlugin.h"
#include "InstrumentData.h"
#include "voice/VocalScore.h"

#include "model/SongModel.h"
#include "voice/SungPitch.h"

namespace carve::plugins
{

const char* UtauPlugin::xmlTypeName = "carveUtau";

namespace
{
    // A note that is no longer in the song keeps its audio this long, so an
    // undo straight after an edit plays at once instead of synthesising again.
    constexpr double keepUnwantedMs = 20000.0;

    // A snippet let go of is freed only after this long with nothing reading
    // it: the audio thread looks a snippet up and then marks it as playing,
    // and this is what makes that window harmless.
    constexpr double retireGraceMs = 5000.0;

    // A live note let go of fades out over this long.
    constexpr double releaseMs = voice::utau::releaseMs;

    constexpr juce::uint8 triggerHeader[] = { 0x7d, 0x43, 0x55 };   // non-commercial id, "CU"

    double nowMs()  { return juce::Time::getMillisecondCounterHiRes(); }

}

UtauPlugin::UtauPlugin (te::PluginCreationInfo info)
    : te::Plugin (info),
      table (new std::atomic<Snippet*>[(size_t) maxSnippets])
{
    for (int i = 0; i < maxSnippets; ++i)
        table[(size_t) i].store (nullptr, std::memory_order_relaxed);

    startTimer (2000);
}

UtauPlugin::~UtauPlugin()
{
    notifyListenersOfDeletion();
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

bool UtauPlugin::waitForRenders (int timeoutMs)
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

juce::String UtauPlugin::getLastRenderError() const
{
    const juce::ScopedLock sl (renderState->errorLock);
    return renderState->lastError;
}

//==============================================================================
void UtauPlugin::setVoicebank (const juce::File& folder)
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
         && (edit.getTransport().isPlaying() || nowMs() - lastBankCheckMs < bankRecheckMs))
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
    if (bank != nullptr && bank->isArpasing() && ! voice::vocal::hasEnglishDictionary())
        if (const auto dict = findInstrumentData ("en-dict.txt"); dict.data != nullptr)
            voice::vocal::setEnglishDictionary (static_cast<const char*> (dict.data), dict.size);

    // The live-note recording, read now rather than on the first key press.
    std::shared_ptr<voice::RawSample> sample;

    if (bank != nullptr)
        if (auto* entry = bank->getPreviewEntry())
        {
            juce::String sampleError;

            if (auto raw = voice::readRawSample (*entry, sampleError))
                sample = std::make_shared<voice::RawSample> (std::move (*raw));
        }

    {
        const juce::ScopedLock sl (liveLock);
        std::swap (liveSample, sample);
    }

    if (sample != nullptr)
        retiredLiveSamples.emplace_back (std::move (sample), nowMs());
}

void UtauPlugin::dropAllSnippets()
{
    lastPassResults.clear();
    thisPassResults.clear();

    for (auto& [id, slot] : slots)
        retire (id);

    slots.clear();
    idsByKey.clear();
}

void UtauPlugin::retire (int id)
{
    const auto it = slots.find (id);

    if (it == slots.end())
        return;

    table[(size_t) id].store (nullptr);
    it->second.snippet->wanted.store (false);   // not synthesised if it has not started yet
    retired.push_back ({ it->second.snippet, nowMs() });
}

void UtauPlugin::beginPreparing()
{
    ++generation;
    lastPassMs = nowMs();
    passNotes = 0;
    thisPassResults.clear();
}

std::uint64_t UtauPlugin::fingerprintOf (const NoteContext& c)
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
bool UtauPlugin::reuseSlot (int id)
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
bool UtauPlugin::reuse (const Prepared& result)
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

UtauPlugin::Prepared UtauPlugin::prepare (const NoteContext& note)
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

UtauPlugin::Prepared UtauPlugin::prepareAfresh (const NoteContext& note)
{
    voice::utau::NoteInput input;
    input.lyric = note.lyric;
    input.pitch = note.pitch;
    input.lengthMs = note.lengthSec * 1000.0;
    input.timing = note.timing;
    input.hasPrevious = note.hasPrevious;
    input.previousLyric = note.previousLyric;
    input.previousLengthMs = note.previousLengthSec * 1000.0;
    input.hasNext = note.hasNext;
    input.nextLyric = note.nextLyric;
    input.nextPitch = note.nextPitch;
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

    // An ARPAsing bank's further steps through the word, each on the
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
void UtauPlugin::fillDrawnPitch (voice::NoteRender& request, const NoteContext& note, double anchorSec,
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
juce::String UtauPlugin::keyOf (const voice::NoteRender& request, std::uint64_t pitchHash) const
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

int UtauPlugin::snippetFor (const juce::String& key, const voice::NoteRender& request)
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

void UtauPlugin::submit (std::shared_ptr<Snippet> snippet, const voice::NoteRender& request)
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

void UtauPlugin::FlushTimer::timerCallback()
{
    const auto now = nowMs();

    if (now - plugin.lastPassMs >= settleMs || now - plugin.firstQueuedMs >= maxHoldMs)
        plugin.flushQueued();
}

void UtauPlugin::flushQueued()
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

void UtauPlugin::addJob (std::shared_ptr<Snippet> snippet, const voice::NoteRender& request)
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
            snippet->ready.store (true, std::memory_order_release);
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

UtauPlugin::SnippetStats UtauPlugin::getSnippetStats() const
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

void UtauPlugin::endPreparing()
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

void UtauPlugin::timerCallback()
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

    retiredLiveSamples.erase (std::remove_if (retiredLiveSamples.begin(), retiredLiveSamples.end(), [now] (const auto& r)
    {
        return now - r.second > 60000.0;
    }), retiredLiveSamples.end());

    retired.erase (std::remove_if (retired.begin(), retired.end(), [now] (const Retired& r)
    {
        return now - r.sinceMs > retireGraceMs && r.snippet->playing.load() == 0;
    }), retired.end());
}

//==============================================================================
juce::MidiMessage UtauPlugin::createTrigger (int id, double skipSec)
{
    const auto skip = juce::jlimit (0, (1 << 21) - 1, (int) std::lround (skipSec * 10000.0));   // 0.1 ms units

    const juce::uint8 data[] = { triggerHeader[0], triggerHeader[1], triggerHeader[2],
                                 (juce::uint8) ((id >> 14) & 0x7f), (juce::uint8) ((id >> 7) & 0x7f), (juce::uint8) (id & 0x7f),
                                 (juce::uint8) ((skip >> 14) & 0x7f), (juce::uint8) ((skip >> 7) & 0x7f), (juce::uint8) (skip & 0x7f) };

    return juce::MidiMessage::createSysExMessage (data, (int) sizeof (data));
}

bool UtauPlugin::parseTrigger (const juce::MidiMessage& m, int& id, double& skipSec)
{
    if (! m.isSysEx() || m.getSysExDataSize() != 9)
        return false;

    const auto* d = m.getSysExData();

    if (d[0] != triggerHeader[0] || d[1] != triggerHeader[1] || d[2] != triggerHeader[2])
        return false;

    id = (d[3] << 14) | (d[4] << 7) | d[5];
    skipSec = ((d[6] << 14) | (d[7] << 7) | d[8]) / 10000.0;
    return true;
}

//==============================================================================
void UtauPlugin::initialise (const te::PluginInitialisationInfo&)
{
    // Plugin::sampleRate is the base class's, already set from the info.
}

void UtauPlugin::deinitialise()
{
}

void UtauPlugin::reset()
{
    // The voices are the audio thread's; a reset reaches them through
    // applyToBuffer's all-notes-off instead.
}

void UtauPlugin::finish (Voice& voice)
{
    if (voice.snippet != nullptr)
        voice.snippet->playing.fetch_sub (1);

    voice = {};
}

void UtauPlugin::stopAll (int fadeSamples)
{
    for (auto& voice : voices)
        if (voice.active && voice.releaseLeft < 0)
        {
            voice.releaseLength = juce::jmax (1, fadeSamples);
            voice.releaseLeft = voice.releaseLength;
        }
}

void UtauPlugin::startSnippet (int id, double skipSec)
{
    if (id < 0 || id >= maxSnippets)
        return;

    auto* snippet = table[(size_t) id].load();

    if (snippet == nullptr || ! snippet->ready.load (std::memory_order_acquire))
        return;   // not synthesised yet: this time round, the note is silent

    for (auto& voice : voices)
    {
        if (voice.active)
            continue;

        const auto step = snippet->sampleRate / sampleRate;
        const auto position = skipSec * snippet->sampleRate;
        const auto delay = alignmentDelay (*snippet, position, step);

        snippet->playing.fetch_add (1);
        voice.active = true;
        voice.snippet = snippet;
        voice.step = step;
        voice.position = position - delay * step;
        voice.startedAt = ++voicesStarted;
        voice.gain = 1.0f;
        return;
    }
}

int UtauPlugin::alignmentDelay (const Snippet& next, double nextPosition, double nextStep) const
{
    // The sound it joins: the sung note that started last and still plays.
    const Voice* previous = nullptr;

    for (const auto& voice : voices)
        if (voice.active && voice.snippet != nullptr && voice.releaseLeft < 0 && voice.position >= 0.0
            && (previous == nullptr || voice.startedAt > previous->startedAt))
            previous = &voice;

    if (previous == nullptr)
        return 0;

    // The new sound's head -- its fade in, over the other's fade out -- and
    // the other's sound from now, compared at every delay up to the longest
    // period sung (a 70 Hz voice); every second sample is plenty.
    const auto window = (int) (0.025 * sampleRate);
    std::array<double, 4096> score {};   // the audio thread allocates nothing
    const auto maxDelay = juce::jmin ((int) score.size() - 1, (int) (sampleRate / 70.0));
    const auto& nextAudio = next.audio;
    const auto& previousAudio = previous->snippet->audio;
    const auto* a = nextAudio.getReadPointer (0);
    const auto* b = previousAudio.getReadPointer (0);
    const auto aLength = nextAudio.getNumSamples(), bLength = previousAudio.getNumSamples();

    auto nextAt = [&] (int j) -> float
    {
        const auto i = (int) (nextPosition + j * nextStep);
        return i >= 0 && i < aLength ? a[i] : 0.0f;
    };

    auto previousAt = [&] (int k) -> float
    {
        const auto i = (int) (previous->position + k * previous->step);
        return i >= 0 && i < bLength ? b[i] : 0.0f;
    };

    // Too little of the other left to join: no crossfade worth aligning.
    if ((bLength - previous->position) / previous->step < window + maxDelay)
        return 0;

    std::array<float, 2048> head {};
    const auto count = juce::jmin ((int) head.size(), window / 2);
    double headEnergy = 0.0;

    for (int j = 0; j < count; ++j)
    {
        head[(size_t) j] = nextAt (j * 2);
        headEnergy += head[(size_t) j] * head[(size_t) j];
    }

    if (headEnergy < 1.0e-8)
        return 0;

    double best = -1.0;

    for (int d = 0; d <= maxDelay; ++d)
    {
        double dot = 0.0, energy = 0.0;

        for (int j = 0; j < count; ++j)
        {
            const auto p = previousAt (d + j * 2);
            dot += head[(size_t) j] * p;
            energy += p * p;
        }

        score[(size_t) d] = energy > 1.0e-8 ? dot / std::sqrt (headEnergy * energy) : 0.0;
        best = juce::jmax (best, score[(size_t) d]);
    }

    // Already in phase, or nothing alike to line up: as it is.
    if (best < 0.3 || score[0] >= best - 0.05)
        return 0;

    // The shortest delay that does nearly as well as the best: within the
    // first period, not one further on.
    for (int d = 0; d <= maxDelay; ++d)
        if (score[(size_t) d] >= best - 0.05)
            return d;

    return 0;
}

void UtauPlugin::startLiveNote (int note, float velocity)
{
    const juce::ScopedTryLock sl (liveLock);

    if (! sl.isLocked() || liveSample == nullptr || liveSample->hz <= 0.0)
        return;

    for (auto& voice : voices)
    {
        if (voice.active)
            continue;

        voice.active = true;
        voice.raw = &liveSample->audio;
        voice.note = note;
        voice.step = voice::hzForMidiNote (note) / liveSample->hz * liveSample->sampleRate / sampleRate;
        voice.position = 0.0;
        voice.gain = velocity;
        return;
    }
}

void UtauPlugin::releaseLiveNote (int note)
{
    const auto fade = juce::jmax (1, (int) (releaseMs * 0.001 * sampleRate));

    for (auto& voice : voices)
        if (voice.active && voice.raw != nullptr && voice.note == note && voice.releaseLeft < 0)
        {
            voice.releaseLength = fade;
            voice.releaseLeft = fade;
        }
}

void UtauPlugin::renderVoices (juce::AudioBuffer<float>& buffer, int start, int numSamples)
{
    auto* left = buffer.getWritePointer (0, start);
    auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1, start) : nullptr;

    for (auto& voice : voices)
    {
        if (! voice.active)
            continue;

        const auto& source = voice.snippet != nullptr ? voice.snippet->audio : *voice.raw;
        const auto* data = source.getReadPointer (0);
        const auto length = source.getNumSamples();

        for (int i = 0; i < numSamples; ++i)
        {
            // Held back to come in on the phase of the sound it joins.
            if (voice.position < 0.0)
            {
                voice.position += voice.step;
                continue;
            }

            const auto index = (int) voice.position;

            if (index + 1 >= length)
            {
                finish (voice);
                break;
            }

            const auto frac = (float) (voice.position - index);
            auto sample = (data[index] + (data[index + 1] - data[index]) * frac) * voice.gain;

            if (voice.releaseLeft >= 0)
            {
                sample *= (float) voice.releaseLeft / (float) voice.releaseLength;

                if (--voice.releaseLeft <= 0)
                {
                    finish (voice);
                    break;
                }
            }

            left[i] += sample;

            if (right != nullptr)
                right[i] += sample;

            voice.position += voice.step;
        }
    }
}

float UtauPlugin::gainForExpressionStep (int step)
{
    return juce::Decibels::decibelsToGain (model::Pattern::dynamicsFromStep (step), -100.0f);
}

void UtauPlugin::applyExpression (juce::AudioBuffer<float>& buffer, int start, int numSamples)
{
    // A one-pole glide with a 5 ms time constant.
    const auto coefficient = (float) std::exp (-1.0 / (0.005 * sampleRate));
    const auto channels = juce::jmin (2, buffer.getNumChannels());
    const auto target = expressionTarget * outputGain.load (std::memory_order_relaxed);

    if (std::abs (expressionGain - target) < 1.0e-4f)
    {
        expressionGain = target;

        if (std::abs (expressionGain - 1.0f) > 1.0e-6f)
            for (int ch = 0; ch < channels; ++ch)
                buffer.applyGain (ch, start, numSamples, expressionGain);

        return;
    }

    for (int i = 0; i < numSamples; ++i)
    {
        expressionGain = target + (expressionGain - target) * coefficient;

        for (int ch = 0; ch < channels; ++ch)
            buffer.getWritePointer (ch, start)[i] *= expressionGain;
    }
}

void UtauPlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr)
        return;

    SCOPED_REALTIME_CHECK

    auto& buffer = *fc.destBuffer;

    if (buffer.getNumChannels() == 0)
        return;

    buffer.clear (fc.bufferStartSample, fc.bufferNumSamples);

    if (fc.bufferForMidiMessages != nullptr && fc.bufferForMidiMessages->isAllNotesOff)
        stopAll ((int) (0.005 * sampleRate));

    int pos = 0;

    if (fc.bufferForMidiMessages != nullptr)
    {
        for (const auto& m : *fc.bufferForMidiMessages)
        {
            const int at = juce::jlimit (0, fc.bufferNumSamples, juce::roundToInt (m.getTimeStamp() * sampleRate));

            if (at > pos)
            {
                renderVoices (buffer, fc.bufferStartSample + pos, at - pos);
                applyExpression (buffer, fc.bufferStartSample + pos, at - pos);
                pos = at;
            }

            int id = -1;
            double skip = 0.0;

            if (parseTrigger (m, id, skip))
                startSnippet (id, skip);
            else if (m.isNoteOn())
                startLiveNote (m.getNoteNumber(), m.getFloatVelocity());
            else if (m.isNoteOff())
                releaseLiveNote (m.getNoteNumber());
            else if (m.isAllNotesOff() || m.isAllSoundOff())
                stopAll ((int) (0.005 * sampleRate));
            else if (m.isController() && m.getControllerNumber() == 11)
                expressionTarget = gainForExpressionStep (m.getControllerValue());
        }
    }

    if (pos < fc.bufferNumSamples)
    {
        renderVoices (buffer, fc.bufferStartSample + pos, fc.bufferNumSamples - pos);
        applyExpression (buffer, fc.bufferStartSample + pos, fc.bufferNumSamples - pos);
    }

    for (int ch = 2; ch < buffer.getNumChannels(); ++ch)
        buffer.clear (ch, fc.bufferStartSample, fc.bufferNumSamples);
}

} // namespace carve::plugins

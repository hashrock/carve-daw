#pragma once

#include <array>
#include <atomic>
#include <map>
#include <functional>
#include <memory>
#include <unordered_map>

#include "BackgroundLoad.h"
#include "LiveShared.h"
#include "UtauKernel.h"
#include "voice/Voicebank.h"
#include "voice/UtauLayout.h"
#include "voice/VoiceSynth.h"
#include "voice/VoiceStyle.h"

namespace carve::plugins
{

// A UTAU singer, as an internal instrument.
//
// UTAU sings a note from where its consonant starts -- before the beat, by the
// sample's preutterance -- and shapes it by the notes either side: which
// recording it takes (the connected "a か" after a note ending in a, "- か" at
// the start of a phrase), where it fades in over the previous note's tail and
// out under the next one's head, the glide into its pitch. None of that fits
// in a MIDI note-on, and a WORLD synthesis takes far longer than a block.
//
// So a note is prepared ahead of time, as UTAU itself does: the sync (compileClips) hands
// prepare() each note of a vocal part with its neighbours, gets back an id and
// the preutterance, and puts a trigger -- a SysEx carrying the id -- into the
// clip that much ahead of the note. The note is synthesised on a worker
// thread meanwhile, and the trigger plays the result. The same note in the
// same context is the same id, so an edit re-synthesises only the notes it
// touched and their neighbours.
//
// Live notes -- a keyboard, the piano roll's previews -- arrive as plain MIDI
// with no lyric and no time to synthesise, so they play the bank's "あ"
// recording, transposed. A guide, not the song.
//
// The playing is UtauKernel's; this class is the preparing. It writes what it
// prepares into the kernel's Shared, the one kept for the generator's model id
// (LiveShared), and is kept there itself (forKey): whatever plays the
// generator -- carve-core, the instrument's window -- reaches it with the
// song alone.
class UtauSinger final : public BackgroundWorker,
                         public std::enable_shared_from_this<UtauSinger>,
                         private juce::Timer
{
    // First: `table` below reads it.
    std::shared_ptr<UtauKernel::Shared> shared;

public:
    explicit UtauSinger (std::shared_ptr<UtauKernel::Shared>);
    ~UtauSinger() override;

    // The singer of the plugin `key` names (LiveShared::instrumentKey), made
    // now if there is none, writing into the Shared kept for that key.
    static std::shared_ptr<UtauSinger> forKey (const juce::String& key);

    // Whether the song is playing, as the app's transport says: a voicebank
    // is not looked at again while it is (setVoicebank). Message thread.
    static void setTransportPlaying (bool playing)  { transportPlaying() = playing; }

    UtauKernel::Shared& getShared() noexcept  { return *shared; }

    //==========================================================================
    // Message thread.

    // Loads the voicebank in this folder, if it is not the one already
    // loaded. Every prepared note is dropped when the bank changes.
    void setVoicebank (const juce::File& folder);

    std::shared_ptr<const voice::Voicebank> getVoicebank() const  { return bank; }

    // How the voice is coloured. Every note sung from here on is synthesised
    // with it; a change is a change to every note's key, so the next prepare
    // pass re-synthesises the lot.
    void setVoiceStyle (const voice::VoiceStyle& newStyle)
    {
        const auto same = juce::exactlyEqual (newStyle.gender, style.gender) && juce::exactlyEqual (newStyle.breath, style.breath)
                           && juce::exactlyEqual (newStyle.brightness, style.brightness)
                           && juce::exactlyEqual (newStyle.modulation, style.modulation)
                           && juce::exactlyEqual (newStyle.normalize, style.normalize)
                           && juce::exactlyEqual (newStyle.vibrato, style.vibrato)
                           && juce::exactlyEqual (newStyle.vibratoRate, style.vibratoRate)
                           && juce::exactlyEqual (newStyle.portamento, style.portamento)
                           && juce::exactlyEqual (newStyle.snap, style.snap)
                           && juce::exactlyEqual (newStyle.overshoot, style.overshoot)
                           && juce::exactlyEqual (newStyle.scoop, style.scoop);

        if (! same)
            lastPassResults.clear();

        // The level is the audio thread's to apply as it plays: turning it
        // re-synthesises nothing.
        setOutputGainDb (newStyle.gain);
        style = newStyle;
    }

    // The generator's voice colour, for the notes with none of their own
    // (Generator::getVoiceColour). It reaches a note through its NoteContext.
    void setVoiceColour (const juce::String& name)      { voiceColour = name; }
    const juce::String& getVoiceColour() const          { return voiceColour; }

    // The level alone, as the Gain knob turns (setVoiceStyle sets it too).
    void setOutputGainDb (double db)
    {
        getShared().outputGain.store (juce::Decibels::decibelsToGain ((float) db), std::memory_order_relaxed);
    }
    juce::String getLoadError() const                            { return loadError; }

    // A note of a vocal part, with what it needs to know about its
    // neighbours. "Straight before/after" means touching or overlapping: a
    // gap between two notes is a breath, and the next one starts a phrase.
    // A note's own adjustments to where its recording is placed (see
    // voice::utau::Timing).
    using Timing = voice::utau::Timing;

    struct NoteContext
    {
        juce::String lyric;                  // empty: Note::getDefaultLyric()
        int pitch = 60;
        int colour = 0;                      // Voicebank::getColours' number
        int velocity = 100;
        double lengthSec = 0.5;

        Timing timing;
        int vibrato = 0;                     // added to the voice's Vibrato
        int portamentoMs = 0;                // added to the voice's Portamento

        bool hasPrevious = false;            // a note straight before
        juce::String previousLyric;
        int previousPitch = 60;
        double previousLengthSec = 0.0;

        bool hasNext = false;                // a note straight after
        juce::String nextLyric;
        int nextPitch = 60;
        int nextColour = 0;
        double nextStartSec = 0.0;           // from this note's start
        Timing nextTiming;
        int nextPortamentoMs = 0;            // its own Portamento offset

        // The notes either side, whether or not they follow on: a scoop is
        // sung into a note higher than the one before.
        std::optional<int> pitchBefore, pitchAfter;

        // An ARPAsing or Korean bank's recordings for the note
        // (voice::utau::phonesFor), in place of the lyrics: the sync places them over the whole part.
        std::optional<voice::arpasing::NotePhones> phones;

        // The pitch drawn by hand (Pattern::Controller::singPitch), in
        // semitones, at a time in seconds from this note's start; unset for
        // none. Read only within pitchWindow of the note, and
        // pitchFingerprint says what the curve is there: the same
        // fingerprint is taken to be the same drawn pitch.
        std::function<double (double secFromStart)> drawnPitch;
        std::uint64_t pitchFingerprint = 0;
    };

    // Where around a note its drawn pitch can matter: from this long before
    // its start (its consonant's lead-in) to this long after the later of
    // its end and the next note's start (its tail under the next one).
    static constexpr double pitchLookBehindSec = 3.0, pitchLookAheadSec = 1.0;

    static double pitchWindowEndSec (const NoteContext& c)
    {
        return std::max (c.lengthSec, c.hasNext ? c.nextStartSec : 0.0) + pitchLookAheadSec;
    }

    // What to put in the clip: a trigger for snippet `id`, leadSec before
    // the note. id is negative when the bank has nothing to sing the lyric
    // with (or no bank is loaded) -- the note is silent.
    //
    // A note may sing more than its one recording: a CVVC bank ends a note
    // that runs into a consonant with a VC part ("a k" before か). Each is
    // a snippet of its own, triggered atSec from the note's start.
    struct Prepared
    {
        int id = -1;
        double leadSec = 0.0;

        struct Piece
        {
            int id;
            double atSec;
        };

        std::vector<Piece> more;
    };

    // One pass of the sync (compileClipsPreparing) over this generator's parts: begin, prepare each
    // note, end. A note prepared in the last pass and not this one is no
    // longer in the song, and its audio is let go a little later.
    void beginPreparing();
    Prepared prepare (const NoteContext&);
    void endPreparing();

    // Changes whenever the notes it has prepared are let go of all at once
    // (another bank): a pass that would hand back the same as the last one
    // does not, then, and has to be made again (sync::detail::compileClipsPreparing).
    std::uint32_t getPreparedEpoch() const  { return preparedEpoch; }

    // Notes still being synthesised. A render of the song has to wait for
    // these, or it would have holes where they go.
    int getNumPending() const   { return renderState->pending.load(); }

    // How much synthesis the edits have cost: notes sent to the workers, and
    // of those, the ones dropped unstarted because the song no longer wanted
    // them by their turn (a value dragged past them). Counted since the
    // singer was made; for the checks that keep re-synthesis in bounds.
    int getNumSubmitted() const  { return renderState->submitted.load(); }
    int getNumSynthesised() const  { return renderState->synthesised.load(); }
    int getNumSkipped() const    { return renderState->skippedCount.load(); }

    // The last prepare pass: how many notes it went through and how long it
    // took on the message thread. A pass covers every note of the part, the
    // ones whose audio it keeps as well as the ones it sends.
    int getLastPassNotes() const     { return lastPassNotes; }
    double getLastPassMillis() const { return lastPassMillis; }
    int getNumFailed() const    { return renderState->failed.load(); }
    double getBackgroundSeconds() const noexcept override   { return renderState->renderTime.getSeconds(); }   // synthesising notes
    juce::String getLastRenderError() const;

    // The synthesised audio held for the song's notes right now, retired
    // snippets included: for measuring.
    struct SnippetStats
    {
        int snippets = 0;
        size_t samples = 0, bytes = 0;
        double longestSec = 0.0;
    };
    SnippetStats getSnippetStats() const;

    // Blocks until nothing is pending, or the timeout passes. On the message
    // thread it first sends what is being held back (see flushQueued);
    // elsewhere it waits for that too.
    bool waitForRenders (int timeoutMs);

    // The trigger SysEx: plays snippet `id`, starting skipSec into it -- for
    // a note whose lead-in would start before its clip does.
    static juce::MidiMessage createTrigger (int id, double skipSec)  { return UtauKernel::createTrigger (id, skipSec); }
    static bool parseTrigger (const juce::MidiMessage& m, int& id, double& skipSec)  { return UtauKernel::parseTrigger (m, id, skipSec); }

    // What a trigger plays: one note, synthesised (UtauKernel::Snippet).
    using Snippet = UtauKernel::Snippet;

    // Shared with the worker jobs, which can outlive the plugin.
    struct RenderState
    {
        std::atomic<int> pending { 0 }, failed { 0 };
        std::atomic<int> submitted { 0 }, synthesised { 0 }, skippedCount { 0 };
        BackgroundTime renderTime;   // this singer's share of the shared pool
        juce::CriticalSection errorLock;
        juce::String lastError;
    };

private:
    void timerCallback() override;
    void submit (std::shared_ptr<Snippet>, const voice::NoteRender&);

    // A note is not sent to the workers the moment a pass asks for it: a drag
    // through a lane or a knob makes a pass on every pointer move, and each
    // move's notes would be synthesised only to be thrown away by the next.
    // So they are held until the passes stop for settleMs -- or for at most
    // maxHoldMs while they do not, so a long drag during playback is still
    // heard changing -- and whatever the song no longer wants by then is
    // dropped unstarted (and sent again should it come back).
    static constexpr double settleMs = 60.0, maxHoldMs = 300.0;
    void flushQueued();
    void addJob (std::shared_ptr<Snippet>, const voice::NoteRender&);

    struct Queued
    {
        std::shared_ptr<Snippet> snippet;
        voice::NoteRender request;
    };

    std::vector<Queued> queued;
    double lastPassMs = 0.0, firstQueuedMs = 0.0;
    int passNotes = 0, lastPassNotes = 0;
    double lastPassMillis = 0.0;

    struct FlushTimer : juce::Timer
    {
        explicit FlushTimer (UtauSinger& p) : plugin (p) {}
        void timerCallback() override;
        UtauSinger& plugin;
    };

    FlushTimer flushTimer { *this };
    void dropAllSnippets();
    void retire (int id);

public:
    // CC 11's step as the gain it stands for.
    static float gainForExpressionStep (int step)  { return UtauKernel::gainForExpressionStep (step); }

private:
    std::shared_ptr<const voice::Voicebank> bank;
    juce::String voiceColour;
    juce::String loadError;
    juce::File bankFolder;           // what bank was loaded from, and when that was last checked
    double lastBankCheckMs = 0.0;
    static constexpr double bankRecheckMs = 10000.0;
    voice::VoiceStyle style;

    // id -> snippet, in the kernel's Shared, read by the audio thread.
    static constexpr int maxSnippets = UtauKernel::maxSnippets;
    std::atomic<Snippet*>* table = shared->table.get();

    struct Slot
    {
        juce::String key;
        std::shared_ptr<Snippet> snippet;
        juce::uint32 generation = 0;
        double unwantedSinceMs = 0.0;        // 0 while still in the song
        voice::NoteRender request;           // to synthesise it again after a skip
    };

    std::map<juce::String, int> idsByKey;
    std::uint32_t preparedEpoch = 0;

    // What each note's context came to in the last pass, by a fingerprint of
    // the context: a pass covers the whole part on every pointer move of a
    // drag, and almost every note in it is as it was. Resolving the alias and
    // building the key cost ~17 us a note (8 ms for a 480-note part on the
    // message thread); this skips both for the notes nothing touched. Cleared
    // when the bank or the voice changes, which change every note.
    static std::uint64_t fingerprintOf (const NoteContext&);
    bool reuse (const Prepared&);
    bool reuseSlot (int id);
    Prepared prepareAfresh (const NoteContext&);
    std::unordered_map<std::uint64_t, Prepared> lastPassResults, thisPassResults;

    // The drawn pitch and the key for a request, and the snippet for a key
    // -- the one it already has, or a new one sent to be synthesised. -1
    // when every slot is taken.
    void fillDrawnPitch (voice::NoteRender&, const NoteContext&, double anchorSec, std::uint64_t& hash) const;
    juce::String keyOf (const voice::NoteRender&, std::uint64_t pitchHash) const;
    int snippetFor (const juce::String& key, const voice::NoteRender&);
    std::map<int, Slot> slots;
    int nextId = 0;
    juce::uint32 generation = 0;

    // Let go of but perhaps still being read: freed once quiet for a while.
    struct Retired
    {
        std::shared_ptr<Snippet> snippet;
        double sinceMs = 0.0;
    };
    std::vector<Retired> retired;

    std::shared_ptr<RenderState> renderState = std::make_shared<RenderState>();

    static bool& transportPlaying()
    {
        static bool playing = false;
        return playing;
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UtauSinger)
};

} // namespace carve::plugins

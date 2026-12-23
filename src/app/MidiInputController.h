#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>

#include "MidiInputs.h"
#include "TypingKeyboard.h"
#include "model/Capture.h"
#include "model/SongModel.h"

namespace carve::app
{

// Live MIDI in, and recording it.
//
// Two jobs, because the second is only useful with the first: what a keyboard
// plays reaches the selected generator's instrument, and while the transport
// is rolling with record armed, it also lands in the pattern that is playing
// there. Overdub, not replace -- what is already in the pattern stays, which
// is what makes recording over a loop work the way everybody expects.
//
// Where a note goes depends on the mode the app is in, and in both cases it
// is "wherever it was heard":
//
//  - Pattern mode auditions one pattern per generator from beat zero, so a
//    note recorded at transport beat B belongs at B modulo that pattern's
//    length;
//  - Song mode plays the playlist, so the note belongs in the pattern of the
//    clip under the playhead, at its offset into that clip -- with the clip's
//    transpose taken back off, so what is written down plays back as what was
//    played. A note over a gap in that generator's row has nowhere to go and
//    is dropped.
//
// Timing. The device callbacks arrive on the MIDI thread and everything they
// touch -- the model, the Edit, the live MIDI injection -- is message thread
// only, so each event is stamped with the wall clock where it lands and
// carried across. The message thread reads the playhead (which is a direct
// read, not the UI's copy of it) and subtracts the time the event spent
// waiting, which puts it back where it was played to within a millisecond or
// so rather than within a message-loop tick.
//
// And a third job, which needs neither record nor a rolling transport:
// everything played is kept, so Capture can make a pattern of the last phrase
// after the fact (see model/Capture.h). The computer keyboard is one more
// input among the devices (see TypingKeyboard.h), so it can do all three.
class MidiInputController : private juce::MidiKeyboardStateListener,
                            private juce::AsyncUpdater,
                            private juce::ChangeListener,
                            private juce::Timer
{
public:
    // `inputs` are the keyboards plugged in (AudioDevices.h); nullptr for
    // none, only the typing keyboard (the tests). Not owned.
    MidiInputController (MidiInputs* inputs, model::Song, juce::UndoManager&);
    ~MidiInputController() override;

    void setSong (model::Song);

    // The generator that sounds what comes in, and the pattern a recording
    // lands in while the app is in pattern mode. Both come from the app's one
    // selection, so this is called wherever that moves.
    void setTarget (const juce::String& generatorId, const juce::String& patternId);

    // Handles every key already queued, now rather than at the message
    // thread's next turn. setTarget and setSong do this first: a key that
    // went down before the selection moved sounds, and ends, where it was
    // played. Tests use it so as not to depend on how long a pump takes.
    void handlePendingEvents()  { handleUpdateNowIfNeeded(); }

    void setPatternMode (bool);

    // Every key on every keyboard let go, whether or not its release ever
    // comes: a note being recorded ends here. Keys struck after play as ever.
    void releaseAllKeys();

    // The engine playing the song (carve-core's playback): keys sound
    // through it, and a recording follows its playhead.
    class OtherEngine
    {
    public:
        virtual ~OtherEngine() = default;
        // Beats into the song while it plays; none while it is stopped.
        virtual std::optional<double> getPlayheadBeat() = 0;
        // A key into `generatorId`'s instrument: struck at `velocity`
        // (1..127), released at 0.
        virtual void playLive (const juce::String& generatorId, int pitch, int velocity) = 0;
    };

    // nullptr: keys sound nowhere. Not owned; it must outlive its use here.
    void setOtherEngine (OtherEngine* other)  { otherEngine = other; }

    bool isRecording() const  { return recording; }

    // Arming and disarming. Recording needs the transport rolling: the caller
    // starts it, and this turns itself off when it stops.
    void setRecording (bool shouldRecord);

    // Whether anything can be played: a MIDI input, or the computer keyboard
    // switched on. What the record button greys itself out on.
    bool hasMidiInput() const  { return ! listeningTo.empty() || typing.isEnabled() || screenKeyboardShown; }

    // The touch build's on-screen keyboard plays into the typing keyboard's
    // state (see OnScreenKeyboard.h), and counts as an input while it is up.
    void setScreenKeyboardShown (bool shown)  { screenKeyboardShown = shown; }

    // Fired when recording turns itself off, so the button can follow.
    std::function<void (bool recording)> onRecordingChanged;

    TypingKeyboard& getTypingKeyboard()  { return typing; }

    // Whether anything has been played (and let go) since the last capture.
    bool canCapture() const  { return ! played.empty(); }

    // Everything played since the last clearPlayed, in order of the starts:
    // what Capture makes its pattern from (GeneratorController::capturePattern).
    const std::vector<model::capture::PlayedNote>& getPlayed() const  { return played; }

    // Once captured, so a second press does not make the same pattern twice.
    void clearPlayed()  { played.clear(); }

private:
    OtherEngine* otherEngine = nullptr;

    // Seconds into the song where the playhead is now, negative when it is
    // not rolling. Straight off the playhead rather than off the
    // transport's copy of it, which is only refreshed for the UI.
    std::optional<double> currentPlayheadBeat();
    // One key press or release, as it arrived, and from which keyboard: the
    // typing keyboard's state or a device's.
    struct Event
    {
        bool isNoteOn = false;
        int pitch = 0;
        int velocity = 0;
        double wallClockMs = 0.0;
        const juce::MidiKeyboardState* source = nullptr;
        int channel = 1;
    };

    // Where a key's note goes: the target as it was when the key went down.
    // A selection change while the key is held must not send the release --
    // the note-off, or the recorded note -- somewhere else.
    struct Target
    {
        juce::String generatorId, patternId;
        bool patternMode = true;
    };

    // A key that is down: where it started, so the release can write the note.
    // A key is a note on a channel of one keyboard, the same thing its
    // MidiKeyboardState keeps a bit for: a release ends the press on the same
    // keyboard, never one of the same pitch on another (spec/notes.qnt).
    struct Held
    {
        const juce::MidiKeyboardState* source = nullptr;
        int channel = 1;
        int pitch = 0;
        int velocity = 0;
        double startBeat = 0.0;   // edit beats, not pattern beats
        bool recorded = false;    // false when the press was not being recorded
        double captureBeat = 0.0; // on the capture clock, see captureClock
        std::optional<double> barPhase;
        Target target;
    };

    // Where a note played at a given moment belongs.
    struct Destination
    {
        model::Pattern pattern { juce::ValueTree() };
        double beat = 0.0;        // into the pattern
        double patternLength = 1.0;
        int transpose = 0;
    };

    void handleNoteOn (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;
    void handleNoteOff (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void handleAsyncUpdate() override;
    void timerCallback() override;

    void refreshDevices();
    void stopListening();

    void push (Event);
    void handleEvents (const std::vector<Event>&);
    void handleEvent (const Event&, double nowMs, std::optional<double> playheadBeat);
    void release (std::vector<Held>::iterator, double endBeat, double captureEndBeat);
    void releaseHeldFrom (const std::vector<const juce::MidiKeyboardState*>&);

    Target currentTarget() const  { return { targetGeneratorId, targetPatternId, patternMode }; }
    void sound (const Target&, int pitch, int velocity, bool noteOn);

    std::optional<Destination> destinationFor (const Target&, double editBeat) const;
    void writeNote (const Held&, double endBeat);
    void finishHeldNotes (double endBeat);

    // Beats of wall time, at the tempo of the moment: the clock capture
    // stamps with, which keeps running forward where the playhead loops or
    // stands still.
    double captureClock (double wallClockMs, double bpm);

    MidiInputs* inputs = nullptr;
    model::Song song;
    juce::UndoManager& undoManager;

    juce::String targetGeneratorId, targetPatternId;
    bool patternMode = true;
    bool recording = false;

    // The inputs being listened to, held so they outlive the listener
    // registration rather than only for as long as the list of them
    // happens to.
    std::vector<std::shared_ptr<MidiInputs::Input>> listeningTo;

    juce::CriticalSection eventLock;
    std::vector<Event> events;

    std::vector<Held> held;

    // Everything played, in order of the starts, for capture to pick through.
    std::vector<model::capture::PlayedNote> played;
    double captureBeatNow = 0.0;
    double captureWallClockMs = -1.0;

    TypingKeyboard typing;
    bool screenKeyboardShown = false;

    // Where the playhead was the last time it was looked at, so a note still
    // down when the transport stops has an end to be given.
    double lastPlayheadBeat = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiInputController)
};

} // namespace carve::app

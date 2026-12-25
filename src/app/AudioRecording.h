#pragma once

#include <functional>
#include <optional>

#include <juce_events/juce_events.h>

#include "AudioInput.h"
#include "model/SongModel.h"
#include "sync/AudioRecorder.h"

namespace carve::app
{

// A take from the record button to the clip: asks to use the microphone,
// opens it, runs the song, and puts what was played on the audio track it was
// recorded for. Every way out of a take ends the same way, in finish(): the
// button, the transport stopped, the input unplugged, the disk full, another
// song opened.
//
// spec/recording.qnt is this as a state machine; keep the two in step.
class AudioRecording : private juce::Timer
{
public:
    // The transport and the windows, as a take needs them.
    struct Host
    {
        std::function<bool()> isPlaying;
        std::function<double()> getPositionBeat;
        // Runs the song from where it is, `bars` of clicks counted in first;
        // not a promise that it does.
        std::function<void (int bars)> play;
        // A click on the beats, from now on or no more.
        std::function<void (bool)> setMetronome;
        std::function<void()> stop;
        // While true the song runs straight on past its loop, in Song mode.
        std::function<void (bool)> setStraightOn;
        std::function<void (const juce::String& title, const juce::String& message)> tell;
        // A new file for a take of this track.
        std::function<juce::File (const juce::String& trackName)> newFile;
    };

    enum class State { idle, asking, opening, recording };

    static constexpr double longestSeconds = 600.0;   // a clip is played from memory
    static constexpr const char* channelsKey = "recordChannels";
    static constexpr const char* countInKey = "recordCountIn";
    static constexpr const char* metronomeKey = "recordMetronome";
    static constexpr const char* offsetKey = "recordOffsetMs";
    // The file of the take running now: one found here at launch is a take
    // the app never got to put in its song.
    static constexpr const char* runningKey = "recordingTake";

    AudioRecording (RecordingInput&, sync::AudioRecorder&, juce::PropertiesFile&, juce::UndoManager&, model::Song, Host);
    ~AudioRecording() override;

    void setSong (model::Song);

    State getState() const  { return state; }
    bool isActive() const   { return state != State::idle; }
    // The track being recorded, and the beat its take began at.
    juce::String getTrackId() const     { return isActive() ? trackId : juce::String(); }
    std::optional<double> getStartBeat() const;

    void start (const juce::String& audioTrackId);
    // Ends the take, whatever it had come to, and places what there is.
    void finish();

    // The input, open to look at its level with nothing recorded. It stays
    // open for as long as this is on; asks first, as a take does.
    void setListening (bool);
    bool isListening() const  { return listening; }
    // The input is open, for either reason.
    bool isInputOpen() const  { return input.isOpen(); }

    int getChannels() const;
    void setChannels (int);
    bool isCountedIn() const             { return settings.getBoolValue (countInKey, true); }
    void setCountedIn (bool on)          { settings.setValue (countInKey, on); }
    bool hasMetronome() const            { return settings.getBoolValue (metronomeKey, true); }
    void setMetronome (bool on);
    // Moves every take from now on, in ms: later is more.
    double getOffsetMs() const;
    void setOffsetMs (double);

    // The take the last run left behind, once: none when it ended as it should.
    static std::optional<juce::File> takeLeftBehind (juce::PropertiesFile&);

    std::function<void()> onChanged;   // getState, or whether the input is open

    void tick();   // the timer's, 20 times a second

private:
    void timerCallback() override  { tick(); }
    void setState (State);
    void withPermission (std::function<void()> allowed);
    void prepare();
    void run();
    void place (const sync::AudioRecorder::Take&);
    void inputLost();
    // Closes it once nothing needs it, and nothing playing would hear it go.
    void letGoOfInput();
    bool openInput();
    double secondsAt (double beat) const;

    RecordingInput& input;
    sync::AudioRecorder& recorder;
    juce::PropertiesFile& settings;
    juce::UndoManager& undoManager;
    model::Song song;
    Host host;

    State state = State::idle;
    juce::String trackId;
    double startBeat = 0.0;
    bool listening = false;
    int turn = 0;   // which start() an answer that comes later belongs to
    // How far the song has run since: not at all while it is counted in. Sent
    // elsewhere (by more than the time gone by), it has not run.
    enum class Ran { no, yes, sentElsewhere };
    Ran ran = Ran::no;
    double startMs = 0.0;
    Ran lookAtSong();
    // Where the song was at the last tick, by its own clock and the wall's.
    double lastSeconds = 0.0, lastMs = 0.0;

    JUCE_DECLARE_WEAK_REFERENCEABLE (AudioRecording)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioRecording)
};

} // namespace carve::app

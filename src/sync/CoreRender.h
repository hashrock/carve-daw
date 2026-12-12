#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"

namespace te = tracktion;

struct CarveAnalysis;   // carve_engine.h
struct CarveDry;
struct CarveEngine;
struct CarveEngineAudio;

// An experiment toward replacing tracktion's playback with carve-core's (the
// Rust engine in carve-core/; carve-core/docs/README.md): a song rendered with
// carve-core deciding when every note sounds and mixing the tracks, while
// the instruments are still this app's plugins, set up by EditSync exactly as
// for playback and called directly, outside tracktion's graph.
//
// Only under CARVE_RUST_WAVETABLE, which links carve-core. What it carries:
// generators playing patterns, insert effects, sidechains, volume and pan
// automation, audio clips, groups, returns and sends, the master's effects,
// mute and solo, the pan law and the tempo map. A generator whose sound this
// does not carry yet (external plugins, stretched or looped audio...) is
// listed in `skipped` rather than guessed at.
namespace carve::sync
{

// The song as carve-core reads it (its song.rs), each generator a track whose
// instrument is { "type": "hosted", "generator": <id> } and whose clips are
// the MIDI clips EditSync made in `edit`. What it leaves out goes in `skipped`.
juce::var toCoreSong (te::Edit& edit, const model::Song&, double sampleRate, juce::StringArray& skipped);

struct CoreRender
{
    juce::AudioBuffer<float> audio;
    juce::StringArray skipped;   // what was left out, and why
};

// `edit` must have been synced from `song` (syncSongToEdit). Renders
// `lengthSeconds` from the start in `blockSize` blocks; an error on failure.
std::optional<CoreRender> renderWithCore (te::Edit& edit, const model::Song& song, double sampleRate,
                                          double lengthSeconds, juce::String& error);

// The mix analysed by carve-core (its analysis.rs): the song rendered with
// every track's stem, then where tracks and the master clip and which tracks
// share a low band. Prepared and destroyed on the message thread, where the
// instruments are made and let go of; `run` may go on another thread.
class CoreAnalysis
{
public:
    // `edit` must have been synced from `song` and outlive the analysis.
    // Nothing (and `error`) on failure.
    static std::unique_ptr<CoreAnalysis> prepare (te::Edit& edit, const model::Song& song, double sampleRate,
                                                  juce::String& error);
    ~CoreAnalysis();

    CoreAnalysis (const CoreAnalysis&) = delete;
    CoreAnalysis& operator= (const CoreAnalysis&) = delete;

    // Renders and measures, once: the report as carve-core's JSON.
    std::optional<juce::String> run (juce::String& error);

    // What the analysis leaves out, and why (as CoreRender::skipped).
    const juce::StringArray& getSkipped() const  { return skipped; }

    // Every track's dry signal: what its instrument and audio clips made,
    // before its effects. Kept by an analysis told to before it runs; played
    // by another analysis of the same song in place of its instruments, so
    // that only effects, faders and the mix render (the same bits, with the
    // same settings). Shared by any number of analyses. It also holds each
    // track's signal after its fader from the render that made it, which
    // replayChanged copies the unchanged tracks from.
    class Dry
    {
    public:
        explicit Dry (::CarveDry* d) : handle (d) {}
        ~Dry();
        Dry (const Dry&) = delete;
        Dry& operator= (const Dry&) = delete;

        // Track `index` (the report's track order), lined up with its stem:
        // copied out, as it is kept without its silent blocks.
        bool track (size_t index, std::vector<float>& left, std::vector<float>& right) const;
        // Bytes held, dry signals and signals after the faders together.
        size_t bytes() const;

    private:
        friend class CoreAnalysis;
        ::CarveDry* handle;
    };

    // Before run: keep the dry signals; after it, take them (null if none).
    // After a replay, takeDry hands over the same dry signals with this
    // render's signals after the faders: the Dry for the next replayChanged.
    void captureDry();
    std::shared_ptr<Dry> takeDry();
    // Before run: play `dry` (kept from this song) instead of instruments.
    bool replayDry (std::shared_ptr<Dry> dry, juce::String& error);
    // replayDry, re-rendering only the tracks marked in `changed` (the
    // report's track order) and those whose sidechains hear them; the rest
    // are copied from `dry`, and their measurements reused, not measured. Every track whose effects or fader differ from
    // the render that made `dry` must be marked. How many tracks re-render,
    // or -1 with `error` filled.
    int replayChanged (std::shared_ptr<Dry> dry, const std::vector<bool>& changed, juce::String& error);

    // After run: stem `index` (the report's track order), or the mix for
    // SIZE_MAX. Valid while the analysis lives.
    bool stem (size_t index, const float*& left, const float*& right, size_t& length) const;

private:
    CoreAnalysis() = default;

    ::CarveAnalysis* handle = nullptr;
    juce::StringArray skipped;
    std::shared_ptr<Dry> replaying;   // kept alive while this plays it
};

// carve-core playing the song on the audio device in tracktion's place: the
// experiment's second step (CARVE_CORE_PLAYBACK=1). It plays `edit`'s own
// plugins -- the ones the user hears and edits, so a knob turned is heard at
// once -- which tracktion must then leave alone: its playback context stays
// freed while this lives. Everything but the device's callback on the
// message thread.
class CorePlayback : private juce::AudioIODeviceCallback,
                     private juce::AsyncUpdater,
                     private juce::Timer
{
public:
    // Starts on `devices`' current device, silent until a song is loaded.
    // Nothing (and `error`) if carve-core would not start.
    static std::unique_ptr<CorePlayback> start (te::Edit& edit, juce::AudioDeviceManager& devices, juce::String& error);
    ~CorePlayback() override;

    CorePlayback (const CorePlayback&) = delete;
    CorePlayback& operator= (const CorePlayback&) = delete;

    // The song as `edit` has it now (sync it first): what did not change
    // plays on through the swap. False, with `error`, if carve-core refused
    // it; the last song it took plays on.
    bool load (const model::Song& song, juce::String& error);
    // What the last load left out, and why (as CoreRender::skipped).
    const juce::StringArray& getSkipped() const  { return skipped; }

    void play();
    void stop();
    bool isPlaying() const  { return playing; }

    // Off the device while tracktion renders the same Edit (an export, a
    // bounce): its plugins are the ones playback calls, and two threads
    // must not. Stops, and calls nothing until let go; the device hears
    // silence from it meanwhile.
    void setSuspended (bool shouldBeSuspended);
    bool isSuspended() const  { return suspended; }
    // Seconds into the song. Moving releases what sounds.
    void setPosition (double seconds);
    // Where playback is, as the device last rendered it (or as just set).
    double getPosition();
    // Loops start..end (seconds) while `looping`, else plays on through.
    void setLoop (bool looping, double start, double end);
    // Samples the device's sound lags the song by: the effects' latency, as
    // carve-core lines the tracks up for it (an export drops as many).
    int getLatencySamples() const;

    // A key played live into `generatorId`'s instrument from the device's
    // next block, playing or not: struck at `velocity` (1..127), released
    // at 0. Held until released, through stops, seeks and reloads. False
    // when the song has no track for that generator.
    bool playLive (const juce::String& generatorId, int note, int velocity);
    // A note the piano roll lets be heard, as tracktion's guide notes are
    // (AudioTrack::playGuideNote, stopping the others first, with
    // autorelease): the ones still sounding are released, this one struck,
    // and released 100 ms after.
    void playGuideNote (const juce::String& generatorId, int note, int velocity);

    // What a meter shows: the loudest sample (a gain) on each side of a
    // generator's track (by its id, after its fader), a bus ("group:" or
    // "return:", then its id) or "master" since `reader` last asked. Each
    // reader has its own: two meters on the master each see every peak.
    // Nothing when the song has no such thing (a muted track, say).
    std::optional<std::pair<float, float>> takePeaks (const juce::String& id, const void* reader);

private:
    CorePlayback (te::Edit&, juce::AudioDeviceManager&);

    bool suspended = false;
    bool open (double sampleRate, juce::String& error);
    void close();

    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs, float* const* outputs,
                                           int numOutputs, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    // The device came back at another rate: the engine is made again at it.
    void handleAsyncUpdate() override;
    // Releases the guide notes.
    void timerCallback() override;

    te::Edit& edit;
    juce::AudioDeviceManager& devices;
    ::CarveEngine* engine = nullptr;
    ::CarveEngineAudio* audio = nullptr;   // the device's; freed only once it is off the device
    double rate = 0.0;
    std::atomic<double> deviceRate { 0.0 };
    std::vector<float> spare;   // a second channel for a mono device
    std::optional<model::Song> song;
    juce::StringArray skipped;
    bool playing = false;
    bool looping = false;
    double loopStart = 0.0, loopEnd = 0.0;
    std::optional<double> movedTo;   // a position set that the device has not rendered from yet
    double renderedBeforeMove = 0.0;
    std::vector<std::pair<juce::String, int>> guideNotes;   // sounding: generator, key
    // Per id, per reader: the peaks carve-core gave since that reader last
    // took them.
    std::map<juce::String, std::map<const void*, std::pair<float, float>>> peaksByReader;
};

// Puts a plugin in front of every generator's instrument that logs the MIDI
// it is handed to stderr ("MIDI <generator id> <sample> <bytes>"), as
// renderWithCore's host does under CARVE_LOG_MIDI: the two logs diff.
void logInstrumentMidi (te::Edit&);

} // namespace carve::sync

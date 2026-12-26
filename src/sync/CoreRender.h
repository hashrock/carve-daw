#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include "Click.h"
#include "ClipCache.h"
#include "CoreSong.h"
#include "TempoMap.h"
#include "plugins/EffectPreview.h"
#include "model/SongModel.h"

struct CarveAnalysis;   // carve_engine.h
struct CarveDry;
struct CarvePreview;
struct CarveEngine;
struct CarveEngineAudio;

// A song played and rendered by carve-core (the Rust engine in carve-core/;
// carve-core/docs/README.md): carve-core decides when every note sounds and
// mixes the tracks, and calls this app's plugins -- Carve's kernels, external
// plugins' instances -- through the host below. The song comes from the
// model (CoreSong.h), the plugins from what is kept for their model ids
// (ModelInstances.h).
//
// What it carries:
// generators playing patterns, insert effects, sidechains, volume and pan
// automation, audio clips, groups, returns and sends, the master's effects,
// mute and solo, the pan law and the tempo map. A generator whose sound this
// does not carry yet (external plugins, stretched or looped audio...) is
// listed in `skipped` rather than guessed at.
namespace carve::sync
{

// One engine's instrument host (CoreRender.cpp): what carve-core calls this
// app's plugins through. Each engine below has its own.
struct CoreHost;

struct CoreRender
{
    juce::AudioBuffer<float> audio;
    juce::StringArray skipped;   // what was left out, and why
};

// Renders `lengthSeconds` of `song` from the start; an error on failure.
// `mastering`: whether the mastering chain is heard.
std::optional<CoreRender> renderWithCore (const model::Song& song, double sampleRate, double lengthSeconds,
                                          juce::String& error, bool mastering = true);

// What an export or a bounce renders, after startRenderFile (RenderFile.h):
// the range (seconds), the rate and block size, the file, and which tracks --
// by the names the song gives them, a generator's id, "group:<id>" or
// "return:<id>" (a group brings the tracks that play through it, as
// tracktion's graph did); none, every one. useMasterPlugins off: no master
// effects and no master fader. checkNodesForAudio: an export of nothing is
// an error. mastering: whether the mastering chain is in the render.
struct CoreExportRequest
{
    juce::File destFile;
    juce::Range<double> time;
    double sampleRate = 44100.0;
    int blockSize = 512;
    std::optional<std::set<juce::String>> tracks;
    bool useMasterPlugins = true;
    bool checkNodesForAudio = true;
    bool mastering = true;
};

// What a stem or a bounce renders (CoreExportRequest::tracks): the track
// named `trackId` (a generator's id or "group:<id>") and every return bus,
// which brings its sends back with it; nothing else is in the render to feed
// those, so what comes back is only ever this track's.
std::set<juce::String> stemTrackIds (const model::Song&, const juce::String& trackId);

// An export or a bounce rendered by carve-core: the request after
// startRenderFile (RenderFile.h), written as a float WAV of the range, with
// the range's start stamped as the BWAV time reference, for finishRenderFile
// to make the destination from. A range from the song's start is the song
// from its first sample, the instruments starting there with nothing run
// before -- the same samples renderWithCore gives. A range from later in the
// song has carve-core play a little of what leads into it first
// (CoreExport::leadInSeconds) and throws that away, so what rings into the
// range from just before it -- a short note, an echo -- is in it.
//
// Prepared and destroyed on the message thread, where the instruments are
// made and let go of; renderNext may run on another. The Edit's plugins are
// the ones playback calls: nothing else may run them meanwhile (playback
// suspended, CorePlayback::setSuspended).
class CoreExport
{
public:
    // How much of the song before a range that starts later carve-core
    // plays first, and throws away.
    static constexpr double leadInSeconds = 1.0;

    // Nothing, and why, when it cannot be rendered. A track carve-core does
    // not carry yet is left out of the file, said in getSkipped: there is no
    // other engine to render it. `audition`: a pattern played in Pattern
    // mode instead of the song (a bounce of it).
    static std::unique_ptr<CoreExport> prepare (const CoreExportRequest&, const model::Song&, juce::String& error,
                                                const std::optional<Audition>& audition = std::nullopt);
    ~CoreExport();

    CoreExport (const CoreExport&) = delete;
    CoreExport& operator= (const CoreExport&) = delete;

    // Renders and writes the next block. True once there is nothing left to
    // do: the file is complete, or getError says why not.
    bool renderNext();
    const juce::String& getError() const  { return error; }

    // What was left out, and why (empty when nothing was).
    const juce::StringArray& getSkipped() const  { return skipped; }

    // 0..1 through the range.
    float getProgress() const  { return progress.load(); }

private:
    CoreExport();

    std::unique_ptr<CoreHost> host;   // outlives the engine (freed in the destructor)
    ::CarveEngine* engine = nullptr;
    ::CarveEngineAudio* audio = nullptr;
    std::unique_ptr<juce::AudioFormatWriter> writer;
    juce::AudioBuffer<float> block;
    // carve-core's output not written yet: `pending` samples from the start
    // of `rendered`, which it renders in blocks of the request's size.
    juce::AudioBuffer<float> rendered;
    int pending = 0;
    int blockSize = 0;             // the request's
    std::int64_t silentLeft = 0;   // the part of the range before the song: written as silence
    std::int64_t latencyLeft = 0;  // the lead-in and the output's lag: rendered, not written
    std::int64_t toWrite = 0;      // samples of the file still to write
    std::int64_t total = 0;
    juce::String error;
    juce::StringArray skipped;
    std::atomic<float> progress { 0.0f };
};

// The mix analysed by carve-core (its analysis.rs): the song rendered with
// every track's stem, then where tracks and the master clip and which tracks
// share a low band. Prepared and destroyed on the message thread, where the
// instruments are made and let go of; `run` may go on another thread.
class CoreAnalysis
{
public:
    // Nothing (and `error`) on failure. `mastering`: whether the mastering
    // chain is heard.
    static std::unique_ptr<CoreAnalysis> prepare (const model::Song& song, double sampleRate, juce::String& error,
                                                  bool mastering = true);

    // `prepare` in steps, for a window that must not stand still while the
    // song's singers synthesise their notes, which takes as long as it takes:
    // the request, then -- asked again and again -- whether they are done,
    // then the analysis. All on the message thread.
    struct Request
    {
        std::shared_ptr<const CoreSong> coreSong;
        std::optional<model::Song> song;
        double sampleRate = 0.0;
        juce::StringArray skipped;
    };
    static Request request (const model::Song& song, double sampleRate, bool mastering = true);
    static bool singersReady (const Request&, int timeoutMs);
    static std::unique_ptr<CoreAnalysis> prepare (const Request&, juce::String& error);

    ~CoreAnalysis();

    CoreAnalysis (const CoreAnalysis&) = delete;
    CoreAnalysis& operator= (const CoreAnalysis&) = delete;

    // Renders and measures, once: the report as carve-core's JSON. Another
    // thread may set `cancel` non-zero to stop it: then nothing, and `error`.
    std::optional<juce::String> run (juce::String& error, const std::atomic<std::int32_t>* cancel = nullptr);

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
    CoreAnalysis();

    std::unique_ptr<CoreHost> host;   // outlives the analysis (freed in the destructor)
    ::CarveAnalysis* handle = nullptr;
    juce::StringArray skipped;
    std::shared_ptr<Dry> replaying;   // kept alive while this plays it
};

// What one effect hears, rendered ahead of time by carve-core (its
// preview.rs) for the effect's window: the look-ahead preview
// (carve-core/docs/README.md, stage 4 item 14). The song is rewritten to play
// only the signal reaching effect `effectId` -- on a track, a group, a return
// or the master -- and, beside it, track `overlayTrackId`'s (a generator id;
// empty for none). It plays what playback plays: in Pattern mode, `audition`
// (LiveSync::getAudition) in place of the playlist. Its own instruments, made by a host of its own, so all of
// it -- `prepare`, `run` and the destructor -- runs on a worker thread and
// never holds up the message thread. Never the audio thread.
class CorePreview
{
public:
    using Signals = plugins::PreviewSignals;

    // The rate previews render at: low enough to be quick, high enough for
    // an EQ's picture to reach 16 kHz.
    static constexpr double sampleRate = 32000.0;

    // What the message thread hands the worker: the song as carve-core is
    // to play it, worked out from the model. A bypassed effect is previewed
    // as if it were on, so its window shows what it would do.
    struct Request
    {
        std::shared_ptr<const CoreSong> coreSong;
        juce::String effectId, overlayTrackId;
        std::optional<model::Song> song;   // a copy of its own, for the host
        bool hasSingers = false;   // with notes still to synthesise
    };
    static Request request (const model::Song& song, const juce::String& effectId, const juce::String& overlayTrackId,
                            const std::optional<Audition>& audition);

    // Whether the song's singers have their notes ready, waiting at most
    // `timeoutMs`; a preview renders only once they have.
    static bool singersReady (const Request&, int timeoutMs);

    // Any thread. Nothing (and `error`) on failure.
    static std::unique_ptr<CorePreview> prepare (const Request&, juce::String& error);

    // The message thread, in one step: request, wait for the singers, prepare.
    static std::unique_ptr<CorePreview> prepare (const model::Song& song, const juce::String& effectId,
                                                 const juce::String& overlayTrackId,
                                                 const std::optional<Audition>& audition, juce::String& error);
    ~CorePreview();

    CorePreview (const CorePreview&) = delete;
    CorePreview& operator= (const CorePreview&) = delete;

    // Renders song seconds [from, to) once (to 0: to the song's end; both 0:
    // the whole song). `cancel`, if given, is read between blocks: set, the
    // render stops and gives back nothing, with error "cancelled".
    std::optional<Signals> run (juce::String& error, double fromSeconds = 0.0, double toSeconds = 0.0,
                                const std::atomic<std::int32_t>* cancel = nullptr);

private:
    CorePreview();

    std::unique_ptr<CoreHost> host;   // outlives the preview (freed in the destructor)
    ::CarvePreview* handle = nullptr;
};

// What decides whether a preview must render again: the song's tree with the
// previewed effect's own settings left out (turning its knobs changes what it
// does, not what it hears), the overlay, and the audition (which the tree does
// not hold: picking another pattern in Pattern mode). Equal keys, the same preview.
std::int64_t effectPreviewKey (const juce::ValueTree& songState, const juce::String& effectId,
                               const juce::String& overlayTrackId, const std::optional<Audition>& audition);

// carve-core playing the song on the audio device. It plays the plugins kept
// for the song's model ids (LiveSync) -- the ones the user hears and edits,
// so a knob turned is heard at once. Everything but the device's callback on
// the message thread.
// Follows playback on the audio thread: what a recording is placed in the song
// by (AudioRecorder.h).
struct PlaybackTap
{
    struct Block
    {
        // Where in the song, in samples at `rate`, the sound this block ends
        // with is; -1 while stopped.
        std::int64_t songEnd = -1;
        double rate = 0.0;
        int numSamples = 0;
        // When its first sample leaves the device, on the host's clock, in
        // nanoseconds; negative when the device does not say.
        double hostTimeNs = -1.0;
        // What came in with it, from a device opened both ways.
        const float* const* inputs = nullptr;
        int numInputs = 0;
    };

    virtual ~PlaybackTap() = default;
    virtual void blockPlayed (const Block&) noexcept = 0;
};

class CorePlayback : private juce::AudioIODeviceCallback,
                     private juce::AsyncUpdater,
                     private juce::Timer
{
public:
    // Starts on `devices`' current device, silent until a song is loaded.
    // Nothing (and `error`) if carve-core would not start.
    static std::unique_ptr<CorePlayback> start (juce::AudioDeviceManager& devices, juce::String& error);
    ~CorePlayback() override;

    CorePlayback (const CorePlayback&) = delete;
    CorePlayback& operator= (const CorePlayback&) = delete;

    // The song, listened to as `listening` says, with the plugins kept for
    // it now (LiveSync: sync it first): what did not change plays on through
    // the swap. False, with `error`, if carve-core refused it: the version of
    // the song it took last plays on, or nothing does, when there is none or
    // it is another document's (startOver). Loading again is how to retry.
    bool load (const model::Song& song, juce::String& error, const Listening& listening = {});
    // Why the song handed over last is not what plays; empty when it is.
    const juce::String& getLoadError() const  { return loadError; }
    // Whether there is anything to play: after a load that failed, an
    // earlier version of the song.
    bool hasSong() const  { return loadedTempo != nullptr; }
    // After every load, taken or refused (getLoadError), the ones made here
    // when the device comes back at another rate included.
    std::function<void()> onLoaded;
    // The next load plays on with nothing of the song playing now: its
    // instruments and effects, and what they still sound, go with it. For
    // another document (MainComponent::loadSong), whose plugins may share
    // ids with this one's without being the same.
    void startOver();
    // The next load silences everything that sounds, whatever it is stuck
    // on: startOver, and the external plugins, which stay the same
    // instances, reset and sent every kind of note-off. Playing plays on.
    void resetSound();
    // What the last load left out, and why (as CoreRender::skipped).
    const juce::StringArray& getSkipped() const  { return skipped; }
    // Where the last load's time went, in ms: the song made from the model
    // for carve-core, handing it over (makeCarveSong), carve-core preparing
    // the arrangement and handing that to the device (the app's
    // CARVE_PERF lines).
    struct LoadTimes
    {
        double convert = 0.0, handOver = 0.0, prepare = 0.0, replace = 0.0;
    };
    const LoadTimes& getLoadTimes() const  { return loadTimes; }

    void play();
    void stop();
    bool isPlaying() const  { return playing; }

    // Off the device while an export or a bounce renders
    // (MainComponent::updateCoreSuspension): two threads must not call the
    // same plugin instance. Stops, and calls nothing until let go; the device hears
    // silence from it meanwhile.
    void setSuspended (bool shouldBeSuspended);
    bool isSuspended() const  { return suspended; }
    // Moves playback to `beat` of the song, releasing what sounds. In beats
    // for the reason setLoop is.
    void setPositionBeat (double beat);
    // Where playback is, as the device last rendered it (or as just set).
    double getPositionBeat();
    // The same in seconds into the song loaded last, which is not yet the
    // one being edited when its tempo has just changed.
    double getPosition();
    // Loops start..end (in beats) while `looping`, else plays on through.
    // Beats, not seconds: seconds are only right for one tempo, and this can
    // be called before or after the song it is meant for is loaded.
    void setLoop (bool looping, double startBeat, double endBeat);
    // Samples the device's sound lags the song by: the effects' latency, as
    // carve-core lines the tracks up for it (an export drops as many).
    int getLatencySamples() const;

    // A key played live into `generatorId`'s instrument from the device's
    // next block, playing or not: struck at `velocity` (1..127), released
    // at 0. Held until released, through stops, seeks and reloads. False
    // when the song has no track for that generator.
    bool playLive (const juce::String& generatorId, int note, int velocity);
    // A note the piano roll lets be heard, as tracktion's guide notes were
    // (AudioTrack::playGuideNote, stopping the others first, with
    // autorelease): the ones still sounding are released, this one struck,
    // and released 100 ms after.
    void playGuideNote (const juce::String& generatorId, int note, int velocity);
    // Whether one is still to be released, by a timer that a busy machine
    // may bring round late.
    bool hasGuideNotes() const  { return ! guideNotes.empty(); }

    // Plays once `bars` have been counted in with a click, in the time where
    // it starts; at once with none.
    void playCountedIn (int bars);
    // A click on the song's beats, for whoever plays along. The device's: no
    // render has it.
    void setMetronome (bool on);

    // Tells `tap` of every block from here on; nullptr for none. Not owned;
    // once this returns, the one before it is not called again.
    void setTap (PlaybackTap* tap);

    // What a meter shows: the loudest sample (a gain) on each side of a
    // generator's track (by its id, after its fader), a bus ("group:" or
    // "return:", then its id) or "master" since `reader` last asked. Each
    // reader has its own: two meters on the master each see every peak.
    // Nothing when the song has no such thing (a muted track, say).
    std::optional<std::pair<float, float>> takePeaks (const juce::String& id, const void* reader);

    // Its callback on the device: for the benchmark (CoreSongBench.cpp),
    // which takes it off and times it inside one of its own.
    juce::AudioIODeviceCallback& getDeviceCallback()  { return *this; }

private:
    explicit CorePlayback (juce::AudioDeviceManager&);

    bool suspended = false;
    bool open (double sampleRate, juce::String& error);
    void close();
    bool handSongOver (juce::String& error);
    // Plays nothing until the next load.
    void unload();
    void letGoOfInstances();

    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs, float* const* outputs,
                                           int numOutputs, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    // The device came back at another rate: the engine is made again at it.
    void handleAsyncUpdate() override;
    // Releases the guide notes.
    void timerCallback() override;

    juce::AudioDeviceManager& devices;
    // Playback's host, kept through every engine made again at a new rate.
    std::unique_ptr<CoreHost> host;
    ::CarveEngine* engine = nullptr;
    ::CarveEngineAudio* audio = nullptr;   // the device's; freed only once it is off the device
    double rate = 0.0;
    std::atomic<double> deviceRate { 0.0 };
    void updateClick();
    std::unique_ptr<Click> click;             // made with the engine, at its rate
    std::unique_ptr<Click::Beats> clickBeats;
    bool metronome = false;
    int countInBars = 0;
    PlaybackTap* tap = nullptr;   // under the device manager's callback lock
    std::vector<float> spare;   // a second channel for a mono device
    // The song handed over last and how it is listened to, taken or not: what
    // is loaded again at a new rate. What plays is loadedTempo's.
    std::optional<model::Song> wantedSong;
    Listening wantedListening;
    juce::String loadError;
    bool otherDocument = false;   // startOver, and nothing loaded since
    juce::StringArray skipped;
    LoadTimes loadTimes;
    // Each generator's MIDI clips from the last load, for the next to reuse.
    ClipCache clipCache;
    bool playing = false;
    // The loop as it was asked for, and as carve-core last had it, in
    // seconds at the tempo of the song it plays (loadedTempo). That may not
    // be `wantedSong`'s, which is the document itself and may have been edited.
    void sendLoop();
    bool looping = false;
    double loopStartBeat = 0.0, loopEndBeat = 0.0;
    std::unique_ptr<TempoMap> loadedTempo;   // none before a song is loaded
    std::optional<std::pair<double, double>> sentLoop;
    std::optional<double> movedTo;   // a position set (a beat) that the device has not rendered from yet
    double renderedBeforeMove = 0.0;
    std::vector<std::pair<juce::String, int>> guideNotes;   // sounding: generator, key
    // Per id, per reader: the peaks carve-core gave since that reader last
    // took them.
    std::map<juce::String, std::map<const void*, std::pair<float, float>>> peaksByReader;
    // Hands the windows what the effects carve-core plays itself reported
    // (their meters), 30 times a second.
    juce::TimedCallback nativeMeters;
};

} // namespace carve::sync

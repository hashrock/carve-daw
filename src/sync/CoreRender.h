#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"

namespace te = tracktion;

struct CarveAnalysis;   // carve_engine.h
struct CarveDry;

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

// Puts a plugin in front of every generator's instrument that logs the MIDI
// it is handed to stderr ("MIDI <generator id> <sample> <bytes>"), as
// renderWithCore's host does under CARVE_LOG_MIDI: the two logs diff.
void logInstrumentMidi (te::Edit&);

} // namespace carve::sync

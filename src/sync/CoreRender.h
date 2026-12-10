#pragma once

#include <memory>
#include <optional>

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"

namespace te = tracktion;

struct CarveAnalysis;   // carve_engine.h

// An experiment toward replacing tracktion's playback with carve-core's (the
// Rust engine in ../carve-core; docs/carve-core.md): a song rendered with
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

private:
    CoreAnalysis() = default;

    ::CarveAnalysis* handle = nullptr;
    juce::StringArray skipped;
};

// Puts a plugin in front of every generator's instrument that logs the MIDI
// it is handed to stderr ("MIDI <generator id> <sample> <bytes>"), as
// renderWithCore's host does under CARVE_LOG_MIDI: the two logs diff.
void logInstrumentMidi (te::Edit&);

} // namespace carve::sync

#pragma once

#include <optional>

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"

namespace te = tracktion;

// An experiment toward replacing tracktion's playback with carve-core's (the
// Rust engine in ../carve-core; docs/carve-core.md): a song rendered with
// carve-core deciding when every note sounds and mixing the tracks, while
// the instruments are still this app's plugins, set up by EditSync exactly as
// for playback and called directly, outside tracktion's graph.
//
// Only under CARVE_RUST_WAVETABLE, which links carve-core. What is covered so
// far: generators playing patterns, with their volume, pan, mute and solo,
// the master volume, the pan law and the tempo map. A generator whose sound
// this does not carry yet (effects, sends, automation, sidechains, audio
// clips, external plugins...) is listed in `skipped` rather than guessed at.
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

// Puts a plugin in front of every generator's instrument that logs the MIDI
// it is handed to stderr ("MIDI <generator id> <sample> <bytes>"), as
// renderWithCore's host does under CARVE_LOG_MIDI: the two logs diff.
void logInstrumentMidi (te::Edit&);

} // namespace carve::sync

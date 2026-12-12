#pragma once

#include <map>
#include <memory>
#include <optional>

#include <tracktion_engine/tracktion_engine.h>

#include "EditSync.h"
#include "ModelInstances.h"
#include "model/SongModel.h"

namespace te = tracktion;

namespace carve::sync
{

// How the song is listened to, which the song does not say either: Pattern
// mode's auditioned patterns in place of the playlist, and whether the
// mastering chain is heard (EditSync::setAudition, setMasteringActive).
struct Listening
{
    std::optional<Audition> audition;
    bool mastering = true;
};

// The song as carve-core reads it (its song.rs), made from the model: each
// sounding generator a track whose instrument is { "type": "hosted",
// "generator": <id> } -- or silence, for an audio generator -- whose clips
// are compiled from its patterns as EditSync compiles them for tracktion
// (ClipContent.h), and whose MIDI is what tracktion's playback would send.
// What it leaves out goes in `skipped`.
//
// `instances` only answers for the singers, whose triggers name the notes
// their instance has prepared; it is asked nothing else. The pass that
// prepares them is EditSync's own when nothing has changed since
// (detail::compileClipsPreparing), so a song made again re-plans nothing. `engine` reads the
// audio clips' files: what they say of themselves (a loop tracktion would
// stretch), and a file that is not a WAV decoded for carve-core.
juce::var coreSongOf (const model::Song&, double sampleRate, const Listening&, CoreInstances& instances,
                      te::Engine& engine, juce::StringArray& skipped);

} // namespace carve::sync

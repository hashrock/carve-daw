#pragma once

#include <map>
#include <memory>
#include <optional>

#include <tracktion_engine/tracktion_engine.h>

#include "Audition.h"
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
    // The app's own two at the master's end, after everything a file gets:
    // the reference player (A/B) and the analyzer. Only as it plays.
    bool monitors = false;
};

// Their effect ids in carve-core's song; their Shared is LiveShared's under
// LiveShared::effectKey of these (MainComponent makes the windows' shells
// with it), and ModelInstances answers for them.
inline constexpr const char* referencePlayerEffectId = "app-reference-player";
inline constexpr const char* masterAnalyzerEffectId = "app-master-analyzer";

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
// (detail::compileClipsPreparing), so a song made again re-plans nothing. An audio
// clip's file is read for what it says of itself (a loop tracktion would
// stretch), and one that is not a WAV is decoded for carve-core.
// Whether an audio file says it is a loop or a note, which tracktion's
// insertClipWithState played to the song's tempo or key: its loop
// information (a LOOPINFO of tracktion's own, an ACID or AIFF chunk, Core
// Audio's tempo and key) is loopable -- not a one-shot, with beats and a time
// signature -- or has a root note. carve-core plays neither, and leaves such
// a clip's track out.
bool saysItIsALoopOrANote (const juce::File&, juce::AudioFormatManager& readers);

juce::var coreSongOf (const model::Song&, double sampleRate, const Listening&, CoreInstances& instances,
                      juce::StringArray& skipped);

} // namespace carve::sync

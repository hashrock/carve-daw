#pragma once

#include "EditSync.h"
#include "EngineIds.h"

// EditSync's clips: the wave clips of an audio generator's placements, and
// the MIDI clips of an instrument's, whose contents ClipContent.h compiles.
namespace carve::sync::detail
{

// The placement id stamped on a wave clip EditSync built, or empty.
juce::String getAudioClipId (const te::Clip&);

void syncAudioClips (const model::Song&, const model::Generator&, te::Edit&, te::AudioTrack&);
bool repositionPatternClips (const model::Song&, const model::Generator&, te::Edit&, te::AudioTrack&);

const char* clipsScopeName (sync::NoteContent);

void rebuildClips (const model::Song&, const model::Generator&, te::Edit&, te::AudioTrack&,
                   const Audition* audition, double auditionLoopBeats);

} // namespace carve::sync::detail

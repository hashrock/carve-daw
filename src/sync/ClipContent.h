#pragma once

#include <vector>

#include "Audition.h"
#include "InstrumentTypes.h"
#include "TempoSequence.h"
#include "model/SongModel.h"
#include "plugins/UtauSinger.h"
#include "plugins/VocalModelSinger.h"

// What a MIDI clip holds for one placement of a pattern: its notes,
// controller curves and SysEx triggers, compiled from the model, for the
// song carve-core plays (CoreSong.h). compileClips picks the compiler by the
// instrument's NoteContent. ClipContent.cpp has the notes and the
// controllers; TriggerContent.cpp the four instruments that are told more
// than a note-on can say (the UTAU and modelled singers, the break slicer and
// the electric bass).
namespace carve::sync::detail
{

// One MIDI note as a placement wants it, expanded for looping, transpose
// and cut-off.
struct WantedNote
{
    int pitch;
    double startBeats, lengthBeats;
    int velocity;
};

// A pattern's controller curves as the clip's MIDI controller events: a
// type (controllerType, or a CC's number), 14-bit values (the pitch wheel's 8192 is
// its rest). A straight line between two points becomes steps of
// controllerStepBeats, fine enough that a bend glides rather than
// climbs stairs; repeats of the pattern repeat the curve, and the clip's
// end puts the wheel back at rest so nothing after it is left bent.
namespace controllerType
{
    // A controller event that is not a CC (whose type is its number, 0-127):
    // the numbers tracktion's MIDI clips gave them, which the clip content
    // has kept speaking (CoreSong.cpp reads them).
    inline constexpr int programChange = 0x1001;
    inline constexpr int aftertouch = 0x1004;
    inline constexpr int pitchWheel = 0x1005;
    inline constexpr int channelPressure = 0x1007;
}

struct WantedController
{
    int type;
    double beat;
    int value;
};

// A singer's clips carry no notes: a sung note starts before its beat and
// depends on its neighbours, so each one is prepared by the singer and
// played by a trigger placed where its sound begins (see UtauSinger).
// The trigger is the SysEx itself.
struct WantedTrigger
{
    double startBeats;
    juce::MemoryBlock data;   // the SysEx payload, without F0/F7
};

std::vector<WantedNote> wantedNotesFor (const model::Pattern&, double patternLength,
                                        double clipLength, int transpose);

std::vector<WantedController> wantedControllersFor (const model::Generator&, const model::Pattern&,
                                                    double patternLength, double clipLength);

std::vector<WantedTrigger> wantedTriggersFor (plugins::UtauSinger& singer, const model::Pattern&,
                                              double patternLength, double clipLength, int transpose,
                                              double clipStartBeat, const TempoSequence& tempo);

std::vector<WantedTrigger> wantedVocalTriggersFor (plugins::VocalModelSinger& singer, const model::Pattern&,
                                                   double patternLength, double clipLength, int transpose,
                                                   double clipStartBeat, const TempoSequence& tempo,
                                                   const juce::String& clipKey);

void wantedBreakContentFor (const model::Pattern&, double patternLength, double clipLength,
                            int transpose, double clipStartBeat, const TempoSequence& tempo,
                            std::vector<WantedNote>& notes, std::vector<WantedTrigger>& triggers);

void wantedBassContentFor (const model::Pattern&, double patternLength, double clipLength,
                           int transpose, double clipStartBeat, const TempoSequence& tempo,
                           std::vector<WantedNote>& notes, std::vector<WantedTrigger>& triggers);

// One MIDI clip a generator plays: a placement on the playlist, or in
// Pattern mode the auditioned pattern from beat zero; where it sits, in
// beats, and what it holds.
struct CompiledClip
{
    juce::String id, name;   // the placement's id, the pattern's name
    double startBeat = 0.0, lengthBeats = 0.0;
    std::vector<WantedNote> notes;
    std::vector<WantedTrigger> triggers;
    std::vector<WantedController> controllers;
};

// Every clip of `generator`, in playlist order. A singer's triggers name
// notes its instance prepares as they are compiled: the caller brackets
// this with its beginPreparing and endPreparing, and passes the singer its
// type plays (null for the others). `audition` (with the loop it repeats
// to fill, auditionLengthBeats) in place of the playlist: Pattern mode.
std::vector<CompiledClip> compileClips (const model::Song&, const model::Generator&,
                                        const TempoSequence& tempo,
                                        plugins::UtauSinger* singer, plugins::VocalModelSinger* vocalModel,
                                        const Audition* audition, double auditionLoopBeats);

// compileClips for a generator whose instrument prepares its notes (a
// singer: `singer` or `vocalModel`), bracketed by the singer's
// beginPreparing and endPreparing -- unless nothing the pass reads has
// changed since that singer's last one here (the generator's notes and
// settings but not its mixer, its placements, the tempo, the audition, the
// singer's own knobs and bank). Then it hands back what that pass made
// without asking the singer again: the same pass finds every note prepared
// and gives the same, but a Modelled Voice plans each note again on the
// way. So a song built again after a fader move re-plans nothing. Plain compileClips for the
// rest. `treeKey`, when given, stands for what the pass reads of the song and
// the generator (ClipCache::passKey): equal keys, nothing read changed. Without
// it that is written out as XML and compared, which costs more than a pass
// that finds every note prepared.
std::vector<CompiledClip> compileClipsPreparing (const model::Song&, const model::Generator&,
                                                 const TempoSequence& tempo,
                                                 plugins::UtauSinger* singer, plugins::VocalModelSinger* vocalModel,
                                                 const Audition* audition, double auditionLoopBeats,
                                                 const juce::String* treeKey = nullptr);

} // namespace carve::sync::detail

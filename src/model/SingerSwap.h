#pragma once

#include <optional>
#include <vector>

#include "Singing.h"
#include "SongModel.h"
#include "voice/LyricText.h"

// A sung part handed from one singer to another (Generator::replaceInstrument):
// the words written again where the new one reads them another way.
namespace carve::model::singing
{

// The modelled singer sings several moras inside one note (さん, かー, とう);
// a voicebank has a recording for one at a time and sings nothing for them.
// So, into a voicebank, such a note becomes one for each, in the equal shares
// it was sung in -- a ー only makes the one before it longer -- and a note
// that is a ー of its own sings the vowel it held. The other way, a connected
// recording's alias ("a か") is left as the kana it sings, which the modelled
// singer would read as two. English is written the same for both.
void refitLyrics (Pattern, voice::lyrics::Reading from, voice::lyrics::Reading to, juce::UndoManager*);

// A drawn pitch (Pattern::Controller::singPitch) is kept as how far it is from
// the line its singer sings by itself, and each singer has a line of its own.
// So a part handed to another keeps what was drawn -- the pitch it was drawn
// at, in the roll and in the ear -- by measuring it again: `before` is the old
// singer's line, taken before the notes are touched, and the new one's is
// `voice`'s. What was left at rest stays so, for the new singer to sing as it
// does; a chord's keeps its bend, there being no line there.
void refitDrawnPitch (Pattern, const std::vector<LineSegment>& before, const LineVoice& voice, double msPerBeat,
                      juce::UndoManager*);

// The first of `folders` that sings what was written for `from`: English
// needs an ARPAsing bank, kana one with a recording for each. Without `from`
// (what was there did not sing) any that loads. Reads the banks it looks at.
std::optional<juce::File> findVoicebankFor (const std::vector<juce::File>& folders,
                                            std::optional<voice::lyrics::Reading> from);

} // namespace carve::model::singing

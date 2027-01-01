#pragma once

#include <juce_core/juce_core.h>

#include "Voicebank.h"

// Korean for a UTAU singer with a CVVC voicebank: lyrics in Hangul, a
// syllable a note, sung from recordings named in romanised jamo, the
// syllables of a phrase changed by one another as they are said. The reading
// and the choice of recordings are carve-core's
// (carve-core/src/singing/korean.rs); utau::phonesFor gives a phrase's.
namespace carve::voice::korean
{

// The syllables a lyric spells, as precomposed Hangul a character each: from
// Hangul, whether precomposed or in the conjoining jamo macOS hands over, or
// from one syllable romanised as the banks name it ("gang"). Empty for
// anything else.
juce::String hangulOf (const juce::String& lyric);

// A note that holds the syllable before it on: "-", "+", "~" or a long mark.
bool isExtender (const juce::String& lyric);

// Whether the bank has something to sing for a lyric: Hangul it has the
// start of, an extender, or an alias as typed ("br", "a g").
bool sings (const Voicebank&, const juce::String& lyric, int midiNote, int colour = 0);

} // namespace carve::voice::korean

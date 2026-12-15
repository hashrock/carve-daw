#pragma once

#include "SignalPathChecks.h"

namespace carve::test
{

// Sings a line of English lyrics with the modelled English singer (Modelled
// Voice (EN)), for listening to and looking at: the lyrics are cut a syllable
// a note as the piano roll's Lyrics box cuts them, put on a simple tune, and
// rendered through the same path as an export. Writes `wav`, the song beside
// it as a .carve (open it to see the phoneme band), and prints each note's
// sounds as the singer places them (voice::vocal::describePart).
//
// Returns 1 if the render failed or came out silent, or a note reads as
// nothing; 0 otherwise. Run by carve-render --sing-english.
int runEnglishSinging (RenderSong render, const juce::File& wav, const juce::String& lyrics);

// The same with a UTAU voicebank of any language, its lyrics cut as the
// Lyrics box would for that bank, and the recordings each note is sung from
// (voice::utau::layoutNote) in place of the sounds. Run by carve-render
// --sing-utau.
int runUtauSinging (RenderSong render, const juce::File& voicebank, const juce::File& wav, const juce::String& lyrics);

}

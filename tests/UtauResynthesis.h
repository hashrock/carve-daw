#pragma once

#include <juce_core/juce_core.h>

namespace carve::test
{

// How much a UTAU singer re-synthesises for an edit: a two-phrase part is
// sung through the sync with a real voicebank, each kind of edit is made in
// turn, and the notes sent to the synthesis are counted against the notes
// the edit can have changed (a vibrato: that note; a preutterance: that note
// and the one before, whose sound ends under its head). A lane drag is then
// played out at pointer rate, to see how many of its in-between values are
// synthesised and how many are dropped unstarted, and what that costs.
// Prints a report; returns the number of counts that were not as expected.
// Run by carve-render --check-utau-resynthesis <voicebank folder>.
int runUtauResynthesisChecks (const juce::File& voicebankFolder);

}

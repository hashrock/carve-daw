#pragma once

#include "SignalPathChecks.h"

namespace carve::test
{

// Renders a Kick Designer loop and a sustained bass with a Ducker on it,
// through the real sync and engine, and measures the bass's level 10 ms at a
// time against an unducked render of the same bass: the dips have to land
// on the kick's notes, as deep and as long as the DSP says, and follow a
// tempo change. Writes the WAVs and the level series (levels.csv) into
// outputFolder; prints a table and returns the number of failed checks.
// Run by carve-render --check-ducker <folder>.
int runDuckerChecks (RenderSong render, const juce::File& outputFolder);

}

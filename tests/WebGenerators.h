#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace carve::test
{

// What the web playground (carve-core/web) needs to know about the
// generators carve-core plays, taken from the app so nothing is copied by
// hand: each type's automatable parameters (property, name, range, default),
// its plain choices with their option names, and its factory presets as the
// PLUGIN properties a .carvepreset holds. Written as JSON to `file`. Run by
// carve-render --dump-web-generators; scripts/web-playground.sh --refresh.
// Returns 0, or 1 when the file cannot be written.
int dumpWebGenerators (tracktion::Engine&, const juce::File& file);

}

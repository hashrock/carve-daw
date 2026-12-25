#pragma once

#include <juce_core/juce_core.h>

namespace carve::test
{

// What the web playground (carve-core/web) needs to know about the
// generators carve-core plays, taken from the app so nothing is copied by
// hand: each type's automatable parameters (property, name, range, default),
// its plain choices with their option names, and its factory presets as the
// PLUGIN properties a .carvepreset holds. Written as JSON to `file`. Run by
// carve-render --dump-web-generators; scripts/web-playground.sh --refresh.
// Returns 0, or 1 when the file cannot be written.
int dumpWebGenerators (const juce::File& file);

// The tables the web version of the app (web/) turns a .carve into
// carve-core's song by: which plugin plays each generator type and what its
// clips hold (sync/InstrumentTypes.h, model/GeneratorTypes), what each effect
// type is built as (plugins/EffectTypes), and every built-in plugin's
// parameters with their automation ids (plugins/CorePlugin). Apart from the
// playground's file, which is served to its page: this one is compiled into
// the web version. Run by carve-render --dump-web-tables;
// scripts/web-app.sh --refresh. Returns 0, or 1 when it cannot be written.
int dumpWebTables (const juce::File& file);

}

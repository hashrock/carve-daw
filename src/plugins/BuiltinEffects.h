#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include "PluginType.h"
#include "kernels/effects/Chorus.h"
#include "kernels/effects/Equaliser.h"
#include "kernels/effects/Filter.h"
#include "kernels/effects/Phaser.h"
#include "kernels/effects/Reverb.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// Our own in place of tracktion's built-in effects (M3, stage 2 item 9),
// each on Carve's plugin type. The model keeps tracktion's type names
// ("reverb", "4bandEq", ...), which every saved song says; EffectTypes builds
// these for them, as it builds MeteredCompressorPlugin for "compressor".
// They read the properties tracktion's stored, so a song keeps its settings;
// the sound is new.
using FilterKernel = kernels::Ported<kernels::effects::Filter>;
using FilterPlugin = PluginType<FilterKernel>;
using ChorusKernel = kernels::Ported<kernels::effects::Chorus>;
using ChorusPlugin = PluginType<ChorusKernel>;
using PhaserKernel = kernels::Ported<kernels::effects::Phaser>;
using PhaserPlugin = PluginType<PhaserKernel>;
using ReverbKernel = kernels::Ported<kernels::effects::Reverb>;
using ReverbPlugin = PluginType<ReverbKernel>;
using EqualiserKernel = kernels::Ported<kernels::effects::Equaliser>;
using EqualiserPlugin = PluginType<EqualiserKernel>;

// A "lowpass" state saved by tracktion's filter, whose mode was the text
// "lowpass" or "highpass", as FilterPlugin reads it (highPass, 0 or 1).
void migrateFilterState (juce::ValueTree& state);

} // namespace carve::plugins

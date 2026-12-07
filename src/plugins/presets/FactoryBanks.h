#pragma once

#include <vector>

#include "../FactoryPresets.h"

// The factory presets as data, one bank per instrument, each in its own file
// here so that tuning one instrument's sounds rebuilds one small file.
// FactoryPresets.cpp holds the mechanics that apply and recognise them.
namespace carve::plugins::presets::banks
{

// One knob, by the name of its property in the plugin's tree, at the
// value the tree holds (the parameter's own units, not 0..1).
struct Setting
{
    juce::Identifier id;
    double value;
};

struct Preset
{
    const char* name;
    std::vector<Setting> settings;
};

struct Bank
{
    const char* pluginType;
    std::vector<const char*> keep;   // see replaceSettings
    std::vector<Preset> presets;
};

Bank slate();
Bank drumSynth();
Bank piano();
Bank electricBass();
Bank bassModel();
Bank acousticDrums();
Bank drumModel();
Bank vocalModel();
Bank wavetable();
Bank ducker();

} // namespace carve::plugins::presets::banks

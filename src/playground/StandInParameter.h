#pragma once

#include <cmath>
#include <functional>
#include <optional>

#include "plugins/Parameter.h"

namespace carve::playground
{

// A plugin parameter with nothing behind it but a tree of its own: what a
// story hands to a knob, a slider row or a graph in place of a plugin's.
// Without `toText` the value reads as a number with the unit after it.
inline plugins::ParameterPtr standInParameter (const juce::String& id, juce::NormalisableRange<float> range,
                                               float value, std::optional<float> defaultValue = {},
                                               const juce::String& unit = {},
                                               std::function<juce::String (float)> toText = {})
{
    if (toText == nullptr)
        toText = [unit] (float v)
        {
            return juce::String (v, std::abs (v) < 10.0f ? 2 : 1) + (unit.isNotEmpty() ? " " + unit : juce::String());
        };

    juce::ValueTree state ("PLUGIN");
    state.setProperty (juce::Identifier (id), value, nullptr);
    return std::make_shared<plugins::Parameter> (id, id, range, defaultValue, std::move (toText), state);
}

} // namespace carve::playground

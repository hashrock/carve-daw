#pragma once

#include <functional>

#include <tracktion_engine/tracktion_engine.h>

#include "Knobs.h"
#include "LayoutPage.h"
#include "ParameterRows.h"

namespace te = tracktion;

namespace carve::app
{

// The knobs of Knobs.h, and the one of them that edits the engine: one
// te::AutomatableParameter as a knob. Normalised: the parameter owns the
// taper, and its own value string is what gets displayed anyway.
//
// The parameter is held by Ptr and guarded by an "is the plugin still there?"
// callback: EditSync can delete the plugin under an open editor window, and
// the window is only closed afterwards.
class EngineKnobParameter : public KnobParameter
{
public:
    EngineKnobParameter (te::AutomatableParameter& parameterToEdit, std::function<bool()> isAliveCheck)
        : parameter (&parameterToEdit), isAlive (std::move (isAliveCheck)) {}

    bool isAvailable() const override               { return isAlive == nullptr || isAlive(); }
    float getNormalisedValue() const override       { return parameter->getCurrentNormalisedValue(); }
    void setNormalisedValue (float v) override      { parameter->setNormalisedParameter (v, juce::sendNotification); }

    std::optional<float> getNormalisedDefault() const override
    {
        if (const auto defaultValue = parameter->getDefaultValue())
            return parameter->valueRange.convertTo0to1 (*defaultValue);

        return {};
    }

    bool isBipolar() const override
    {
        const auto range = parameter->getValueRange();
        return range.getStart() < 0.0f && range.getEnd() > 0.0f;
    }

    juce::String getValueText() const override      { return parameter->getCurrentValueAsStringWithLabel(); }
    void beginGesture() override                    { parameter->parameterChangeGestureBegin(); }
    void endGesture() override                      { parameter->parameterChangeGestureEnd(); }

private:
    te::AutomatableParameter::Ptr parameter;
    std::function<bool()> isAlive;
};

class ParameterKnob : public NormalisedKnob
{
public:
    ParameterKnob (te::AutomatableParameter& parameterToEdit, const juce::String& displayName,
                   KnobSize knobSize, std::function<bool()> isAliveCheck)
        : NormalisedKnob (std::make_shared<EngineKnobParameter> (parameterToEdit, std::move (isAliveCheck)),
                          displayName, knobSize)
    {
    }
};

// A plugin's parameters, by index, for a LayoutPage. `parameterAt` is asked
// only while `isAlive` says the plugin is still there.
class EngineLayoutParameters : public LayoutParameters
{
public:
    EngineLayoutParameters (std::function<te::AutomatableParameter& (int)> parameterAtIndex,
                            std::function<bool()> isAliveCheck)
        : parameterAt (std::move (parameterAtIndex)), isAlive (std::move (isAliveCheck)) {}

    bool isAvailable() const override  { return isAlive(); }

    std::shared_ptr<KnobParameter> getKnob (int index) override
    {
        return std::make_shared<EngineKnobParameter> (parameterAt (index), isAlive);
    }

    float getValue (int index) const override  { return parameterAt (index).getCurrentBaseValue(); }

    void setValue (int index, float value) override
    {
        parameterAt (index).setParameter (value, juce::sendNotification);
    }

private:
    std::function<te::AutomatableParameter& (int)> parameterAt;
    std::function<bool()> isAlive;
};

} // namespace carve::app

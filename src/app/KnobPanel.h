#pragma once

#include <functional>

#include <tracktion_engine/tracktion_engine.h>

#include "Knobs.h"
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
class ParameterKnob : public Knob
{
public:
    ParameterKnob (te::AutomatableParameter& parameterToEdit, const juce::String& displayName,
                   KnobSize knobSize, std::function<bool()> isAliveCheck)
        : Knob (displayName, knobSize),
          parameter (&parameterToEdit),
          isAlive (std::move (isAliveCheck))
    {
        dial.setRange (0.0, 1.0);

        const auto range = parameterToEdit.getValueRange();
        dial.setBipolar (range.getStart() < 0.0f && range.getEnd() > 0.0f);

        if (const auto defaultValue = parameterToEdit.getDefaultValue())
            dial.setDoubleClickReturnValue (true, parameterToEdit.valueRange.convertTo0to1 (*defaultValue));

        dial.onDragStart = [this]
        {
            if (isAlive())
                parameter->parameterChangeGestureBegin();
        };
        dial.onDragEnd = [this]
        {
            if (isAlive())
                parameter->parameterChangeGestureEnd();

            updateLabel();
        };
        dial.onValueChange = [this]
        {
            if (isRefreshing || ! isAlive())
                return;

            parameter->setNormalisedParameter ((float) dial.getValue(), juce::sendNotification);
            updateLabel();
        };

        refresh();
    }

    void refresh() override
    {
        if (! isAlive() || dial.isMouseButtonDown())
            return;

        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
        dial.setValue (parameter->getCurrentNormalisedValue(), juce::dontSendNotification);

        if (dial.isMouseOver())
            updateLabel();
    }

protected:
    juce::String getValueText() override
    {
        return isAlive() ? parameter->getCurrentValueAsStringWithLabel() : juce::String();
    }

private:
    te::AutomatableParameter::Ptr parameter;
    std::function<bool()> isAlive;
    bool isRefreshing = false;
};

} // namespace carve::app

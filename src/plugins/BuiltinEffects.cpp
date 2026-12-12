#include "BuiltinEffects.h"

namespace carve::plugins
{

void migrateFilterState (juce::ValueTree& state)
{
    static const juce::Identifier mode ("mode"), highPass ("highPass");

    if (const auto* text = state.getPropertyPointer (mode); text != nullptr && text->isString())
    {
        if (! state.hasProperty (highPass) && text->toString() == "highpass")
            state.setProperty (highPass, 1.0f, nullptr);

        state.removeProperty (mode, nullptr);
    }
}

} // namespace carve::plugins

// The effects' names, for the effect slots the track panel shows: the app's
// own table (plugins/EffectTypes.cpp) brings every effect's plugin with it.

#include "plugins/EffectTypes.h"

namespace carve::plugins
{

const std::vector<EffectDescriptor>& getEffectDescriptors()
{
    static const std::vector<EffectDescriptor> descriptors {
        { .type = "4bandEq", .menuName = "4-Band EQ", .shortName = "EQ" },
        { .type = "compressor", .menuName = "Compressor", .shortName = "Comp" },
        { .type = "reverb", .menuName = "Reverb", .shortName = "Reverb" },
    };
    return descriptors;
}

const EffectDescriptor* findEffectDescriptor (const juce::String& type)
{
    for (const auto& descriptor : getEffectDescriptors())
        if (type == descriptor.type)
            return &descriptor;

    return nullptr;
}

} // namespace carve::plugins

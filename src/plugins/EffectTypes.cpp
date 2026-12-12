#include "EffectTypes.h"

#include "BitcrusherPlugin.h"
#include "BuiltinEffects.h"
#include "BusCompressorPlugin.h"
#include "DelayPlugin.h"
#include "DistortionPlugin.h"
#include "DuckerPlugin.h"
#include "LimiterPlugin.h"
#include "MeteredCompressorPlugin.h"
#include "OvertopPlugin.h"
#include "PitchShifterPlugin.h"
#include "SaturationPlugin.h"
#include "StereoImagerPlugin.h"

namespace carve::plugins
{

namespace
{
    template <typename PluginType>
    void registerBuiltIn (te::PluginManager& manager)
    {
        manager.createBuiltInType<PluginType>();
    }

    // Through setParameter, which moves the parameter and its tree together:
    // a bare property write moves only the tree (see applyNewSynthDefaults).
    template <typename PluginType>
    void startAtInsertedOutput (te::Plugin& plugin)
    {
        if (auto* typed = dynamic_cast<PluginType*> (&plugin))
            typed->outputDb->setParameter (PluginType::insertedOutputDb, juce::sendNotificationSync);
    }

    std::vector<EffectDescriptor> makeDescriptors()
    {
        using S = EffectSidechain;

        // Our own are named through the class rather than spelled out: the
        // distortion went missing from the menu for a while because nothing
        // tied the two spellings together.
        return {
            { "compressor", "Compressor", "Comp", MeteredCompressorPlugin::xmlTypeName, nullptr,
              S::audio, &registerBuiltIn<MeteredCompressorPlugin> },
            { BusCompressorPlugin::xmlTypeName, "Bus Compressor (parallel)", "BusComp", nullptr, nullptr,
              S::none, &registerBuiltIn<BusCompressorPlugin> },
            { LimiterPlugin::xmlTypeName, "Limiter", "Limit", nullptr, nullptr,
              S::none, &registerBuiltIn<LimiterPlugin> },
            { OvertopPlugin::xmlTypeName, "Overtop (multiband)", "Overtop", nullptr, nullptr,
              S::none, &registerBuiltIn<OvertopPlugin> },
            { "4bandEq", "4-Band EQ", "EQ", EqualiserPlugin::xmlTypeName, nullptr,
              S::none, &registerBuiltIn<EqualiserPlugin> },
            { StereoImagerPlugin::xmlTypeName, "Stereo Imager", "Imager", nullptr, nullptr,
              S::none, &registerBuiltIn<StereoImagerPlugin> },
            { "lowpass", "Low / High Pass", "Filter", FilterPlugin::xmlTypeName, nullptr,
              S::none, &registerBuiltIn<FilterPlugin>, nullptr, &migrateFilterState },
            { DistortionPlugin::xmlTypeName, "Distortion", "Dist", nullptr, nullptr,
              S::none, &registerBuiltIn<DistortionPlugin>, &startAtInsertedOutput<DistortionPlugin> },
            { SaturationPlugin::xmlTypeName, "Saturation", "Sat", nullptr, nullptr,
              S::none, &registerBuiltIn<SaturationPlugin>, &startAtInsertedOutput<SaturationPlugin> },
            { BitcrusherPlugin::xmlTypeName, "Bitcrusher", "Crush", nullptr, nullptr,
              S::none, &registerBuiltIn<BitcrusherPlugin> },
            { DuckerPlugin::xmlTypeName, "Ducker (Kick Designer)", "Duck", nullptr, nullptr,
              S::kickTrigger, &registerBuiltIn<DuckerPlugin> },
            { "reverb", "Reverb", "Reverb", ReverbPlugin::xmlTypeName, nullptr,
              S::none, &registerBuiltIn<ReverbPlugin> },
            { DelayPlugin::xmlTypeName, "Delay", "Delay", nullptr, nullptr,
              S::none, &registerBuiltIn<DelayPlugin> },
            { "chorus", "Chorus", "Chorus", ChorusPlugin::xmlTypeName, nullptr,
              S::none, &registerBuiltIn<ChorusPlugin> },
            { "phaser", "Phaser", "Phaser", PhaserPlugin::xmlTypeName, nullptr,
              S::none, &registerBuiltIn<PhaserPlugin> },
            { PitchShifterPlugin::xmlTypeName, "Pitch Shifter", "Pitch", nullptr, PitchShifterPlugin::legacyXmlTypeName,
              S::none, &registerBuiltIn<PitchShifterPlugin> },
        };
    }
} // namespace

// Built on first use, after the plugins' xmlTypeNames (defined in their own
// .cpp files) are certainly initialised.
const std::vector<EffectDescriptor>& getEffectDescriptors()
{
    static const auto descriptors = makeDescriptors();
    return descriptors;
}

const EffectDescriptor* findEffectDescriptor (const juce::String& type)
{
    for (const auto& descriptor : getEffectDescriptors())
        if (type == descriptor.type || (descriptor.legacyType != nullptr && type == descriptor.legacyType))
            return &descriptor;

    return nullptr;
}

const EffectDescriptor* findEffectDescriptor (te::Plugin& plugin)
{
    const auto built = plugin.getPluginType();

    for (const auto& descriptor : getEffectDescriptors())
        if (built == (descriptor.engineType != nullptr ? descriptor.engineType : descriptor.type))
            return &descriptor;

    return nullptr;
}

juce::String getEngineEffectType (const juce::String& type)
{
    if (const auto* descriptor = findEffectDescriptor (type))
        return descriptor->engineType != nullptr ? descriptor->engineType : descriptor->type;

    return type;
}

void registerEffectTypes (te::PluginManager& manager)
{
    for (const auto& descriptor : getEffectDescriptors())
        if (descriptor.registerType != nullptr)
            descriptor.registerType (manager);
}

void applyInsertedEffectDefaults (const juce::String& type, te::Plugin& plugin)
{
    if (const auto* descriptor = findEffectDescriptor (type);
        descriptor != nullptr && descriptor->applyInsertDefaults != nullptr)
        descriptor->applyInsertDefaults (plugin);
}

void migrateEffectState (const juce::String& type, juce::ValueTree& state)
{
    if (const auto* descriptor = findEffectDescriptor (type);
        descriptor != nullptr && descriptor->migrateState != nullptr)
        descriptor->migrateState (state);
}

} // namespace carve::plugins

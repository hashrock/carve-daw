#include "EffectTypes.h"

#include "LiveShared.h"
#include "PluginIds.h"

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
    // The output knob, turned down to where a new insert comes in about at
    // unity.
    template <typename Type, typename Kernel>
    void startAtInsertedOutput (juce::ValueTree& state)
    {
        state.setProperty (Kernel::parameters[Kernel::outputDb].property, Type::insertedOutputDb, nullptr);
    }

    // A meter's reading, from the Shared kept for the effect's model id.
    template <kernels::PluginKernel K, auto member>
    std::function<float()> reductionOf (const juce::String& key)
    {
        return [shared = LiveShared::obtain<K> (key)] { return (shared.get()->*member).load (std::memory_order_relaxed); };
    }

    template <kernels::PluginKernel K, auto reduction = nullptr>
    std::unique_ptr<EffectPreviewer> previewerOf()
    {
        return std::make_unique<KernelPreviewer<K, reduction>>();
    }

    std::vector<EffectDescriptor> makeDescriptors()
    {
        using S = EffectSidechain;

        // Our own are named through the class rather than spelled out: the
        // distortion went missing from the menu for a while because nothing
        // tied the two spellings together.
        return {
            { "compressor", "Compressor", "Comp", MeteredCompressorPlugin::xmlTypeName, nullptr,
              S::audio, nullptr, nullptr,
              &reductionOf<CompressorKernel, &kernels::SharedType<CompressorKernel>::reductionDb>,
              EffectPreviewKind::dynamics,
              &previewerOf<CompressorKernel, &kernels::SharedType<CompressorKernel>::reductionDb>,
              { kernels::compressor::Compressor::threshold, true, kernels::compressor::Compressor::attack,
                kernels::compressor::Compressor::release, kernels::compressor::Compressor::detectorGain } },
            { BusCompressorPlugin::xmlTypeName, "Bus Compressor (parallel)", "BusComp", nullptr, nullptr,
              S::none, nullptr, nullptr,
              &reductionOf<BusCompressorKernel, &kernels::SharedType<BusCompressorKernel>::reductionDb>,
              EffectPreviewKind::dynamics,
              &previewerOf<BusCompressorKernel, &kernels::SharedType<BusCompressorKernel>::reductionDb>,
              { kernels::buscompressor::BusCompressor::threshold, false, kernels::buscompressor::BusCompressor::attack,
                kernels::buscompressor::BusCompressor::release } },
            { LimiterPlugin::xmlTypeName, "Limiter", "Limit", nullptr, nullptr,
              S::none, nullptr, nullptr,
              &reductionOf<LimiterKernel, &kernels::SharedType<LimiterKernel>::gainReductionDb>,
              EffectPreviewKind::dynamics,
              &previewerOf<LimiterKernel, &kernels::SharedType<LimiterKernel>::gainReductionDb> },
            { OvertopPlugin::xmlTypeName, "Overtop (multiband)", "Overtop", nullptr, nullptr,
              S::none },
            { "4bandEq", "4-Band EQ", "EQ", EqualiserPlugin::xmlTypeName, nullptr,
              S::none, nullptr, nullptr, nullptr,
              EffectPreviewKind::spectrum, &previewerOf<EqualiserKernel> },
            { StereoImagerPlugin::xmlTypeName, "Stereo Imager", "Imager", nullptr, nullptr,
              S::none },
            { "lowpass", "Low / High Pass", "Filter", FilterPlugin::xmlTypeName, nullptr,
              S::none, nullptr, &migrateFilterState },
            { DistortionPlugin::xmlTypeName, "Distortion", "Dist", nullptr, nullptr,
              S::none, &startAtInsertedOutput<DistortionPlugin, kernels::distortion::Distortion> },
            { SaturationPlugin::xmlTypeName, "Saturation", "Sat", nullptr, nullptr,
              S::none, &startAtInsertedOutput<SaturationPlugin, kernels::saturation::Saturation> },
            { BitcrusherPlugin::xmlTypeName, "Bitcrusher", "Crush", nullptr, nullptr,
              S::none },
            { DuckerPlugin::xmlTypeName, "Ducker (Kick Designer)", "Duck", nullptr, nullptr,
              S::kickTrigger },
            { "reverb", "Reverb", "Reverb", ReverbPlugin::xmlTypeName, nullptr,
              S::none },
            { DelayPlugin::xmlTypeName, "Delay", "Delay", nullptr, nullptr,
              S::none },
            { "chorus", "Chorus", "Chorus", ChorusPlugin::xmlTypeName, nullptr,
              S::none },
            { "phaser", "Phaser", "Phaser", PhaserPlugin::xmlTypeName, nullptr,
              S::none },
            { PitchShifterPlugin::xmlTypeName, "Pitch Shifter", "Pitch", nullptr, PitchShifterPlugin::legacyXmlTypeName,
              S::none },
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

const EffectDescriptor* findBuiltEffectDescriptor (const juce::String& built)
{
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

juce::ValueTree newEffectState (const juce::String& type)
{
    juce::ValueTree state (plugins::ids::PLUGIN);
    state.setProperty (plugins::ids::type, getEngineEffectType (type), nullptr);
    if (const auto* descriptor = findEffectDescriptor (type);
        descriptor != nullptr && descriptor->writeInsertDefaults != nullptr)
        descriptor->writeInsertDefaults (state);
    return state;
}

void migrateEffectState (const juce::String& type, juce::ValueTree& state)
{
    if (const auto* descriptor = findEffectDescriptor (type);
        descriptor != nullptr && descriptor->migrateState != nullptr)
        descriptor->migrateState (state);
}

} // namespace carve::plugins

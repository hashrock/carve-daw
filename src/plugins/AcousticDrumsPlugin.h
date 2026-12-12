#pragma once

#include "AcousticDrumsKernel.h"
#include "GainReduction.h"
#include "KernelPlugin.h"

namespace carve::plugins
{

// A recorded acoustic kit, as an internal instrument -- without the samples.
// The sound is AcousticDrumsKernel's; this keeps the drums' knobs in the
// plugin's tree as plain properties and hands them to the kernel, names the
// compressor's parameters for the editor, and reads back what it shows.
class AcousticDrumsPlugin final : public KernelPlugin<AcousticDrumsKernel>,
                                  public GainReductionSource
{
public:
    using K = AcousticDrumsKernel;
    using Group = K::Group;
    using Pad = K::Pad;
    using Param = K::Param;
    using ParamSpec = K::ParamSpec;
    static constexpr int numPads = K::numPads;
    static constexpr int numParams = K::numParams;

    explicit AcousticDrumsPlugin (te::PluginCreationInfo);
    ~AcousticDrumsPlugin() override;

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    static const std::array<Pad, numPads>& getPads()            { return K::getPads(); }
    static const char* getGroupName (Group group)               { return K::getGroupName (group); }
    static int getPadForNote (int note)                         { return K::getPadForNote (note); }
    static const ParamSpec& getParamSpec (Param p)              { return K::getParamSpec (p); }
    static juce::String formatValue (Param p, float value)      { return K::formatValue (p, value); }
    static const ctd::Kit* getKit()                             { return K::getKit(); }

    float getValue (int pad, Param p) const  { return getShared().values[(size_t) pad][(size_t) p].load (std::memory_order_relaxed); }
    // An edit of the song: a run of them with no pause, or a drag between
    // beginSettingGesture and endSettingGesture, is one undo step.
    void setValue (int pad, Param, float value);
    void resetPad (int pad);

    // For the editor's drawings: the kit's instrument for a pad (null if the
    // kit failed to load), and what the decoder would be handed for it.
    static const ctd::Instrument* getInstrument (int pad);

    // The property a pad's setting is stored as.
    static juce::Identifier getPropertyId (int pad, Param);
    ctd::RenderOptions getRenderOptions (int pad) const;

    // The same, for the pad's settings as `tree` stores them.
    static ctd::RenderOptions getRenderOptions (int pad, const juce::ValueTree& tree);

    std::uint32_t getHitCount (int pad) const  { return getShared().hitCounts[(size_t) pad].load (std::memory_order_relaxed); }

    const ParameterPtr compThreshold = getParameterPtr (K::compThreshold),
        compRatio = getParameterPtr (K::compRatio), compAttack = getParameterPtr (K::compAttack),
        compRelease = getParameterPtr (K::compRelease), compMakeup = getParameterPtr (K::compMakeup),
        compMix = getParameterPtr (K::compMix);

    bool isCompressorOn() const        { return getShared().compressorOn.load (std::memory_order_relaxed); }
    void setCompressorOn (bool on)     { writeSetting ("compOn", on, "Compressor"); }
    fx::BusCompressor::Settings getCompressorSettings() const;

    float getGainReductionDb() const noexcept override
    {
        return isCompressorOn() ? getShared().reductionDb.load (std::memory_order_relaxed) : 0.0f;
    }

    const fx::LevelHistory& getCompressorHistory() const  { return getShared().compressorHistory; }

    // The pads' knobs and the compressor switch as `tree` (a PLUGIN tree of
    // this type) has them, into a kernel's Shared: this plugin's own, or
    // carve-core's (CorePlugin).
    static void readValues (const juce::ValueTree& tree, K::Shared&);

private:
    struct ParamWatcher : juce::ValueTree::Listener
    {
        explicit ParamWatcher (AcousticDrumsPlugin& p) : owner (p) {}
        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { owner.readValuesFromState(); }
        AcousticDrumsPlugin& owner;
    };

    void readValuesFromState();

    juce::CachedValue<bool> compOnValue;
    ParamWatcher watcher { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AcousticDrumsPlugin)
};

} // namespace carve::plugins

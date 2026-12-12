#include "AcousticDrumsPlugin.h"

// The decoder is kept as the prototype wrote it (see the note at its top),
// warnings and all.
#if defined (__clang__)
 #pragma clang diagnostic push
 #pragma clang diagnostic ignored "-Weverything"
#elif defined (__GNUC__)
 #pragma GCC diagnostic push
 #pragma GCC diagnostic ignored "-Wconversion"
 #pragma GCC diagnostic ignored "-Wsign-conversion"
 #pragma GCC diagnostic ignored "-Wshadow"
#elif defined(_MSC_VER)
 #pragma warning(push)
 #pragma warning(disable : 4458)   // a local named like a member, which carve_strict_warnings makes an error
#endif
#include "CtdDecoder.h"
#if defined (__clang__)
 #pragma clang diagnostic pop
#elif defined (__GNUC__)
 #pragma GCC diagnostic pop
#elif defined(_MSC_VER)
 #pragma warning(pop)
#endif

namespace carve::plugins
{

AcousticDrumsPlugin::AcousticDrumsPlugin (te::PluginCreationInfo info) : KernelPlugin (info)
{
    compOnValue.referTo (state, "compOn", getUndoManager(), false);
    readValuesFromState();
    state.addListener (&watcher);
}

AcousticDrumsPlugin::~AcousticDrumsPlugin()
{
    // Before the members go, as KernelPlugin's own call would be too late
    // for a listener that looks at this class.
    notifyListenersOfDeletion();
    state.removeListener (&watcher);
}

juce::Identifier AcousticDrumsPlugin::getPropertyId (int pad, Param p)
{
    // Built once: Identifiers are pooled strings, and the audio thread never
    // asks for one anyway.
    static const auto ids = []
    {
        std::vector<juce::Identifier> v;

        for (const auto& info : K::getPads())
            for (int i = 0; i < numParams; ++i)
                v.emplace_back (juce::String (info.id) + "_" + K::getParamSpec ((Param) i).key);

        return v;
    }();

    return ids[(size_t) (pad * numParams + (int) p)];
}

fx::BusCompressor::Settings AcousticDrumsPlugin::getCompressorSettings() const
{
    return K::makeCompressorSettings (currentValues());
}

void AcousticDrumsPlugin::readValuesFromState()
{
    readValues (state, getShared());
}

void AcousticDrumsPlugin::readValues (const juce::ValueTree& tree, K::Shared& shared)
{
    for (int pad = 0; pad < numPads; ++pad)
        for (int p = 0; p < numParams; ++p)
        {
            const auto& spec = K::getParamSpec ((Param) p);
            const auto v = (float) tree.getProperty (getPropertyId (pad, (Param) p), spec.defaultValue);
            shared.values[(size_t) pad][(size_t) p].store (juce::jlimit (spec.minimum, spec.maximum, v), std::memory_order_relaxed);
        }

    shared.compressorOn.store ((bool) tree.getProperty ("compOn", false), std::memory_order_relaxed);
}

void AcousticDrumsPlugin::setValue (int pad, Param p, float value)
{
    const auto& spec = K::getParamSpec (p);
    value = juce::jlimit (spec.minimum, spec.maximum, value);
    const auto id = getPropertyId (pad, p);

    // An edit of the kit's tree in the song, which this plugin follows. A
    // knob at its default is no property at all, so a kit nobody touched
    // stores nothing.
    auto target = getEditState();
    const bool atDefault = std::abs (value - spec.defaultValue) < 1.0e-6f;
    if (atDefault ? ! target.hasProperty (id) : target[id] == juce::var (value))
        return;

    beginSettingStep ("Acoustic Drums");
    if (atDefault)
        target.removeProperty (id, getEditUndoManager());
    else
        target.setProperty (id, value, getEditUndoManager());
}

void AcousticDrumsPlugin::resetPad (int pad)
{
    auto target = getEditState();
    if (auto* um = getEditUndoManager())
        um->beginNewTransaction ("Acoustic Drums");
    for (int p = 0; p < numParams; ++p)
        target.removeProperty (getPropertyId (pad, (Param) p), getEditUndoManager());
}

void AcousticDrumsPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    for (int pad = 0; pad < numPads; ++pad)
        for (int p = 0; p < numParams; ++p)
        {
            const auto id = getPropertyId (pad, (Param) p);

            if (v.hasProperty (id))
                state.setProperty (id, v[id], nullptr);
            else
                state.removeProperty (id, nullptr);
        }

    te::copyPropertiesToCachedValues (v, compOnValue);
    KernelPlugin::restorePluginStateFromValueTree (v);
    readValuesFromState();
}

const ctd::Instrument* AcousticDrumsPlugin::getInstrument (int pad)
{
    auto* kit = K::getKit();
    if (kit == nullptr)
        return nullptr;

    const char* id = K::getPads()[(size_t) pad].id;
    for (const auto& alias : kit->aliases)
        if (alias.id == id)
            return kit->find (alias.of);

    return kit->find (id);
}

ctd::RenderOptions AcousticDrumsPlugin::getRenderOptions (int pad) const
{
    return K::makeRenderOptions (pad, getShared().values);
}

ctd::RenderOptions AcousticDrumsPlugin::getRenderOptions (int pad, const juce::ValueTree& tree)
{
    // The kernel reads them from the atomics a Shared holds.
    auto values = std::make_unique<K::PadValues>();

    for (int i = 0; i < numPads; ++i)
        for (int p = 0; p < numParams; ++p)
        {
            const auto& spec = K::getParamSpec ((Param) p);
            const auto v = (float) tree.getProperty (getPropertyId (i, (Param) p), spec.defaultValue);
            (*values)[(size_t) i][(size_t) p].store (juce::jlimit (spec.minimum, spec.maximum, v), std::memory_order_relaxed);
        }

    return K::makeRenderOptions (pad, *values);
}

} // namespace carve::plugins

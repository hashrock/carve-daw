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

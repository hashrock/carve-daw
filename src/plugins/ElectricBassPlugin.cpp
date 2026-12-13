#include "ElectricBassPlugin.h"

namespace carve::plugins
{

void ElectricBassPlugin::readSwitches (const juce::ValueTree& v, K::Shared& shared)
{
    const auto name = v.getProperty ("technique", "hammer").toString();
    shared.technique.store (name == "pluck" ? 0 : name == "slide" ? 2 : 1, std::memory_order_relaxed);
    shared.mono.store ((bool) v.getProperty ("mono", true), std::memory_order_relaxed);
    shared.fretless.store ((bool) v.getProperty ("fretless", false), std::memory_order_relaxed);
    shared.ampOn.store ((bool) v.getProperty ("ampOn", false), std::memory_order_relaxed);
}

} // namespace carve::plugins

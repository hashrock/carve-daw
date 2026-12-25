#pragma once

#include "app/Portraits.h"

namespace carve::playground
{

// One of the fuzz test's seeds as a character: small squares, but every kind
// there is. CARVE_PORTRAIT_FILE is a real one to look at instead, which cannot
// be in the repository.
inline void addPortraitSeed (app::Portraits& portraits, const juce::String& seed, std::function<void (const juce::String& id)> done)
{
    const auto given = juce::SystemStats::getEnvironmentVariable ("CARVE_PORTRAIT_FILE", {});
    const auto file = given.isNotEmpty() ? juce::File (given) : juce::File (CARVE_SOURCE_ROOT).getChildFile ("fuzz/corpus/portrait/" + seed);

    portraits.look (file, [&portraits, file, done] (const std::vector<visual::PortraitSource>& sources)
    {
        portraits.add (file, sources.back(), done, {});
    }, {});
}

} // namespace carve::playground

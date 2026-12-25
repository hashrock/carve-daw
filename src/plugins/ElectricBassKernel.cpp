#include "ElectricBassKernel.h"

#include <algorithm>
#include <mutex>

#include "InstrumentData.h"

namespace carve::plugins
{

namespace
{
    const bass::Kit* loadKit()
    {
        static std::once_flag once;
        static std::unique_ptr<bass::Kit> kit;

        std::call_once (once, []
        {
            const auto blob = findInstrumentData ("electric-bass.bas");

            if (blob.data != nullptr)
                kit = bass::Kit::parse (blob.data, blob.size);

            if (kit == nullptr)
                juce::Logger::writeToLog ("Electric Bass: the kit did not load");
        });

        return kit.get();
    }
} // namespace

//==============================================================================
const char* ElectricBassKernel::getTechniqueName (Technique t)
{
    switch (t)
    {
        case Technique::pluck:  return "Pluck";
        case Technique::hammer: return "Hammer";
        case Technique::slide:  return "Slide";
    }

    return "";
}

const bass::Kit* ElectricBassKernel::getKit()
{
    return loadKit();
}

fx::BassAmp::Settings ElectricBassKernel::makeAmpSettings (std::span<const float> p)
{
    fx::BassAmp::Settings s;
    s.drive = p[ampDrive];
    s.blend = p[ampBlend];
    s.bassDb = p[ampBass];
    s.midDb = p[ampMid];
    s.midHz = p[ampMidFreq];
    s.trebleDb = p[ampTreble];
    s.levelDb = p[ampLevel];
    return s;
}

bass::Options ElectricBassKernel::makeOptions (std::span<const float> p)
{
    bass::Options o;
    const auto pk = p[pick];
    o.pick = pk < 0.03f ? 0.0 : pk;
    o.mute = p[mute];
    o.attack = p[attack];
    o.attackEq = p[attackEq];
    o.bright = p[tone];
    o.body = p[body];
    o.buzz = p[buzz];
    o.decay = p[sustain];
    o.gain = p[level];
    return o;
}

} // namespace carve::plugins

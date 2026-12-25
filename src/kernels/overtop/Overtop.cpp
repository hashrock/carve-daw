#include "Overtop.h"

#include <algorithm>

namespace carve::kernels::overtop
{

namespace
{
    juce::String percentText (float v)          { return juce::String (juce::roundToInt (v)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue(); }

    juce::String dbText (float v)               { return juce::String (v, 1) + " dB"; }
    float plainValue (const juce::String& s)    { return s.getFloatValue(); }

    juce::String ratioText (float v)            { return juce::String (v, 1) + " : 1"; }

    juce::String msText (float v)               { return juce::String (juce::roundToInt (v)) + " ms"; }
    float msValue (const juce::String& s)       { return s.getFloatValue(); }

    juce::String hzText (float v)
    {
        return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " Hz"
                           : juce::String (v * 0.001f, 2) + " kHz";
    }

    float hzValue (const juce::String& s)
    {
        const auto v = s.getFloatValue();
        return s.containsIgnoreCase ("k") ? v * 1000.0f : v;
    }
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold:
// a quarter wet, which thickens without announcing itself, over settings
// aggressive enough that turning Depth up gets you the whole effect.
const std::array<ParameterInfo, 13> Overtop::parameters {{
    { "depth", "depth", NEEDS_TRANS ("Depth"), 0.0f, 100.0f, 0.0f, 1.0f, 25.0f, percentText, percentValue },
    { "lowMid", "lowMidHz", NEEDS_TRANS ("Low/Mid"), 30.0f, 500.0f, 0.0f, 0.4f, 90.0f, hzText, hzValue },
    { "midHigh", "midHighHz", NEEDS_TRANS ("Mid/High"), 500.0f, 12000.0f, 0.0f, 0.35f, 2500.0f, hzText, hzValue },
    { "threshold", "thresholdDb", NEEDS_TRANS ("Threshold"), -60.0f, 0.0f, 0.0f, 1.0f, -30.0f, dbText, plainValue },
    { "downRatio", "downwardRatio", NEEDS_TRANS ("Down Ratio"), 1.0f, 40.0f, 0.0f, 0.5f, 20.0f, ratioText, plainValue },
    { "upRatio", "upwardRatio", NEEDS_TRANS ("Up Ratio"), 1.0f, 20.0f, 0.0f, 0.5f, 4.0f, ratioText, plainValue },
    { "attack", "attackMs", NEEDS_TRANS ("Attack"), 1.0f, 100.0f, 0.0f, 0.5f, 10.0f, msText, msValue },
    { "release", "releaseMs", NEEDS_TRANS ("Release"), 10.0f, 500.0f, 0.0f, 0.5f, 100.0f, msText, msValue },
    { "lowGain", "lowGainDb", NEEDS_TRANS ("Low Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "midGain", "midGainDb", NEEDS_TRANS ("Mid Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "highGain", "highGainDb", NEEDS_TRANS ("High Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "maxUpward", "maxUpwardDb", NEEDS_TRANS ("Max Boost"), 6.0f, 48.0f, 0.0f, 1.0f, 30.0f, dbText, plainValue },
    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
}};

namespace
{
    using namespace layout;

    // How much, and the curve each band follows; then where the bands are
    // and what each is trimmed by after.
    constexpr Item overtopItems[] {
        section ("Amount", 0, true),
            knob (Overtop::depth, "Depth", Size::large), knob (Overtop::outputDb, "Output", Size::medium),
        section ("Curve"),
            knob (Overtop::thresholdDb, "Threshold", Size::large), knob (Overtop::downwardRatio, "Down Ratio", Size::medium),
            knob (Overtop::upwardRatio, "Up Ratio", Size::medium), knob (Overtop::maxUpwardDb, "Max Boost", Size::medium),
        section ("Timing", 0, true),
            knob (Overtop::attackMs, "Attack", Size::medium), knob (Overtop::releaseMs, "Release", Size::medium),
        pageRow(),
        section ("Crossover", 0, true),
            knob (Overtop::lowMidHz, "Low/Mid", Size::medium), knob (Overtop::midHighHz, "Mid/High", Size::medium),
        section ("Band Gain", 0, true),
            knob (Overtop::lowGainDb, "Low", Size::medium), knob (Overtop::midGainDb, "Mid", Size::medium),
            knob (Overtop::highGainDb, "High", Size::medium),
    };
} // namespace

const layout::EditorLayout Overtop::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "overtop", .parameters = parameters, .items = overtopItems
};

} // namespace carve::kernels::overtop

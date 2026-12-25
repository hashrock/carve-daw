#include "MultibandLimiter.h"

#include "BandText.h"

namespace carve::kernels::multiband
{

namespace
{
    juce::String msText (float v)
    {
        return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " ms"
                           : juce::String (v * 0.001f, 2) + " s";
    }

    float msValue (const juce::String& s)
    {
        const auto v = s.getFloatValue();
        return s.containsIgnoreCase ("ms") ? v : v * 1000.0f;
    }
} // namespace

const std::array<ParameterInfo, MultibandLimiter::numParameters> MultibandLimiter::parameters {{
    { "input", "inputDb", NEEDS_TRANS ("Input"), -12.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "ceiling", "ceilingDb", NEEDS_TRANS ("Ceiling"), -12.0f, 0.0f, 0.0f, 1.0f, -0.3f, dbText, plainValue },
    { "release", "releaseMs", NEEDS_TRANS ("Release"), 10.0f, 1000.0f, 0.0f, 0.4f, 100.0f, msText, msValue },
    { "lowMid", "lowMidHz", NEEDS_TRANS ("Low/Mid"), 30.0f, 500.0f, 0.0f, 0.4f, 120.0f, hzText, hzValue },
    { "midHigh", "midHighHz", NEEDS_TRANS ("Mid/High"), 500.0f, 12000.0f, 0.0f, 0.35f, 2500.0f, hzText, hzValue },
    { "lowThreshold", "lowThresholdDb", NEEDS_TRANS ("Low Threshold"), -24.0f, 0.0f, 0.0f, 1.0f, -6.0f, dbText, plainValue },
    { "midThreshold", "midThresholdDb", NEEDS_TRANS ("Mid Threshold"), -24.0f, 0.0f, 0.0f, 1.0f, -6.0f, dbText, plainValue },
    { "highThreshold", "highThresholdDb", NEEDS_TRANS ("High Threshold"), -24.0f, 0.0f, 0.0f, 1.0f, -6.0f, dbText, plainValue },
    { "lowGain", "lowGainDb", NEEDS_TRANS ("Low Gain"), -12.0f, 12.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "midGain", "midGainDb", NEEDS_TRANS ("Mid Gain"), -12.0f, 12.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "highGain", "highGainDb", NEEDS_TRANS ("High Gain"), -12.0f, 12.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
}};

namespace
{
    using namespace layout;
    using ML = MultibandLimiter;

    constexpr Item multibandLimiterItems[] {
        section ("Low", 0, true),
            knob (ML::lowThresholdDb, "Threshold", Size::large), knob (ML::lowGainDb, "Gain", Size::medium),
        section ("Mid", 0, true),
            knob (ML::midThresholdDb, "Threshold", Size::large), knob (ML::midGainDb, "Gain", Size::medium),
        section ("High", 0, true),
            knob (ML::highThresholdDb, "Threshold", Size::large), knob (ML::highGainDb, "Gain", Size::medium),
        pageRow(),
        section ("Crossover", 0, true),
            knob (ML::lowMidHz, "Low/Mid", Size::medium), knob (ML::midHighHz, "Mid/High", Size::medium),
        section ("Levels", 0, true),
            knob (ML::inputDb, "Input", Size::medium), knob (ML::ceilingDb, "Ceiling", Size::medium),
            knob (ML::releaseMs, "Release", Size::medium),
    };
} // namespace

const layout::EditorLayout MultibandLimiter::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "multiband-limiter", .parameters = parameters, .items = multibandLimiterItems
};

} // namespace carve::kernels::multiband

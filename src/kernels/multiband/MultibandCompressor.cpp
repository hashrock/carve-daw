#include "MultibandCompressor.h"

#include "BandText.h"

namespace carve::kernels::multiband
{

namespace
{
    juce::String ratioText (float v)  { return juce::String (v, v < 10.0f ? 2 : 1) + " : 1"; }

    juce::String msText (float v)  { return juce::String (v, 1) + " ms"; }

    juce::String onText (float v)          { return v >= 0.5f ? juce::String (TRANS ("On")) : juce::String (TRANS ("Off")); }
    float onValue (const juce::String& s)  { return s.containsIgnoreCase ("on") ? 1.0f : s.getFloatValue(); }
} // namespace

// Gentle, with the bottom slower than the top, whose waves are shorter. Only
// the Low band listens to the sidechain at first: choosing a kick there is
// all it takes to duck a bass's bottom.
const std::array<ParameterInfo, MultibandCompressor::numParameters> MultibandCompressor::parameters {{
    { "lowMid", "lowMidHz", NEEDS_TRANS ("Low/Mid"), 30.0f, 500.0f, 0.0f, 0.4f, 120.0f, hzText, hzValue },
    { "midHigh", "midHighHz", NEEDS_TRANS ("Mid/High"), 500.0f, 12000.0f, 0.0f, 0.35f, 2500.0f, hzText, hzValue },

    { "lowThreshold", "lowThresholdDb", NEEDS_TRANS ("Low Threshold"), -60.0f, 0.0f, 0.0f, 1.0f, -20.0f, dbText, plainValue },
    { "lowRatio", "lowRatio", NEEDS_TRANS ("Low Ratio"), 1.0f, 20.0f, 0.0f, 0.4f, 2.0f, ratioText, plainValue },
    { "lowAttack", "lowAttackMs", NEEDS_TRANS ("Low Attack"), 0.3f, 200.0f, 0.0f, 0.4f, 10.0f, msText, plainValue },
    { "lowRelease", "lowReleaseMs", NEEDS_TRANS ("Low Release"), 10.0f, 500.0f, 0.0f, 0.5f, 120.0f, msText, plainValue },
    { "lowGain", "lowGainDb", NEEDS_TRANS ("Low Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "lowSidechain", "lowSidechain", NEEDS_TRANS ("Low Sidechain"), 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, onText, onValue },

    { "midThreshold", "midThresholdDb", NEEDS_TRANS ("Mid Threshold"), -60.0f, 0.0f, 0.0f, 1.0f, -20.0f, dbText, plainValue },
    { "midRatio", "midRatio", NEEDS_TRANS ("Mid Ratio"), 1.0f, 20.0f, 0.0f, 0.4f, 2.0f, ratioText, plainValue },
    { "midAttack", "midAttackMs", NEEDS_TRANS ("Mid Attack"), 0.3f, 200.0f, 0.0f, 0.4f, 10.0f, msText, plainValue },
    { "midRelease", "midReleaseMs", NEEDS_TRANS ("Mid Release"), 10.0f, 500.0f, 0.0f, 0.5f, 100.0f, msText, plainValue },
    { "midGain", "midGainDb", NEEDS_TRANS ("Mid Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "midSidechain", "midSidechain", NEEDS_TRANS ("Mid Sidechain"), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, onText, onValue },

    { "highThreshold", "highThresholdDb", NEEDS_TRANS ("High Threshold"), -60.0f, 0.0f, 0.0f, 1.0f, -20.0f, dbText, plainValue },
    { "highRatio", "highRatio", NEEDS_TRANS ("High Ratio"), 1.0f, 20.0f, 0.0f, 0.4f, 2.0f, ratioText, plainValue },
    { "highAttack", "highAttackMs", NEEDS_TRANS ("High Attack"), 0.3f, 200.0f, 0.0f, 0.4f, 5.0f, msText, plainValue },
    { "highRelease", "highReleaseMs", NEEDS_TRANS ("High Release"), 10.0f, 500.0f, 0.0f, 0.5f, 80.0f, msText, plainValue },
    { "highGain", "highGainDb", NEEDS_TRANS ("High Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "highSidechain", "highSidechain", NEEDS_TRANS ("High Sidechain"), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, onText, onValue },

    { "sidechainGain", "sidechainDb", NEEDS_TRANS ("Sidechain gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
}};

namespace
{
    using namespace layout;
    using MC = MultibandCompressor;

    // The bands side by side, low to high, each a compressor of its own.
    constexpr Item multibandCompressorItems[] {
        section ("Low", 0, true),
            toggle (MC::parameterOf (0, MC::sidechainOn), "Sidechain"),
            knob (MC::parameterOf (0, MC::thresholdDb), "Threshold", Size::large), knob (MC::parameterOf (0, MC::ratio), "Ratio", Size::large),
            row(),
            knob (MC::parameterOf (0, MC::attackMs), "Attack", Size::small), knob (MC::parameterOf (0, MC::releaseMs), "Release", Size::small),
            knob (MC::parameterOf (0, MC::gainDb), "Gain", Size::small),
        section ("Mid", 0, true),
            toggle (MC::parameterOf (1, MC::sidechainOn), "Sidechain"),
            knob (MC::parameterOf (1, MC::thresholdDb), "Threshold", Size::large), knob (MC::parameterOf (1, MC::ratio), "Ratio", Size::large),
            row(),
            knob (MC::parameterOf (1, MC::attackMs), "Attack", Size::small), knob (MC::parameterOf (1, MC::releaseMs), "Release", Size::small),
            knob (MC::parameterOf (1, MC::gainDb), "Gain", Size::small),
        section ("High", 0, true),
            toggle (MC::parameterOf (2, MC::sidechainOn), "Sidechain"),
            knob (MC::parameterOf (2, MC::thresholdDb), "Threshold", Size::large), knob (MC::parameterOf (2, MC::ratio), "Ratio", Size::large),
            row(),
            knob (MC::parameterOf (2, MC::attackMs), "Attack", Size::small), knob (MC::parameterOf (2, MC::releaseMs), "Release", Size::small),
            knob (MC::parameterOf (2, MC::gainDb), "Gain", Size::small),
        pageRow(),
        section ("Crossover", 0, true),
            knob (MC::lowMidHz, "Low/Mid", Size::medium), knob (MC::midHighHz, "Mid/High", Size::medium),
        section ("Levels", 0, true),
            knob (MC::sidechainDb, "Sidechain", Size::medium), knob (MC::outputDb, "Output", Size::medium),
    };
} // namespace

const layout::EditorLayout MultibandCompressor::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "multiband-compressor", .parameters = parameters, .items = multibandCompressorItems
};

} // namespace carve::kernels::multiband

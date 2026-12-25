#include "Bitcrusher.h"

namespace carve::kernels::bitcrusher
{

namespace
{
    constexpr float minBits = 1.0f, maxBits = 16.0f;
    constexpr float minRateHz = 200.0f, maxRateHz = 48000.0f;
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
const std::array<ParameterInfo, 4> Bitcrusher::parameters {{
    { "bits", "bits", NEEDS_TRANS ("Bits"), minBits, maxBits, 0.0f, 1.0f, 8.0f,
      [] (float v)               { return juce::String (v, 1) + " bit"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "rate", "rateHz", NEEDS_TRANS ("Rate"), minRateHz, maxRateHz, 0.0f, 0.3f, 11025.0f,
      [] (float v)
      {
          return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " Hz"
                             : juce::String (v / 1000.0f, 1) + " kHz";
      },
      [] (const juce::String& s)
      {
          const auto v = s.getFloatValue();
          return s.containsIgnoreCase ("k") ? v * 1000.0f : v;
      } },

    { "mix", "mix", NEEDS_TRANS ("Mix"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f,
      [] (float v)               { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },

    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 12.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)               { return juce::String (v, 1) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
}};

namespace
{
    using namespace layout;

    // The two stages, then what is done with the result.
    constexpr Item bitcrusherItems[] {
        section ("Crush", 0, true),
            knob (Bitcrusher::bits, "Bits", Size::large), knob (Bitcrusher::rateHz, "Rate", Size::large),
        section ("Output", 0, true),
            knob (Bitcrusher::mix, "Mix", Size::medium), knob (Bitcrusher::outputDb, "Output", Size::medium),
    };
} // namespace

const layout::EditorLayout Bitcrusher::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "bitcrusher", .parameters = parameters, .items = bitcrusherItems
};

} // namespace carve::kernels::bitcrusher

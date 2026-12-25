#include "Saturation.h"

#include <algorithm>
#include <cmath>

namespace carve::kernels::saturation
{

namespace
{
    // How far off-centre the tanh sits. Enough for the even harmonics to be
    // audible at moderate drive, not so much that the waveform visibly leans.
    constexpr float shaperBias = 0.25f;

    // The tanh is shifted by the bias and re-centred so silence stays at zero,
    // then normalised the same way the distortion is: unity in is unity out
    // once drive is past 0dB, so turning drive up gets thicker rather than
    // louder and the mix control blends rather than fades.
    struct Shaper
    {
        explicit Shaper (float driveGain) noexcept
            : gain (driveGain),
              offset (std::tanh (shaperBias)),
              scale (1.0f / (std::tanh (juce::jmax (1.0f, driveGain) + shaperBias) - std::tanh (shaperBias)))
        {
        }

        float operator() (float x) const noexcept
        {
            return (std::tanh (x * gain + shaperBias) - offset) * scale;
        }

        float gain, offset, scale;
    };

    juce::String percentText (float v)          { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
const std::array<ParameterInfo, 4> Saturation::parameters {{
    { "drive", "driveDb", NEEDS_TRANS ("Drive"), 0.0f, 36.0f, 0.0f, 1.0f, 8.0f,
      [] (float v)               { return juce::String (juce::roundToInt (v)) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
    { "tone", "tone", NEEDS_TRANS ("Tone"), -1.0f, 1.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)
      {
          const auto percent = juce::roundToInt (v * 100.0f);
          return (percent > 0 ? "+" : "") + juce::String (percent) + "%";
      },
      percentValue },
    { "mix", "mix", NEEDS_TRANS ("Mix"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, percentText, percentValue },
    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 12.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)               { return juce::String (v, 1) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
}};

namespace
{
    using namespace layout;

    // The shaper's curve first: its lean is what the asymmetry is. The
    // negative side reaches past -1 (the bias is re-centred, not clipped), so
    // the axes go to 2 to show it rather than cut it off.
    constexpr Item saturationItems[] {
        graph ("curve", GraphAxes::amplitude, -2.0f, 2.0f),
        section ("Drive", 0, true),
            knob (Saturation::driveDb, "Drive", Size::large), knob (Saturation::tone, "Tone", Size::medium),
        section ("Output", 0, true),
            knob (Saturation::mix, "Mix", Size::medium), knob (Saturation::outputDb, "Output", Size::medium),
    };
} // namespace

const layout::EditorLayout Saturation::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "saturation", .parameters = parameters, .items = saturationItems
};

} // namespace carve::kernels::saturation

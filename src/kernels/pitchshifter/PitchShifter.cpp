#include "PitchShifter.h"

namespace carve::kernels::pitchshifter
{

// "semitones up" and its property are the engine plugin's; presets and
// automation saved against it keep working.
const std::array<ParameterInfo, 1> PitchShifter::parameters {{
    { "semitones up", "semitonesUp", NEEDS_TRANS ("Semitones"), -maxSemitones, maxSemitones, 0.0f, 1.0f, 0.0f,
      [] (float v)
      {
          if (std::abs (v) < 0.01f)
              return juce::String ("Original pitch");

          return (v > 0.0f ? "+" : "") + juce::String (v, 2) + " st";
      },
      [] (const juce::String& s)
      {
          return juce::jlimit (-maxSemitones, maxSemitones, s.getFloatValue());
      } },
}};

namespace
{
    using namespace layout;

    // One knob, and the page that says what it does.
    constexpr Item pitchShifterItems[] {
        section ("Pitch", 0, true),
            knob (PitchShifter::semitones, "Semitones", Size::xlarge),
    };
} // namespace

const layout::EditorLayout PitchShifter::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "pitch-shifter", .parameters = parameters, .items = pitchShifterItems
};

} // namespace carve::kernels::pitchshifter

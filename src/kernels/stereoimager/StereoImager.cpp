#include "StereoImager.h"

namespace carve::kernels::stereoimager
{

// The ids, properties, ranges and defaults are the ones songs already hold.
const std::array<ParameterInfo, 2> StereoImager::parameters {{
    { "width", "width", NEEDS_TRANS ("Width"), 0.0f, 200.0f, 0.0f, 1.0f, 100.0f,
      [] (float v) { return v <= 0.5f ? juce::String ("mono") : juce::String (juce::roundToInt (v)) + "%"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
    { "monoBelow", "monoBelow", NEEDS_TRANS ("Mono Below"), monoOff, 500.0f, 0.0f,
      skewForCentre (monoOff, 500.0f, 120.0f), monoOff,
      [] (float v) { return v <= monoOff + 0.5f ? juce::String ("off") : juce::String (juce::roundToInt (v)) + " Hz"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
}};

namespace
{
    using namespace layout;

    // Two controls; the window draws and drags them on its own graph too.
    constexpr Item stereoImagerItems[] {
        section ("Stereo", 0, true),
            knob (StereoImager::width, "Width", Size::large), knob (StereoImager::monoBelow, "Mono Below", Size::large),
    };
} // namespace

const layout::EditorLayout StereoImager::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "stereo-imager", .parameters = parameters, .items = stereoImagerItems
};

} // namespace carve::kernels::stereoimager

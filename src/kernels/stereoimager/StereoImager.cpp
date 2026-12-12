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

void StereoImager::prepare (const ProcessSpec& spec)
{
    fs = spec.sampleRate;
}

void StereoImager::design (float hz)
{
    // A second-order Butterworth high-pass (RBJ, Q = 1/sqrt 2), twice.
    const double w0 = juce::MathConstants<double>::twoPi * juce::jmin ((double) hz, fs * 0.45) / fs;
    const double alpha = std::sin (w0) / (2.0 * (1.0 / juce::MathConstants<double>::sqrt2)), cw = std::cos (w0);
    const double a0 = 1.0 + alpha;

    for (auto& f : highPass)
    {
        f.b0 = (1.0 + cw) / 2.0 / a0;
        f.b1 = -(1.0 + cw) / a0;
        f.b2 = f.b0;
        f.a1 = -2.0 * cw / a0;
        f.a2 = (1.0 - alpha) / a0;
    }

    designedHz = hz;
}

void StereoImager::process (const ProcessBlock& block) noexcept
{
    if (block.numChannels < 2)
        return;

    auto* l = block.channels[0];
    auto* r = block.channels[1];
    const int n = block.numSamples;

    const auto cutoff = block.parameters[monoBelow];
    const bool monoBass = cutoff > monoOff + 0.5f;

    if (monoBass && std::abs (cutoff - designedHz) > 0.01f)
        design (cutoff);

    // The width glides to where it is set over the block.
    const auto target = block.parameters[width] / 100.0f;

    if (! started)
    {
        widthNow = target;
        started = true;
    }

    const auto step = (target - widthNow) / (float) juce::jmax (1, n);

    for (int i = 0; i < n; ++i)
    {
        widthNow += step;
        const double mid = 0.5 * ((double) l[i] + r[i]);
        double side = 0.5 * ((double) l[i] - r[i]);

        if (monoBass)
            side = highPass[1].process (highPass[0].process (side));

        side *= widthNow;
        l[i] = (float) (mid + side);
        r[i] = (float) (mid - side);
    }

    widthNow = target;
}

} // namespace carve::kernels::stereoimager

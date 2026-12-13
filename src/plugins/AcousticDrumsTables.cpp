#include "AcousticDrumsKernel.h"

// The Acoustic Drums' parameter table and its layout table: plain data, apart
// from the kernel (AcousticDrumsKernel.cpp) so that what draws them (the UI
// playground's layout stories) need not bring the kit and its decoder.

namespace carve::plugins
{

namespace
{
    float plain (const juce::String& s)  { return s.getFloatValue(); }
    juce::String dbText (float v)        { return juce::String (v, 1) + " dB"; }
    juce::String msText (float v)        { return v < 10.0f ? juce::String (v, 1) + " ms" : juce::String (juce::roundToInt (v)) + " ms"; }
}

// In the order the plugin added them before it moved onto this type, with
// the same properties and defaults: songs keep their state.
const std::array<kernels::ParameterInfo, 6> AcousticDrumsKernel::parameters {{
    { "compThreshold", "compThreshold", "Comp Threshold", -40.0f, 0.0f, 0.0f, 1.0f, -18.0f, dbText, plain },
    { "compRatio", "compRatio", "Comp Ratio", 1.0f, 20.0f, 0.0f, kernels::skewForCentre (1.0f, 20.0f, 4.0f), 4.0f,
      [] (float v) { return juce::String (v, v < 10.0f ? 1 : 0) + ":1"; }, plain },
    { "compAttack", "compAttack", "Comp Attack", 0.1f, 100.0f, 0.0f, kernels::skewForCentre (0.1f, 100.0f, 10.0f), 10.0f, msText, plain },
    { "compRelease", "compRelease", "Comp Release", 10.0f, 1000.0f, 0.0f, kernels::skewForCentre (10.0f, 1000.0f, 120.0f), 120.0f, msText, plain },
    { "compMakeup", "compMakeup", "Comp Makeup", 0.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plain },
    { "compMix", "compMix", "Comp Mix", 0.0f, 1.0f, 0.0f, 1.0f, 1.0f,
      [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "% wet"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },
}};

namespace
{
    using namespace kernels::layout;
    using K = AcousticDrumsKernel;

    // The pads, on the General MIDI kit's notes, a column each; each pad's
    // number is its place in getPads (what lights it). The per-drum knobs
    // (Level, Tune, Decay, Attack, Body, Noise, Tone) are plain properties
    // of the plugin, not parameters, so a table cannot hold them: the app's
    // own editor shows them for the pad picked.
    constexpr Item acousticDrumsItems[] {
        section ("Kick & Snare", 4),
            pad ("Kick", 36, 0), pad ("Snare", 38, 1), pad ("Rim", 40, 2), pad ("X-Stk", 37, 3),
        section ("Hi-Hat", 5),
            pad ("CH", 42, 4), pad ("Pedal", 44, 5), pad ("Half", 52, 6), pad ("OH", 46, 7), pad ("Splash", 55, 8),

        pageRow(),
        section ("Toms", 4),
            pad ("HT", 50, 9), pad ("MT", 48, 10), pad ("LT", 45, 11), pad ("FT", 43, 12),
        section ("Cymbals", 3),
            pad ("Crash", 49, 13), pad ("Ride", 51, 14), pad ("Bell", 53, 15),

        pageRow(),
        section ("Percussion", 6),
            pad ("Cowbl", 56, 16), pad ("Tamb", 54, 17), pad ("Shakr", 70, 18), pad ("Clave", 75, 19),
            pad ("WB Hi", 76, 20), pad ("WB Lo", 77, 21),
        section ("Hand Drums", 6),
            pad ("Bng Hi", 60, 22), pad ("Bng Lo", 61, 23), pad ("Conga", 63, 24), pad ("Tumba", 64, 25),
            pad ("Tmb Hi", 65, 26), pad ("Tmb Lo", 66, 27),

        pageRow(),
        // The kit's bus compressor, after everything. Whether it is on is a
        // switch of the plugin's, not a parameter: a preset sets it.
        section ("Compressor"),
            knob (K::compThreshold, "Threshold", Size::large),
            knob (K::compRatio, "Ratio", Size::medium),
            knob (K::compAttack, "Attack", Size::medium),
            knob (K::compRelease, "Release", Size::medium),
            knob (K::compMakeup, "Makeup", Size::medium),
            knob (K::compMix, "Mix", Size::large),
    };
} // namespace

const kernels::layout::EditorLayout AcousticDrumsKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "acoustic-drums", .parameters = parameters, .items = acousticDrumsItems
};

} // namespace carve::plugins

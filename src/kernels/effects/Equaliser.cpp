#include "Equaliser.h"

#include <algorithm>
#include <complex>

namespace carve::kernels::effects
{

namespace
{
    using Coefficients = Equaliser::Coefficients;

    enum class Shape { lowShelf, peak, highShelf };

    constexpr Shape shapes[Equaliser::numBands] { Shape::lowShelf, Shape::peak, Shape::peak, Shape::highShelf };

    // Below this a band is not heard, and is left out.
    constexpr float silentDb = 0.001f;

    // The Audio EQ Cookbook (R. Bristow-Johnson), normalised by a0.
    Coefficients design (Shape shape, double sampleRate, float hz, float db, float q) noexcept
    {
        Coefficients c;

        if (std::abs (db) < silentDb)
            return c;

        const auto f = juce::jlimit ((double) Equaliser::minFreq, 0.49 * sampleRate, (double) hz);
        const auto a = std::pow (10.0, (double) db / 40.0);
        const auto w0 = juce::MathConstants<double>::twoPi * f / sampleRate;
        const auto cosW = std::cos (w0);
        const auto alpha = std::sin (w0) / (2.0 * juce::jlimit ((double) Equaliser::minQ, (double) Equaliser::maxQ, (double) q));
        const auto shelf = 2.0 * std::sqrt (a) * alpha;

        double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;

        switch (shape)
        {
            case Shape::peak:
                b0 = 1.0 + alpha * a;
                b1 = -2.0 * cosW;
                b2 = 1.0 - alpha * a;
                a0 = 1.0 + alpha / a;
                a1 = -2.0 * cosW;
                a2 = 1.0 - alpha / a;
                break;

            case Shape::lowShelf:
                b0 = a * ((a + 1.0) - (a - 1.0) * cosW + shelf);
                b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * cosW);
                b2 = a * ((a + 1.0) - (a - 1.0) * cosW - shelf);
                a0 = (a + 1.0) + (a - 1.0) * cosW + shelf;
                a1 = -2.0 * ((a - 1.0) + (a + 1.0) * cosW);
                a2 = (a + 1.0) + (a - 1.0) * cosW - shelf;
                break;

            case Shape::highShelf:
                b0 = a * ((a + 1.0) + (a - 1.0) * cosW + shelf);
                b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cosW);
                b2 = a * ((a + 1.0) + (a - 1.0) * cosW - shelf);
                a0 = (a + 1.0) - (a - 1.0) * cosW + shelf;
                a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cosW);
                a2 = (a + 1.0) - (a - 1.0) * cosW - shelf;
                break;
        }

        c.b0 = (float) (b0 / a0);
        c.b1 = (float) (b1 / a0);
        c.b2 = (float) (b2 / a0);
        c.a1 = (float) (a1 / a0);
        c.a2 = (float) (a2 / a0);
        c.active = true;
        return c;
    }

    Coefficients designBand (int band, std::span<const float> v, double sampleRate) noexcept
    {
        const auto at = (size_t) band * 3;
        return design (shapes[band], sampleRate, v[at], v[at + 1], v[at + 2]);
    }

    juce::String hzText (float v)
    {
        return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " Hz" : juce::String (v / 1000.0f, 2) + " kHz";
    }

    float hzValue (const juce::String& s)
    {
        const auto v = s.getFloatValue();
        return s.containsIgnoreCase ("k") ? v * 1000.0f : v;
    }

    juce::String dbText (float v)          { return juce::String (v, 1) + " dB"; }
    juce::String qText (float v)           { return juce::String (v, 2); }
    float plainValue (const juce::String& s)  { return s.getFloatValue(); }

    juce::String msText (float v)         { return juce::String (v, 1) + " ms"; }
    juce::String onText (float v)         { return v >= 0.5f ? juce::String (TRANS ("On")) : juce::String (TRANS ("Off")); }
    float onValue (const juce::String& s)  { return s.containsIgnoreCase ("on") ? 1.0f : s.getFloatValue(); }

    constexpr float freqSkew = 0.25f;
} // namespace

#define CARVE_EQ_BAND(freqId, gainId, qId, freqProperty, gainProperty, qProperty, freqName, gainName, qName, freqDefault)          \
    { freqId, freqProperty, freqName, minFreq, maxFreq, 0.0f, freqSkew, freqDefault, hzText, hzValue },                           \
    { gainId, gainProperty, gainName, minGain, maxGain, 0.0f, 1.0f, 0.0f, dbText, plainValue },                                    \
    { qId, qProperty, qName, minQ, maxQ, 0.0f, 0.5f, 0.5f, qText, plainValue }

// A band's ducking, off until it is asked for.
#define CARVE_EQ_DUCK(id, property, name)                                                                                         \
    { id " duck", property "Duck", NEEDS_TRANS (name " duck"), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, onText, onValue },                     \
    { id " duck range", property "DuckRange", NEEDS_TRANS (name " duck range"), deepestRange, 0.0f, 0.0f, 1.0f, -9.0f, dbText, plainValue }, \
    { id " duck threshold", property "DuckThreshold", NEEDS_TRANS (name " duck threshold"), -60.0f, 0.0f, 0.0f, 1.0f, -48.0f, dbText, plainValue }

// tracktion's ids (which automation lanes name), properties and defaults.
const std::array<ParameterInfo, Equaliser::numParameters> Equaliser::parameters {{
    CARVE_EQ_BAND ("Low-pass freq", "Low-pass gain", "Low-pass Q", "loFreq", "loGain", "loQ",
                   NEEDS_TRANS ("Low-shelf freq"), NEEDS_TRANS ("Low-shelf gain"), NEEDS_TRANS ("Low-shelf Q"), 80.0f),
    CARVE_EQ_BAND ("Mid freq 1", "Mid gain 1", "Mid Q 1", "midFreq1", "midGain1", "midQ1",
                   NEEDS_TRANS ("Mid freq 1"), NEEDS_TRANS ("Mid gain 1"), NEEDS_TRANS ("Mid Q 1"), 3000.0f),
    CARVE_EQ_BAND ("Mid freq 2", "Mid gain 2", "Mid Q 2", "midFreq2", "midGain2", "midQ2",
                   NEEDS_TRANS ("Mid freq 2"), NEEDS_TRANS ("Mid gain 2"), NEEDS_TRANS ("Mid Q 2"), 5000.0f),
    CARVE_EQ_BAND ("High-pass freq", "High-pass gain", "High-pass Q", "hiFreq", "hiGain", "hiQ",
                   NEEDS_TRANS ("High-shelf freq"), NEEDS_TRANS ("High-shelf gain"), NEEDS_TRANS ("High-shelf Q"), 17000.0f),
    CARVE_EQ_DUCK ("Low", "lo", "Low"),
    CARVE_EQ_DUCK ("Mid 1", "mid1", "Mid 1"),
    CARVE_EQ_DUCK ("Mid 2", "mid2", "Mid 2"),
    CARVE_EQ_DUCK ("High", "hi", "High"),
    { "Duck attack", "duckAttackMs", NEEDS_TRANS ("Duck attack"), 0.5f, 100.0f, 0.0f, 0.4f, 5.0f, msText, plainValue },
    { "Duck release", "duckReleaseMs", NEEDS_TRANS ("Duck release"), 10.0f, 1000.0f, 0.0f, 0.4f, 80.0f, msText, plainValue },
}};

#undef CARVE_EQ_BAND
#undef CARVE_EQ_DUCK

namespace
{
    using namespace layout;

    // The response, then a box a band, low to high, and under them what of the
    // ducking is seldom turned.
    constexpr Item equaliserItems[] {
        graph ("response", GraphAxes::frequency, -24.0f, 24.0f),
        pageRow(),
        section ("Low", 0, true),
            knob (Equaliser::lowFreq, "Freq", Size::medium), row(),
            knob (Equaliser::lowGain, "Gain", Size::medium), knob (Equaliser::lowQ, "Q", Size::small),
            knob (Equaliser::duckParameter (0, Equaliser::duckRange), "Range", Size::small), toggle (Equaliser::duckParameter (0, Equaliser::duckOn), "Duck"),
        section ("Mid 1", 0, true),
            knob (Equaliser::midFreq1, "Freq", Size::medium), row(),
            knob (Equaliser::midGain1, "Gain", Size::medium), knob (Equaliser::midQ1, "Q", Size::small),
            knob (Equaliser::duckParameter (1, Equaliser::duckRange), "Range", Size::small), toggle (Equaliser::duckParameter (1, Equaliser::duckOn), "Duck"),
        section ("Mid 2", 0, true),
            knob (Equaliser::midFreq2, "Freq", Size::medium), row(),
            knob (Equaliser::midGain2, "Gain", Size::medium), knob (Equaliser::midQ2, "Q", Size::small),
            knob (Equaliser::duckParameter (2, Equaliser::duckRange), "Range", Size::small), toggle (Equaliser::duckParameter (2, Equaliser::duckOn), "Duck"),
        section ("High", 0, true),
            knob (Equaliser::highFreq, "Freq", Size::medium), row(),
            knob (Equaliser::highGain, "Gain", Size::medium), knob (Equaliser::highQ, "Q", Size::small),
            knob (Equaliser::duckParameter (3, Equaliser::duckRange), "Range", Size::small), toggle (Equaliser::duckParameter (3, Equaliser::duckOn), "Duck"),
        pageRow(),
        section ("Duck", 0, true),
            knob (Equaliser::duckParameter (0, Equaliser::duckThreshold), "Low Thr", Size::small),
            knob (Equaliser::duckParameter (1, Equaliser::duckThreshold), "Mid 1 Thr", Size::small),
            knob (Equaliser::duckParameter (2, Equaliser::duckThreshold), "Mid 2 Thr", Size::small),
            knob (Equaliser::duckParameter (3, Equaliser::duckThreshold), "High Thr", Size::small),
            knob (Equaliser::duckAttack, "Attack", Size::small), knob (Equaliser::duckRelease, "Release", Size::small),
    };
} // namespace

const layout::EditorLayout Equaliser::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "eq", .parameters = parameters, .items = equaliserItems
};

namespace
{
    std::complex<double> responseOf (const Coefficients& c, double hz, double rate) noexcept
    {
        const auto w = juce::MathConstants<double>::twoPi * hz / rate;
        const std::complex<double> z1 = std::polar (1.0, -w), z2 = z1 * z1;
        return ((double) c.b0 + (double) c.b1 * z1 + (double) c.b2 * z2) / (1.0 + (double) c.a1 * z1 + (double) c.a2 * z2);
    }
} // namespace

float Equaliser::duckResponseDb (std::span<const float> values, int band, float amountDb, double rate, float hz) noexcept
{
    const auto at = (size_t) band * 3;
    const auto c = design (shapes[band], rate, values[at], amountDb, values[at + 2]);
    return c.active ? (float) (20.0 * std::log10 (juce::jmax (1.0e-9, std::abs (responseOf (c, (double) hz, rate))))) : 0.0f;
}

float Equaliser::responseDb (std::span<const float> values, double rate, float hz) noexcept
{
    double gain = 1.0;

    for (int band = 0; band < numBands; ++band)
        if (const auto c = designBand (band, values, rate); c.active)
            gain *= std::abs (responseOf (c, (double) hz, rate));

    return (float) (20.0 * std::log10 (juce::jmax (1.0e-9, gain)));
}

} // namespace carve::kernels::effects

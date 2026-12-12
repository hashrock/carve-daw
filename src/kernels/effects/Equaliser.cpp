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

    constexpr float freqSkew = 0.25f;
} // namespace

#define CARVE_EQ_BAND(freqId, gainId, qId, freqProperty, gainProperty, qProperty, freqName, gainName, qName, freqDefault)          \
    { freqId, freqProperty, freqName, minFreq, maxFreq, 0.0f, freqSkew, freqDefault, hzText, hzValue },                           \
    { gainId, gainProperty, gainName, minGain, maxGain, 0.0f, 1.0f, 0.0f, dbText, plainValue },                                    \
    { qId, qProperty, qName, minQ, maxQ, 0.0f, 0.5f, 0.5f, qText, plainValue }

// tracktion's ids (which automation lanes name), properties and defaults.
const std::array<ParameterInfo, 12> Equaliser::parameters {{
    CARVE_EQ_BAND ("Low-pass freq", "Low-pass gain", "Low-pass Q", "loFreq", "loGain", "loQ",
                   NEEDS_TRANS ("Low-shelf freq"), NEEDS_TRANS ("Low-shelf gain"), NEEDS_TRANS ("Low-shelf Q"), 80.0f),
    CARVE_EQ_BAND ("Mid freq 1", "Mid gain 1", "Mid Q 1", "midFreq1", "midGain1", "midQ1",
                   NEEDS_TRANS ("Mid freq 1"), NEEDS_TRANS ("Mid gain 1"), NEEDS_TRANS ("Mid Q 1"), 3000.0f),
    CARVE_EQ_BAND ("Mid freq 2", "Mid gain 2", "Mid Q 2", "midFreq2", "midGain2", "midQ2",
                   NEEDS_TRANS ("Mid freq 2"), NEEDS_TRANS ("Mid gain 2"), NEEDS_TRANS ("Mid Q 2"), 5000.0f),
    CARVE_EQ_BAND ("High-pass freq", "High-pass gain", "High-pass Q", "hiFreq", "hiGain", "hiQ",
                   NEEDS_TRANS ("High-shelf freq"), NEEDS_TRANS ("High-shelf gain"), NEEDS_TRANS ("High-shelf Q"), 17000.0f),
}};

namespace
{
    using namespace layout;

    // The response, then a box a band, low to high.
    constexpr Item equaliserItems[] {
        graph ("response", GraphAxes::frequency, -24.0f, 24.0f),
        pageRow(),
        section ("Low", 0, true),
            knob (Equaliser::lowFreq, "Freq", Size::medium), row(),
            knob (Equaliser::lowGain, "Gain", Size::medium), knob (Equaliser::lowQ, "Q", Size::small),
        section ("Mid 1", 0, true),
            knob (Equaliser::midFreq1, "Freq", Size::medium), row(),
            knob (Equaliser::midGain1, "Gain", Size::medium), knob (Equaliser::midQ1, "Q", Size::small),
        section ("Mid 2", 0, true),
            knob (Equaliser::midFreq2, "Freq", Size::medium), row(),
            knob (Equaliser::midGain2, "Gain", Size::medium), knob (Equaliser::midQ2, "Q", Size::small),
        section ("High", 0, true),
            knob (Equaliser::highFreq, "Freq", Size::medium), row(),
            knob (Equaliser::highGain, "Gain", Size::medium), knob (Equaliser::highQ, "Q", Size::small),
    };
} // namespace

const layout::EditorLayout Equaliser::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "eq", .parameters = parameters, .items = equaliserItems
};

#undef CARVE_EQ_BAND

void Equaliser::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
}

void Equaliser::process (const ProcessBlock& block) noexcept
{
    if (! designed || ! std::equal (designedFor.begin(), designedFor.end(), block.parameters.begin()))
    {
        std::copy (block.parameters.begin(), block.parameters.begin() + (std::ptrdiff_t) designedFor.size(), designedFor.begin());
        designed = true;

        for (int band = 0; band < numBands; ++band)
        {
            const auto wasActive = bands[band].active;
            bands[band] = designBand (band, block.parameters, sampleRate);

            // A band coming back in starts from rest, not from what it held
            // when it went out.
            if (! wasActive)
                for (int channel = 0; channel < 2; ++channel)
                    z1[band][channel] = z2[band][channel] = 0.0f;
        }
    }

    const auto numChannels = juce::jmin (2, block.numChannels);

    for (int band = 0; band < numBands; ++band)
    {
        const auto& c = bands[band];
        if (! c.active)
            continue;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto* samples = block.channels[channel];
            auto s1 = z1[band][channel], s2 = z2[band][channel];

            // Transposed direct form II.
            for (int i = 0; i < block.numSamples; ++i)
            {
                const auto x = samples[i];
                const auto y = c.b0 * x + s1;
                s1 = c.b1 * x - c.a1 * y + s2;
                s2 = c.b2 * x - c.a2 * y;
                samples[i] = y;
            }

            z1[band][channel] = s1;
            z2[band][channel] = s2;
        }
    }
}

float Equaliser::responseDb (std::span<const float> values, double rate, float hz) noexcept
{
    const auto w = juce::MathConstants<double>::twoPi * (double) hz / rate;
    const std::complex<double> z1 = std::polar (1.0, -w), z2 = z1 * z1;
    double gain = 1.0;

    for (int band = 0; band < numBands; ++band)
        if (const auto c = designBand (band, values, rate); c.active)
            gain *= std::abs (((double) c.b0 + (double) c.b1 * z1 + (double) c.b2 * z2) / (1.0 + (double) c.a1 * z1 + (double) c.a2 * z2));

    return (float) (20.0 * std::log10 (juce::jmax (1.0e-9, gain)));
}

} // namespace carve::kernels::effects

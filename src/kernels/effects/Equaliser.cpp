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

    // How long the detector holds on to a peak: over the gaps between a low
    // note's own waves.
    constexpr double holdMs = 20.0;

    // How fast the loudest it has heard is forgotten: slowly beside a hit's
    // own decay, yet a quieter verse is ducked under in a bar or so.
    constexpr double forgetDbPerSecond = 12.0;

    // Over the threshold by this, a sound counts in full.
    constexpr double thresholdFadeDb = 6.0;

    // Less than this off a band on its way back is none.
    constexpr double restingDb = 1.0e-4;

    double perSample (double ms, double sampleRate) noexcept
    {
        return std::exp (-1.0 / (juce::jmax (0.01, ms) * 0.001 * sampleRate));
    }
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


void Equaliser::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    publishMeters (shared, std::array<float, numBands> {});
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

    const auto* trigger = shared.useSidechain.load (std::memory_order_relaxed) && block.numChannels > 2
                              ? block.channels[2] : nullptr;
    for (int band = 0; band < numBands; ++band)
        duck (band, block, trigger);
}

void Equaliser::duck (int band, const ProcessBlock& block, const float* trigger) noexcept
{
    const auto p = block.parameters;
    auto& d = ducks[band];
    const auto depth = (double) -p[(size_t) duckParameter (band, duckRange)];
    const auto on = trigger != nullptr && p[(size_t) duckParameter (band, duckOn)] >= 0.5f && depth > 0.0;

    // Turned off, it goes on until the band is back where it was.
    if (! on && d.reduction <= 0.0)
    {
        d.running = false;
        shared.bandReductionDb[band].store (0.0f, std::memory_order_relaxed);
        return;
    }

    if (! d.running)
        d = {};
    d.running = true;

    const auto shape = shapes[band];
    const auto hz = juce::jlimit ((double) minFreq, 0.49 * sampleRate, (double) p[(size_t) band * 3]);
    const auto q = juce::jlimit ((double) minQ, (double) maxQ, (double) p[(size_t) band * 3 + 2]);
    const auto warped = std::tan (juce::MathConstants<double>::pi * hz / sampleRate);

    // The detector's filter: the stretch the band moves, level 1 at its best.
    // A shelf's has no hump at the corner, whatever the shelf's own Q.
    const auto heardK = shape == Shape::peak ? 1.0 / q : juce::MathConstants<double>::sqrt2;
    const auto heardA1 = 1.0 / (1.0 + warped * (warped + heardK));
    const auto heardA2 = warped * heardA1;

    const auto thresholdDb = (double) p[(size_t) duckParameter (band, duckThreshold)];
    const auto thresholdPower = std::pow (10.0, thresholdDb * 0.1);
    const auto hold = perSample (holdMs, sampleRate);
    const auto forget = std::pow (10.0, -0.1 * forgetDbPerSecond / sampleRate);
    const auto isNew = std::pow (10.0, 0.1 * newByDb);
    const auto rise = perSample ((double) p[duckAttack], sampleRate);
    const auto fall = perSample ((double) p[duckRelease], sampleRate);
    const auto numChannels = juce::jmin (2, block.numChannels);

    auto most = 0.0;

    for (int i = 0; i < block.numSamples; ++i)
    {
        auto target = 0.0;

        if (on)
        {
            // Twice through: once would let in enough of what sounds far
            // from the band to pass for something there.
            auto heard = (double) trigger[i];
            for (int pass = 0; pass < 2; ++pass)
            {
                const auto v3 = heard - d.heard2[pass];
                const auto v1 = heardA1 * d.heard1[pass] + heardA2 * v3;
                const auto v2 = d.heard2[pass] + warped * v1;
                d.heard1[pass] = 2.0 * v1 - d.heard1[pass];
                d.heard2[pass] = 2.0 * v2 - d.heard2[pass];
                heard = shape == Shape::peak ? heardK * v1 : shape == Shape::lowShelf ? v2 : heard - heardK * v1 - v2;
            }
            d.envelope = juce::jmax (heard * heard, d.envelope * hold);

            d.loudest = juce::jmax (d.envelope, d.loudest * forget);
            if (d.envelope > d.lowest * isNew)
                d.peak = d.lowest = d.envelope;
            d.peak = juce::jmax (d.peak, d.envelope);
            d.lowest = juce::jmin (d.lowest, d.envelope);

            if (d.envelope > thresholdPower)
            {
                const auto level = 10.0 * std::log10 (d.envelope);
                const auto peak = 10.0 * std::log10 (d.peak);
                const auto under = peak - level;
                const auto faint = 10.0 * std::log10 (d.loudest) - peak;
                target = depth * juce::jlimit (0.0, 1.0, (goneByDb - under) / (goneByDb - fullWithinDb))
                               * juce::jlimit (0.0, 1.0, (faintByDb - faint) / (faintByDb - faintFromDb))
                               * juce::jmin (1.0, (level - thresholdDb) / thresholdFadeDb);
            }
        }

        d.reduction = target + (target > d.reduction ? rise : fall) * (d.reduction - target);
        if (target <= 0.0 && d.reduction < restingDb)
            d.reduction = 0.0;
        most = juce::jmax (most, d.reduction);

        // The band's own shape at this gain, as design() has it, in the form
        // whose state does not depend on the gain. At rest it runs on, and
        // what it gives is the input.
        const auto a = d.reduction > 0.0 ? std::pow (10.0, -d.reduction / 40.0) : 1.0;
        auto g = warped, k = 1.0 / q, m0 = 1.0, m1 = 0.0, m2 = 0.0;
        switch (shape)
        {
            case Shape::peak:
                k = 1.0 / (q * a);
                m1 = k * (a * a - 1.0);
                break;
            case Shape::lowShelf:
                g = warped / std::sqrt (a);
                m1 = k * (a - 1.0);
                m2 = a * a - 1.0;
                break;
            case Shape::highShelf:
                g = warped * std::sqrt (a);
                m0 = a * a;
                m1 = k * (1.0 - a) * a;
                m2 = 1.0 - a * a;
                break;
        }
        const auto a1 = 1.0 / (1.0 + g * (g + k));
        const auto a2 = g * a1;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto& s1 = d.s1[channel];
            auto& s2 = d.s2[channel];
            const auto x = (double) block.channels[channel][i];
            const auto v3 = x - s2;
            const auto v1 = a1 * s1 + a2 * v3;
            const auto v2 = s2 + g * v1;
            s1 = 2.0 * v1 - s1;
            s2 = 2.0 * v2 - s2;
            if (d.reduction > 0.0)
                block.channels[channel][i] = (float) (m0 * x + m1 * v1 + m2 * v2);
        }
    }

    shared.bandReductionDb[band].store ((float) -most, std::memory_order_relaxed);
}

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

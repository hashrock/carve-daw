#include "MultibandLimiter.h"

#include "BandText.h"

namespace carve::kernels::multiband
{

namespace
{
    // As the Limiter's (kernels/limiter).
    constexpr double lookaheadSeconds = 0.002;
    constexpr double attackSeconds = 0.0004;

    float smoothingCoefficient (double seconds, double sampleRate) noexcept
    {
        return (float) (1.0 - std::exp (-1.0 / juce::jmax (1.0, seconds * sampleRate)));
    }

    juce::String msText (float v)
    {
        return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " ms"
                           : juce::String (v * 0.001f, 2) + " s";
    }

    float msValue (const juce::String& s)
    {
        const auto v = s.getFloatValue();
        return s.containsIgnoreCase ("ms") ? v : v * 1000.0f;
    }
} // namespace

const std::array<ParameterInfo, MultibandLimiter::numParameters> MultibandLimiter::parameters {{
    { "input", "inputDb", NEEDS_TRANS ("Input"), -12.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "ceiling", "ceilingDb", NEEDS_TRANS ("Ceiling"), -12.0f, 0.0f, 0.0f, 1.0f, -0.3f, dbText, plainValue },
    { "release", "releaseMs", NEEDS_TRANS ("Release"), 10.0f, 1000.0f, 0.0f, 0.4f, 100.0f, msText, msValue },
    { "lowMid", "lowMidHz", NEEDS_TRANS ("Low/Mid"), 30.0f, 500.0f, 0.0f, 0.4f, 120.0f, hzText, hzValue },
    { "midHigh", "midHighHz", NEEDS_TRANS ("Mid/High"), 500.0f, 12000.0f, 0.0f, 0.35f, 2500.0f, hzText, hzValue },
    { "lowThreshold", "lowThresholdDb", NEEDS_TRANS ("Low Threshold"), -24.0f, 0.0f, 0.0f, 1.0f, -6.0f, dbText, plainValue },
    { "midThreshold", "midThresholdDb", NEEDS_TRANS ("Mid Threshold"), -24.0f, 0.0f, 0.0f, 1.0f, -6.0f, dbText, plainValue },
    { "highThreshold", "highThresholdDb", NEEDS_TRANS ("High Threshold"), -24.0f, 0.0f, 0.0f, 1.0f, -6.0f, dbText, plainValue },
    { "lowGain", "lowGainDb", NEEDS_TRANS ("Low Gain"), -12.0f, 12.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "midGain", "midGainDb", NEEDS_TRANS ("Mid Gain"), -12.0f, 12.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "highGain", "highGainDb", NEEDS_TRANS ("High Gain"), -12.0f, 12.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
}};

namespace
{
    using namespace layout;
    using ML = MultibandLimiter;

    constexpr Item multibandLimiterItems[] {
        section ("Low", 0, true),
            knob (ML::lowThresholdDb, "Threshold", Size::large), knob (ML::lowGainDb, "Gain", Size::medium),
        section ("Mid", 0, true),
            knob (ML::midThresholdDb, "Threshold", Size::large), knob (ML::midGainDb, "Gain", Size::medium),
        section ("High", 0, true),
            knob (ML::highThresholdDb, "Threshold", Size::large), knob (ML::highGainDb, "Gain", Size::medium),
        pageRow(),
        section ("Crossover", 0, true),
            knob (ML::lowMidHz, "Low/Mid", Size::medium), knob (ML::midHighHz, "Mid/High", Size::medium),
        section ("Levels", 0, true),
            knob (ML::inputDb, "Input", Size::medium), knob (ML::ceilingDb, "Ceiling", Size::medium),
            knob (ML::releaseMs, "Release", Size::medium),
    };
} // namespace

const layout::EditorLayout MultibandLimiter::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "multiband-limiter", .parameters = parameters, .items = multibandLimiterItems
};

//==============================================================================
void MultibandLimiter::Stage::prepare (int lookahead)
{
    for (auto& side : delay)
        side.assign ((size_t) lookahead + 1, 0.0f);
    position = 0;
    window.resize (lookahead);
    gain = lowest = 1.0f;
}

void MultibandLimiter::Stage::process (float& left, float& right, float ceiling, float attack, float release,
                                       bool limiting) noexcept
{
    const auto length = (int) delay[0].size();
    delay[0][(size_t) position] = left;
    delay[1][(size_t) position] = right;

    const auto peak = juce::jmax (std::abs (left), std::abs (right));
    const auto target = window.push (limiting && peak > ceiling ? ceiling / peak : 1.0f);
    gain += (target - gain) * (target < gain ? attack : release);
    lowest = juce::jmin (lowest, gain);

    // The sample the window was deciding about is the one arriving now.
    position = (position + 1) % length;
    left = delay[0][(size_t) position] * gain;
    right = delay[1][(size_t) position] * gain;
}

MultibandLimiter::MultibandLimiter (Shared& s) : shared (s)
{
    publishMeters (shared, std::array<float, numStages> {});
}

void MultibandLimiter::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    lookaheadSamples = juce::jmax (1, (int) std::ceil (lookaheadSeconds * sampleRate));
    for (auto& stage : stages)
        stage.prepare (lookaheadSamples);
    attackCoefficient = smoothingCoefficient (attackSeconds, sampleRate);
}

void MultibandLimiter::process (const ProcessBlock& block) noexcept
{
    const auto numChannels = juce::jmin (maxChannels, block.numChannels);
    if (numChannels == 0 || stages[0].delay[0].empty())
        return;

    const auto p = block.parameters;
    const auto listenTo = shared.listenTo.load (std::memory_order_relaxed);
    const auto split = corners.next (p[lowMidHz], p[midHighHz], block.numSamples, sampleRate);
    const auto input = dbToGain (p[inputDb]);
    const auto ceiling = dbToGain (p[ceilingDb]);
    const auto release = smoothingCoefficient ((double) p[releaseMs] * 0.001, sampleRate);

    float thresholds[numBands], gains[numBands];
    for (int band = 0; band < numBands; ++band)
    {
        thresholds[band] = dbToGain (p[(size_t) (lowThresholdDb + band)]);
        gains[band] = dbToGain (p[(size_t) (lowGainDb + band)]);
    }
    for (auto& stage : stages)
        stage.lowest = 1.0f;

    auto& last = stages[numBands];
    for (int i = 0; i < block.numSamples; ++i)
    {
        std::array<double, numBands> split1 {}, split2 {};
        split1 = splitters[0].split (split, (double) (block.channels[0][i] * input));
        if (numChannels > 1)
            split2 = splitters[1].split (split, (double) (block.channels[1][i] * input));

        auto left = 0.0f, right = 0.0f;
        for (int band = 0; band < numBands; ++band)
        {
            auto l = (float) split1[(size_t) band], r = (float) split2[(size_t) band];
            const auto dry = listenTo > numBands;
            stages[band].process (l, r, thresholds[band], attackCoefficient, release, ! dry);
            if (listenTo > 0 && (listenTo - 1) % numBands != band)
                continue;
            left += l * (dry ? 1.0f : gains[band]);
            right += r * (dry ? 1.0f : gains[band]);
        }

        // One band alone only passes through: what the last stage takes off
        // is the whole sound's.
        last.process (left, right, ceiling, attackCoefficient, release, listenTo == 0);

        // The smoothing can leave a hair of overshoot on the sharpest
        // transients; this is what makes the ceiling a guarantee.
        if (listenTo == 0)
        {
            left = juce::jlimit (-ceiling, ceiling, left);
            right = juce::jlimit (-ceiling, ceiling, right);
        }

        block.channels[0][i] = left;
        if (numChannels > 1)
            block.channels[1][i] = right;
    }

    std::array<float, numStages> meters {};
    for (size_t stage = 0; stage < meters.size(); ++stage)
        meters[stage] = stages[stage].lowest < 1.0f ? -gainToDb (stages[stage].lowest) : 0.0f;
    publishMeters (shared, meters);

    for (int channel = numChannels; channel < block.numChannels; ++channel)
        juce::FloatVectorOperations::clear (block.channels[channel], block.numSamples);
}

} // namespace carve::kernels::multiband

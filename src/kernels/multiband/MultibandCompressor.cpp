#include "MultibandCompressor.h"

#include "BandText.h"

namespace carve::kernels::multiband
{

namespace
{
    // As the insert Compressor's (kernels/compressor).
    constexpr float kneeDb = 4.0f;

    float coefficient (float ms, double sampleRate) noexcept
    {
        return (float) std::exp (-1.0 / (juce::jmax (0.01, (double) ms) * 0.001 * sampleRate));
    }

    juce::String ratioText (float v)  { return juce::String (v, v < 10.0f ? 2 : 1) + " : 1"; }

    juce::String msText (float v)  { return juce::String (v, 1) + " ms"; }

    juce::String onText (float v)          { return v >= 0.5f ? juce::String (TRANS ("On")) : juce::String (TRANS ("Off")); }
    float onValue (const juce::String& s)  { return s.containsIgnoreCase ("on") ? 1.0f : s.getFloatValue(); }
} // namespace

// Gentle, with the bottom slower than the top, whose waves are shorter. Only
// the Low band listens to the sidechain at first: choosing a kick there is
// all it takes to duck a bass's bottom.
const std::array<ParameterInfo, MultibandCompressor::numParameters> MultibandCompressor::parameters {{
    { "lowMid", "lowMidHz", NEEDS_TRANS ("Low/Mid"), 30.0f, 500.0f, 0.0f, 0.4f, 120.0f, hzText, hzValue },
    { "midHigh", "midHighHz", NEEDS_TRANS ("Mid/High"), 500.0f, 12000.0f, 0.0f, 0.35f, 2500.0f, hzText, hzValue },

    { "lowThreshold", "lowThresholdDb", NEEDS_TRANS ("Low Threshold"), -60.0f, 0.0f, 0.0f, 1.0f, -20.0f, dbText, plainValue },
    { "lowRatio", "lowRatio", NEEDS_TRANS ("Low Ratio"), 1.0f, 20.0f, 0.0f, 0.4f, 2.0f, ratioText, plainValue },
    { "lowAttack", "lowAttackMs", NEEDS_TRANS ("Low Attack"), 0.3f, 200.0f, 0.0f, 0.4f, 10.0f, msText, plainValue },
    { "lowRelease", "lowReleaseMs", NEEDS_TRANS ("Low Release"), 10.0f, 500.0f, 0.0f, 0.5f, 120.0f, msText, plainValue },
    { "lowGain", "lowGainDb", NEEDS_TRANS ("Low Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "lowSidechain", "lowSidechain", NEEDS_TRANS ("Low Sidechain"), 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, onText, onValue },

    { "midThreshold", "midThresholdDb", NEEDS_TRANS ("Mid Threshold"), -60.0f, 0.0f, 0.0f, 1.0f, -20.0f, dbText, plainValue },
    { "midRatio", "midRatio", NEEDS_TRANS ("Mid Ratio"), 1.0f, 20.0f, 0.0f, 0.4f, 2.0f, ratioText, plainValue },
    { "midAttack", "midAttackMs", NEEDS_TRANS ("Mid Attack"), 0.3f, 200.0f, 0.0f, 0.4f, 10.0f, msText, plainValue },
    { "midRelease", "midReleaseMs", NEEDS_TRANS ("Mid Release"), 10.0f, 500.0f, 0.0f, 0.5f, 100.0f, msText, plainValue },
    { "midGain", "midGainDb", NEEDS_TRANS ("Mid Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "midSidechain", "midSidechain", NEEDS_TRANS ("Mid Sidechain"), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, onText, onValue },

    { "highThreshold", "highThresholdDb", NEEDS_TRANS ("High Threshold"), -60.0f, 0.0f, 0.0f, 1.0f, -20.0f, dbText, plainValue },
    { "highRatio", "highRatio", NEEDS_TRANS ("High Ratio"), 1.0f, 20.0f, 0.0f, 0.4f, 2.0f, ratioText, plainValue },
    { "highAttack", "highAttackMs", NEEDS_TRANS ("High Attack"), 0.3f, 200.0f, 0.0f, 0.4f, 5.0f, msText, plainValue },
    { "highRelease", "highReleaseMs", NEEDS_TRANS ("High Release"), 10.0f, 500.0f, 0.0f, 0.5f, 80.0f, msText, plainValue },
    { "highGain", "highGainDb", NEEDS_TRANS ("High Gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "highSidechain", "highSidechain", NEEDS_TRANS ("High Sidechain"), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, onText, onValue },

    { "sidechainGain", "sidechainDb", NEEDS_TRANS ("Sidechain gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
}};

namespace
{
    using namespace layout;
    using MC = MultibandCompressor;

    // The bands side by side, low to high, each a compressor of its own.
    constexpr Item multibandCompressorItems[] {
        section ("Low", 0, true),
            toggle (MC::parameterOf (0, MC::sidechainOn), "Sidechain"),
            knob (MC::parameterOf (0, MC::thresholdDb), "Threshold", Size::large), knob (MC::parameterOf (0, MC::ratio), "Ratio", Size::large),
            row(),
            knob (MC::parameterOf (0, MC::attackMs), "Attack", Size::small), knob (MC::parameterOf (0, MC::releaseMs), "Release", Size::small),
            knob (MC::parameterOf (0, MC::gainDb), "Gain", Size::small),
        section ("Mid", 0, true),
            toggle (MC::parameterOf (1, MC::sidechainOn), "Sidechain"),
            knob (MC::parameterOf (1, MC::thresholdDb), "Threshold", Size::large), knob (MC::parameterOf (1, MC::ratio), "Ratio", Size::large),
            row(),
            knob (MC::parameterOf (1, MC::attackMs), "Attack", Size::small), knob (MC::parameterOf (1, MC::releaseMs), "Release", Size::small),
            knob (MC::parameterOf (1, MC::gainDb), "Gain", Size::small),
        section ("High", 0, true),
            toggle (MC::parameterOf (2, MC::sidechainOn), "Sidechain"),
            knob (MC::parameterOf (2, MC::thresholdDb), "Threshold", Size::large), knob (MC::parameterOf (2, MC::ratio), "Ratio", Size::large),
            row(),
            knob (MC::parameterOf (2, MC::attackMs), "Attack", Size::small), knob (MC::parameterOf (2, MC::releaseMs), "Release", Size::small),
            knob (MC::parameterOf (2, MC::gainDb), "Gain", Size::small),
        pageRow(),
        section ("Crossover", 0, true),
            knob (MC::lowMidHz, "Low/Mid", Size::medium), knob (MC::midHighHz, "Mid/High", Size::medium),
        section ("Levels", 0, true),
            knob (MC::sidechainDb, "Sidechain", Size::medium), knob (MC::outputDb, "Output", Size::medium),
    };
} // namespace

const layout::EditorLayout MultibandCompressor::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "multiband-compressor", .parameters = parameters, .items = multibandCompressorItems
};

void MultibandCompressor::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    publishMeters (shared, std::array<float, numBands> {});
}

void MultibandCompressor::process (const ProcessBlock& block) noexcept
{
    const auto numAudio = juce::jmin (maxChannels, block.numChannels);
    if (numAudio < 1)
        return;

    const auto* trigger = shared.useSidechain.load (std::memory_order_relaxed) && block.numChannels > 2
                              ? block.channels[2] : nullptr;
    const auto listenTo = shared.listenTo.load (std::memory_order_relaxed);

    const auto p = block.parameters;
    const auto split = corners.next (p[lowMidHz], p[midHighHz], block.numSamples, sampleRate);
    const auto sidechainGain = dbToGain (p[sidechainDb]);
    const auto sidechainPower = sidechainGain * sidechainGain;
    const auto output = dbToGain (p[outputDb]);

    struct Band
    {
        float threshold, slope, rise, fall, gain, kneePower;
        bool hearsSidechain, heard, dry;
        float most;
    };
    Band bands[numBands];
    for (int i = 0; i < numBands; ++i)
    {
        const auto value = [&p, i] (BandParameter which) { return p[(size_t) parameterOf (i, which)]; };
        auto& b = bands[i];
        b.threshold = value (thresholdDb);
        b.slope = 1.0f - 1.0f / juce::jmax (1.0f, value (ratio));   // dB off per dB over
        b.rise = coefficient (value (attackMs), sampleRate);
        b.fall = coefficient (value (releaseMs), sampleRate);
        b.gain = dbToGain (value (gainDb));
        // Where the knee begins: under it nothing is taken off, and most of
        // the time that saves the log and the power a gain costs.
        b.kneePower = std::pow (10.0f, (b.threshold - 0.5f * kneeDb) * 0.1f);
        b.hearsSidechain = trigger != nullptr && value (sidechainOn) >= 0.5f;
        b.heard = listenTo <= 0 || (listenTo - 1) % numBands == i;
        b.dry = listenTo > numBands;
        b.most = 0.0f;
    }

    for (int i = 0; i < block.numSamples; ++i)
    {
        std::array<double, numBands> split1 {}, split2 {};
        split1 = splitters[0].split (split, (double) block.channels[0][i]);
        if (numAudio > 1)
            split2 = splitters[1].split (split, (double) block.channels[1][i]);

        const auto triggerPower = trigger != nullptr ? trigger[i] * trigger[i] * sidechainPower : 0.0f;
        double left = 0.0, right = 0.0;

        for (int k = 0; k < numBands; ++k)
        {
            auto& b = bands[k];
            const auto l = (float) split1[(size_t) k], r = (float) split2[(size_t) k];

            // Stereo-linked: one detector for both sides.
            const auto power = b.hearsSidechain ? triggerPower : juce::jmax (l * l, r * r);
            auto& mean = meanSquare[k];
            mean = power + (power > mean ? b.rise : b.fall) * (mean - power);

            auto gain = 1.0f;
            if (mean > b.kneePower)
            {
                const auto over = 10.0f * std::log10 (mean) - b.threshold;
                const auto intoKnee = over + 0.5f * kneeDb;
                const auto reduction = over >= 0.5f * kneeDb ? b.slope * over
                                                             : b.slope * (intoKnee * intoKnee) / (2.0f * kneeDb);
                b.most = juce::jmax (b.most, reduction);
                gain = dbToGain (-reduction);
            }

            if (! b.heard)
                continue;
            const auto applied = (double) (b.dry ? 1.0f : gain * b.gain);
            left += split1[(size_t) k] * applied;
            right += split2[(size_t) k] * applied;
        }

        block.channels[0][i] = (float) (left * (double) output);
        if (numAudio > 1)
            block.channels[1][i] = (float) (right * (double) output);
    }

    publishMeters (shared, std::array<float, numBands> { -bands[0].most, -bands[1].most, -bands[2].most });
}

} // namespace carve::kernels::multiband

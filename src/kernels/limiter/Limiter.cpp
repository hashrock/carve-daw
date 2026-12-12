#include "Limiter.h"

namespace carve::kernels::limiter
{

namespace
{
    juce::String dbText (float v)               { return juce::String (v, 1) + " dB"; }
    float plainValue (const juce::String& s)    { return s.getFloatValue(); }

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

    inline float smoothingCoefficient (double seconds, double sampleRate) noexcept
    {
        return (float) (1.0 - std::exp (-1.0 / juce::jmax (1.0, seconds * sampleRate)));
    }
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
// A ceiling just under full scale, and a release slow enough not to pump on
// a mix: the settings a safety limiter is left at.
const std::array<ParameterInfo, 3> Limiter::parameters {{
    { "input", "inputDb", NEEDS_TRANS ("Input"), -12.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "ceiling", "ceilingDb", NEEDS_TRANS ("Ceiling"), -12.0f, 0.0f, 0.0f, 1.0f, -0.3f, dbText, plainValue },
    { "release", "releaseMs", NEEDS_TRANS ("Release"), 10.0f, 1000.0f, 0.0f, 0.4f, 150.0f, msText, msValue },
}};

namespace
{
    using namespace layout;

    // In and ceiling are the curve's two corners; the release is how it
    // lets go.
    constexpr Item limiterItems[] {
        graph ("transfer", GraphAxes::level, -36.0f, 6.0f),
        pageRow(),
        section ("", 0, true),
            knob (Limiter::inputDb, "Input", Size::large), knob (Limiter::ceilingDb, "Ceiling", Size::large),
            knob (Limiter::releaseMs, "Release", Size::medium),
    };
} // namespace

const layout::EditorLayout Limiter::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "limiter", .parameters = parameters, .items = limiterItems
};

//==============================================================================
void Limiter::MinWindow::resize (int windowLength)
{
    length = juce::jmax (1, windowLength);
    values.assign ((size_t) length + 1, 1.0f);
    indices.assign ((size_t) length + 1, 0);
    head = tail = 0;
    position = 0;
}

float Limiter::MinWindow::push (float value) noexcept
{
    const auto capacity = (int) values.size();

    // Anything at the back that is no smaller than the new value can never be
    // the minimum again -- that is what keeps the deque monotonic, and short.
    while (tail != head)
    {
        const auto back = (tail - 1 + capacity) % capacity;

        if (values[(size_t) back] < value)
            break;

        tail = back;
    }

    values[(size_t) tail] = value;
    indices[(size_t) tail] = position;
    tail = (tail + 1) % capacity;

    // Drop the front once it has fallen out of the window.
    while (head != tail && indices[(size_t) head] <= position - length)
        head = (head + 1) % capacity;

    ++position;
    return values[(size_t) head];
}

//==============================================================================
Limiter::Limiter (Shared& s) : shared (s)
{
    shared.gainReductionDb.store (0.0f, std::memory_order_relaxed);
}

void Limiter::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    lookaheadSamples = juce::jmax (1, (int) std::ceil (lookaheadSeconds * sampleRate));

    // The only allocations, made here so process never has to.
    delayBuffer.setSize (maxChannels, lookaheadSamples + 1);
    delayBuffer.clear();
    delayWritePos = 0;
    minWindow.resize (lookaheadSamples);

    attackCoefficient = smoothingCoefficient (attackSeconds, sampleRate);
}

void Limiter::process (const ProcessBlock& block) noexcept
{
    const auto numChannels = juce::jmin (maxChannels, block.numChannels);

    if (numChannels == 0 || delayBuffer.getNumSamples() == 0)
        return;

    const auto inputGain = dbToGain (block.parameters[inputDb]);
    const auto ceiling = dbToGain (block.parameters[ceilingDb]);
    const auto releaseCoefficient = smoothingCoefficient ((double) block.parameters[releaseMs] * 0.001, sampleRate);
    const auto delayLength = delayBuffer.getNumSamples();

    auto lowestGain = 1.0f;

    for (int i = 0; i < block.numSamples; ++i)
    {
        // Stereo-linked: one peak, one gain, both channels.
        auto peak = 0.0f;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto x = block.channels[channel][i] * inputGain;
            delayBuffer.setSample (channel, delayWritePos, x);
            peak = juce::jmax (peak, std::abs (x));
        }

        // What this sample alone would need, then the worst of everything
        // still inside the lookahead window.
        const auto wanted = peak > ceiling ? ceiling / peak : 1.0f;
        const auto target = minWindow.push (wanted);

        currentGain += (target - currentGain)
                        * (target < currentGain ? attackCoefficient : releaseCoefficient);
        lowestGain = juce::jmin (lowestGain, currentGain);

        // The sample the window was deciding about is the one arriving now.
        const auto readPos = (delayWritePos + 1) % delayLength;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto delayed = delayBuffer.getSample (channel, readPos) * currentGain;

            // The smoothing can leave a hair of overshoot on the sharpest
            // transients; this is what makes the ceiling a guarantee.
            block.channels[channel][i] = juce::jlimit (-ceiling, ceiling, delayed);
        }

        delayWritePos = readPos;
    }

    shared.gainReductionDb.store (lowestGain < 1.0f ? -gainToDb (lowestGain) : 0.0f, std::memory_order_relaxed);

    for (int channel = numChannels; channel < block.numChannels; ++channel)
        juce::FloatVectorOperations::clear (block.channels[channel], block.numSamples);
}

} // namespace carve::kernels::limiter

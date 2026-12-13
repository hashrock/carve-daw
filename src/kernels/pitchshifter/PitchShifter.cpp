#include "PitchShifter.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

namespace carve::kernels::pitchshifter
{

namespace
{
    constexpr int maxChannels = 2;

    // The stretcher takes a seed for the noise it uses when asked to stretch
    // time a long way. A pitch shift never gets there, but a fixed seed keeps
    // two renders of a song identical regardless.
    constexpr long randomSeed = 1;

    // What the stretcher writes a stereo result into when the buffer is mono:
    // channel 0 is the buffer, channel 1 is nowhere.
    struct MonoOutput
    {
        struct Channel
        {
            float* data;
            float* sink;

            float& operator[] (int i) const  { return data != nullptr ? data[i] : *sink; }
        };

        Channel operator[] (int channel)  { return { channel == 0 ? left : nullptr, &sink }; }

        float* left;
        float sink = 0.0f;
    };
} // namespace

struct PitchShifter::Stretcher
{
    signalsmith::stretch::SignalsmithStretch<float> stretch { randomSeed };

    // process() reads its input after it has started writing its output, so
    // it cannot work in place: the block is copied here first.
    juce::AudioBuffer<float> input;
};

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

PitchShifter::PitchShifter() : stretcher (std::make_unique<Stretcher>())  {}
PitchShifter::~PitchShifter() = default;

void PitchShifter::prepare (const ProcessSpec& spec)
{
    // Every allocation the stretcher makes happens in here; process() only
    // ever resizes within what configure reserved.
    stretcher->stretch.presetDefault (maxChannels, (float) spec.sampleRate);
    stretcher->stretch.reset();
    stretcher->input.setSize (maxChannels, juce::jmax (1, spec.maxBlockSize));
    stretcher->input.clear();

    latency = stretcher->stretch.inputLatency() + stretcher->stretch.outputLatency();
}

void PitchShifter::process (const ProcessBlock& block) noexcept
{
    const auto numChannels = juce::jmin (maxChannels, block.numChannels);
    const auto capacity = stretcher->input.getNumSamples();

    if (numChannels == 0 || capacity == 0)
        return;

    // Not bypassed at zero: the latency has to stay what was reported, and
    // the stretcher at a factor of one is a plain delay near enough.
    stretcher->stretch.setTransposeSemitones (block.parameters[semitones]);

    for (int start = 0; start < block.numSamples; start += capacity)
    {
        const auto numSamples = juce::jmin (capacity, block.numSamples - start);

        // The stretcher is always stereo. A mono buffer feeds both sides.
        std::array<const float*, maxChannels> in {};

        for (int channel = 0; channel < maxChannels; ++channel)
        {
            const auto source = juce::jmin (channel, numChannels - 1);
            stretcher->input.copyFrom (channel, 0, block.channels[source] + start, numSamples);
            in[(size_t) channel] = stretcher->input.getReadPointer (channel);
        }

        if (numChannels > 1)
        {
            std::array<float*, maxChannels> out { block.channels[0] + start, block.channels[1] + start };
            stretcher->stretch.process (in, numSamples, out, numSamples);
        }
        else
        {
            // ...and has nowhere for the right side to go, so that output is
            // written to a single float and forgotten.
            MonoOutput out { block.channels[0] + start };
            stretcher->stretch.process (in, numSamples, out, numSamples);
        }
    }

    for (int channel = maxChannels; channel < block.numChannels; ++channel)
        juce::FloatVectorOperations::clear (block.channels[channel], block.numSamples);
}

} // namespace carve::kernels::pitchshifter

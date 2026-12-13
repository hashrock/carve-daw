#include "GabberKickKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace
{
    constexpr double cutFadeSeconds = 0.003;

    // A 4-point Hermite, for a kick played off its root note.
    inline float interpolate (const std::vector<float>& s, int i, float t) noexcept
    {
        const auto last = (int) s.size() - 1;
        const auto at = [&s, last] (int k) { return s[(size_t) juce::jlimit (0, last, k)]; };

        const auto a = at (i - 1), b = at (i), c = at (i + 1), d = at (i + 2);
        const auto c1 = 0.5f * (c - a);
        const auto c2 = a - 2.5f * b + 2.0f * c - 0.5f * d;
        const auto c3 = 0.5f * (d - a) + 1.5f * (b - c);
        return ((c3 * t + c2) * t + c1) * t + b;
    }
} // namespace

const std::array<kernels::ParameterInfo, 0> GabberKickKernel::parameters {};

const kernels::layout::EditorLayout GabberKickKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "kick-designer", .parameters = parameters, .items = {}
};

void GabberKickKernel::prepare (const kernels::ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
}

void GabberKickKernel::trigger (int note, float velocity, const std::shared_ptr<const RenderedKick>& live) noexcept
{
    if (live == nullptr || live->samples.empty())
        return;

    auto& current = voices[0];

    if (current.kick != nullptr)
    {
        current.fadeStep = 1.0 / juce::jmax (1.0, cutFadeSeconds * sampleRate);
        voices[1] = std::move (current);
    }

    current = {};
    current.kick = live;
    current.increment = (live->sampleRate / sampleRate) * std::pow (2.0, (note - rootNote) / 12.0);
    current.gain = 0.25 + 0.75 * (double) velocity;
}

void GabberKickKernel::renderVoices (float* out, int numSamples) noexcept
{
    for (auto& voice : voices)
    {
        if (voice.kick == nullptr)
            continue;

        const auto& samples = voice.kick->samples;
        const auto size = (int) samples.size();
        const auto exactRate = juce::exactlyEqual (voice.increment, 1.0);

        for (int i = 0; i < numSamples; ++i)
        {
            const auto index = (int) voice.position;

            if (index >= size || voice.fade <= 0.0)
            {
                voice.kick.reset();
                break;
            }

            const auto sample = exactRate ? samples[(size_t) index]
                                          : interpolate (samples, index, (float) (voice.position - index));

            out[i] += (float) (sample * voice.gain * voice.fade);
            voice.position += voice.increment;
            voice.fade -= voice.fadeStep;
        }
    }
}

void GabberKickKernel::process (const kernels::ProcessBlock& block) noexcept
{
    if (block.numChannels == 0)
        return;

    for (int ch = 0; ch < block.numChannels; ++ch)
        std::fill_n (block.channels[ch], block.numSamples, 0.0f);

    const auto& live = shared.kicks.pickUpShared();

    if (block.allNotesOff)
        for (auto& voice : voices)
            voice.kick.reset();

    auto* out = block.channels[0];
    int pos = 0;

    for (const auto& m : block.midi)
    {
        if (! m.isNoteOn())
            continue;

        // Seconds from the start of the block, as the host hands every
        // instrument its MIDI.
        const int at = juce::jlimit (0, block.numSamples, juce::roundToInt (m.getTimeStamp() * sampleRate));

        if (at > pos)
        {
            renderVoices (out + pos, at - pos);
            pos = at;
        }

        trigger (m.getNoteNumber(), m.getFloatVelocity(), live);
    }

    if (pos < block.numSamples)
        renderVoices (out + pos, block.numSamples - pos);

    if (block.numChannels > 1)
        std::copy_n (out, block.numSamples, block.channels[1]);
}

} // namespace carve::plugins

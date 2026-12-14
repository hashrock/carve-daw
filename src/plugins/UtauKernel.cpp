#include "UtauKernel.h"

#include <cstddef>

#include <carve_effects.h>

#include "voice/SungDynamics.h"
#include "voice/UtauLayout.h"

namespace carve::plugins
{

const std::array<kernels::ParameterInfo, 0> UtauKernel::parameters {};

const kernels::layout::EditorLayout UtauKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "utau", .parameters = parameters, .items = {}
};

// The port reads a SnippetView as carve_effects.h's CarveFxSnippet.
static_assert (offsetof (UtauKernel::SnippetView, audio) == offsetof (CarveFxSnippet, audio)
               && offsetof (UtauKernel::SnippetView, frames) == offsetof (CarveFxSnippet, frames)
               && offsetof (UtauKernel::SnippetView, id) == offsetof (CarveFxSnippet, id)
               && offsetof (UtauKernel::SnippetView, sampleRate) == offsetof (CarveFxSnippet, sample_rate)
               && offsetof (UtauKernel::SnippetView, hz) == offsetof (CarveFxSnippet, hz)
               && offsetof (UtauKernel::SnippetView, handle) == offsetof (CarveFxSnippet, handle)
               && sizeof (UtauKernel::SnippetView) == sizeof (CarveFxSnippet));

namespace
{
    // A live note let go of fades out over this long.
    constexpr double releaseMs = voice::utau::releaseMs;

    constexpr juce::uint8 triggerHeader[] = { 0x7d, 0x43, 0x55 };   // non-commercial id, "CU"
}

UtauKernel::Shared::Shared() : table (new std::atomic<Snippet*>[(size_t) maxSnippets])
{
    for (int i = 0; i < maxSnippets; ++i)
        table[(size_t) i].store (nullptr, std::memory_order_relaxed);

    // carve-core reads the table's pointers as plain ones and finds each
    // Snippet's head this far into it.
    static_assert (sizeof (std::atomic<Snippet*>) == sizeof (Snippet*) && std::atomic<Snippet*>::is_always_lock_free);
    const Snippet probe;
    nativeTable = { table.get(), (size_t) maxSnippets,
                    (size_t) (reinterpret_cast<const char*> (static_cast<const SnippetHead*> (&probe))
                              - reinterpret_cast<const char*> (&probe)),
                    &liveRecording };
}

namespace
{
    // As long as UtauSinger waits before it frees a snippet nobody plays:
    // the audio thread may have read the pointer and not yet counted itself.
    constexpr double liveRecordingGraceMs = 5000.0;
}

void UtauKernel::Shared::publishLiveRecording (std::shared_ptr<const voice::RawSample> sample)
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    for (auto& r : liveRecordings)
        if (juce::exactlyEqual (r->retiredMs, 0.0))
            r->retiredMs = now;

    if (sample == nullptr)
    {
        liveRecording.store (nullptr);
        return;
    }

    auto recording = std::make_unique<LiveRecording>();
    const auto hasAudio = sample->audio.getNumChannels() > 0;
    recording->data = hasAudio ? sample->audio.getReadPointer (0) : nullptr;
    recording->frames = hasAudio ? sample->audio.getNumSamples() : 0;
    recording->rate = sample->sampleRate;
    recording->hz = sample->hz;
    recording->ready.store (true);
    recording->sample = std::move (sample);
    liveRecording.store (recording.get());
    liveRecordings.push_back (std::move (recording));
}

void UtauKernel::Shared::collectLiveRecordings()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    liveRecordings.erase (std::remove_if (liveRecordings.begin(), liveRecordings.end(), [now] (const auto& r)
    {
        return r->retiredMs > 0.0 && now - r->retiredMs > liveRecordingGraceMs && r->playing.load() == 0;
    }), liveRecordings.end());
}

UtauKernel::~UtauKernel()
{
    for (auto& voice : voices)
        if (voice.active)
            finish (voice);
}

void UtauKernel::prepare (const kernels::ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
}

//==============================================================================
juce::MidiMessage UtauKernel::createTrigger (int id, double skipSec)
{
    const auto skip = juce::jlimit (0, (1 << 21) - 1, (int) std::lround (skipSec * 10000.0));   // 0.1 ms units

    const juce::uint8 data[] = { triggerHeader[0], triggerHeader[1], triggerHeader[2],
                                 (juce::uint8) ((id >> 14) & 0x7f), (juce::uint8) ((id >> 7) & 0x7f), (juce::uint8) (id & 0x7f),
                                 (juce::uint8) ((skip >> 14) & 0x7f), (juce::uint8) ((skip >> 7) & 0x7f), (juce::uint8) (skip & 0x7f) };

    return juce::MidiMessage::createSysExMessage (data, (int) sizeof (data));
}

bool UtauKernel::parseTrigger (const juce::MidiMessage& m, int& id, double& skipSec) noexcept
{
    if (! m.isSysEx() || m.getSysExDataSize() != 9)
        return false;

    const auto* d = m.getSysExData();

    if (d[0] != triggerHeader[0] || d[1] != triggerHeader[1] || d[2] != triggerHeader[2])
        return false;

    id = (d[3] << 14) | (d[4] << 7) | d[5];
    skipSec = ((d[6] << 14) | (d[7] << 7) | d[8]) / 10000.0;
    return true;
}

float UtauKernel::gainForExpressionStep (int step) noexcept
{
    return juce::Decibels::decibelsToGain (voice::sungDynamics::fromStep (step), -100.0f);
}

//==============================================================================
void UtauKernel::finish (Voice& voice) noexcept
{
    if (voice.snippet != nullptr)
        voice.snippet->playing.fetch_sub (1);

    // Not the last reference to a live-note recording: the Exchange keeps
    // every one it replaced while anyone holds it.
    voice = {};
}

void UtauKernel::stopAll (int fadeSamples) noexcept
{
    for (auto& voice : voices)
        if (voice.active && voice.releaseLeft < 0)
        {
            voice.releaseLength = juce::jmax (1, fadeSamples);
            voice.releaseLeft = voice.releaseLength;
        }
}

void UtauKernel::halt (int fadeSamples) noexcept
{
    // The sung notes fade out as stopAll's do, those still waiting to start
    // too; live notes carry on to their note-off.
    for (auto& voice : voices)
        if (voice.active && voice.snippet != nullptr && voice.releaseLeft < 0)
        {
            voice.releaseLength = juce::jmax (1, fadeSamples);
            voice.releaseLeft = voice.releaseLength;
        }
}

void UtauKernel::startSnippet (int id, double skipSec) noexcept
{
    if (id < 0 || id >= maxSnippets)
        return;

    auto* snippet = shared.table[(size_t) id].load();

    if (snippet == nullptr || ! snippet->ready.load (std::memory_order_acquire))
        return;   // not synthesised yet: this time round, the note is silent

    for (auto& voice : voices)
    {
        if (voice.active)
            continue;

        const auto step = snippet->sampleRate / sampleRate;
        const auto position = skipSec * snippet->sampleRate;
        const auto delay = alignmentDelay (*snippet, position, step);

        snippet->playing.fetch_add (1);
        voice.active = true;
        voice.snippet = snippet;
        voice.step = step;
        voice.position = position - delay * step;
        voice.startedAt = ++voicesStarted;
        voice.gain = 1.0f;
        return;
    }
}

int UtauKernel::alignmentDelay (const Snippet& next, double nextPosition, double nextStep) const noexcept
{
    // The sound it joins: the sung note that started last and still plays.
    const Voice* previous = nullptr;

    for (const auto& voice : voices)
        if (voice.active && voice.snippet != nullptr && voice.releaseLeft < 0 && voice.position >= 0.0
            && (previous == nullptr || voice.startedAt > previous->startedAt))
            previous = &voice;

    if (previous == nullptr)
        return 0;

    // The new sound's head -- its fade in, over the other's fade out -- and
    // the other's sound from now, compared at every delay up to the longest
    // period sung (a 70 Hz voice); every second sample is plenty.
    const auto window = (int) (0.025 * sampleRate);
    std::array<double, 4096> score {};   // the audio thread allocates nothing
    const auto maxDelay = juce::jmin ((int) score.size() - 1, (int) (sampleRate / 70.0));
    const auto& nextAudio = next.audio;
    const auto& previousAudio = previous->snippet->audio;
    const auto* a = nextAudio.getReadPointer (0);
    const auto* b = previousAudio.getReadPointer (0);
    const auto aLength = nextAudio.getNumSamples(), bLength = previousAudio.getNumSamples();

    auto nextAt = [&] (int j) -> float
    {
        const auto i = (int) (nextPosition + j * nextStep);
        return i >= 0 && i < aLength ? a[i] : 0.0f;
    };

    auto previousAt = [&] (int k) -> float
    {
        const auto i = (int) (previous->position + k * previous->step);
        return i >= 0 && i < bLength ? b[i] : 0.0f;
    };

    // Too little of the other left to join: no crossfade worth aligning.
    if ((bLength - previous->position) / previous->step < window + maxDelay)
        return 0;

    std::array<float, 2048> head {};
    const auto count = juce::jmin ((int) head.size(), window / 2);
    double headEnergy = 0.0;

    for (int j = 0; j < count; ++j)
    {
        head[(size_t) j] = nextAt (j * 2);
        headEnergy += head[(size_t) j] * head[(size_t) j];
    }

    if (headEnergy < 1.0e-8)
        return 0;

    double best = -1.0;

    for (int d = 0; d <= maxDelay; ++d)
    {
        double dot = 0.0, energy = 0.0;

        for (int j = 0; j < count; ++j)
        {
            const auto p = previousAt (d + j * 2);
            dot += head[(size_t) j] * p;
            energy += p * p;
        }

        score[(size_t) d] = energy > 1.0e-8 ? dot / std::sqrt (headEnergy * energy) : 0.0;
        best = juce::jmax (best, score[(size_t) d]);
    }

    // Already in phase, or nothing alike to line up: as it is.
    if (best < 0.3 || score[0] >= best - 0.05)
        return 0;

    // The shortest delay that does nearly as well as the best: within the
    // first period, not one further on.
    for (int d = 0; d <= maxDelay; ++d)
        if (score[(size_t) d] >= best - 0.05)
            return d;

    return 0;
}

void UtauKernel::startLiveNote (int note, float velocity) noexcept
{
    // Picked up when played, not at the block's start: a bank loaded while
    // nothing plays costs the audio thread nothing until a key is pressed.
    const auto& sample = shared.liveSample.pickUpShared();

    if (sample == nullptr || sample->hz <= 0.0)
        return;

    for (auto& voice : voices)
    {
        if (voice.active)
            continue;

        voice.active = true;
        voice.raw = sample;
        voice.note = note;
        voice.step = voice::hzForMidiNote (note) / sample->hz * sample->sampleRate / sampleRate;
        voice.position = 0.0;
        voice.gain = velocity;
        return;
    }
}

void UtauKernel::releaseLiveNote (int note) noexcept
{
    const auto fade = juce::jmax (1, (int) (releaseMs * 0.001 * sampleRate));

    for (auto& voice : voices)
        if (voice.active && voice.raw != nullptr && voice.note == note && voice.releaseLeft < 0)
        {
            voice.releaseLength = fade;
            voice.releaseLeft = fade;
        }
}

void UtauKernel::renderVoices (float* left, float* right, int numSamples) noexcept
{
    for (auto& voice : voices)
    {
        if (! voice.active)
            continue;

        const auto& source = voice.snippet != nullptr ? voice.snippet->audio : voice.raw->audio;
        const auto* data = source.getReadPointer (0);
        const auto length = source.getNumSamples();

        for (int i = 0; i < numSamples; ++i)
        {
            // Held back to come in on the phase of the sound it joins.
            if (voice.position < 0.0)
            {
                voice.position += voice.step;
                continue;
            }

            const auto index = (int) voice.position;

            if (index + 1 >= length)
            {
                finish (voice);
                break;
            }

            const auto frac = (float) (voice.position - index);
            auto sample = (data[index] + (data[index + 1] - data[index]) * frac) * voice.gain;

            if (voice.releaseLeft >= 0)
            {
                sample *= (float) voice.releaseLeft / (float) voice.releaseLength;

                if (--voice.releaseLeft <= 0)
                {
                    finish (voice);
                    break;
                }
            }

            left[i] += sample;

            if (right != nullptr)
                right[i] += sample;

            voice.position += voice.step;
        }
    }
}

void UtauKernel::applyExpression (float* const* channels, int numChannels, int numSamples) noexcept
{
    // A one-pole glide with a 5 ms time constant.
    const auto coefficient = (float) std::exp (-1.0 / (0.005 * sampleRate));
    const auto target = expressionTarget * shared.outputGain.load (std::memory_order_relaxed);

    if (std::abs (expressionGain - target) < 1.0e-4f)
    {
        expressionGain = target;

        if (std::abs (expressionGain - 1.0f) > 1.0e-6f)
            for (int ch = 0; ch < numChannels; ++ch)
                juce::FloatVectorOperations::multiply (channels[ch], expressionGain, numSamples);

        return;
    }

    for (int i = 0; i < numSamples; ++i)
    {
        expressionGain = target + (expressionGain - target) * coefficient;

        for (int ch = 0; ch < numChannels; ++ch)
            channels[ch][i] *= expressionGain;
    }
}

void UtauKernel::process (const kernels::ProcessBlock& block) noexcept
{
    const auto numChannels = block.numChannels;

    if (numChannels == 0)
        return;

    for (int ch = 0; ch < numChannels; ++ch)
        juce::FloatVectorOperations::clear (block.channels[ch], block.numSamples);

    if (block.allNotesOff)
        stopAll ((int) (0.005 * sampleRate));

    const auto voiced = juce::jmin (2, numChannels);
    std::array<float*, 2> part {};
    int pos = 0;

    auto renderUpTo = [&] (int end)
    {
        if (end <= pos)
            return;

        for (int ch = 0; ch < voiced; ++ch)
            part[(size_t) ch] = block.channels[ch] + pos;

        renderVoices (part[0], voiced > 1 ? part[1] : nullptr, end - pos);
        applyExpression (part.data(), voiced, end - pos);
        pos = end;
    };

    for (const auto& m : block.midi)
    {
        renderUpTo (juce::jlimit (0, block.numSamples, juce::roundToInt (m.getTimeStamp() * sampleRate)));

        int id = -1;
        double skip = 0.0;

        if (parseTrigger (m, id, skip))
            startSnippet (id, skip);
        else if (kernels::isHalt (m))
            halt ((int) (0.005 * sampleRate));
        else if (m.isNoteOn())
            startLiveNote (m.getNoteNumber(), m.getFloatVelocity());
        else if (m.isNoteOff())
            releaseLiveNote (m.getNoteNumber());
        else if (m.isAllNotesOff() || m.isAllSoundOff())
            stopAll ((int) (0.005 * sampleRate));
        else if (m.isController() && m.getControllerNumber() == 11)
            expressionTarget = gainForExpressionStep (m.getControllerValue());
    }

    renderUpTo (block.numSamples);
}

} // namespace carve::plugins

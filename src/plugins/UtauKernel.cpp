#include "UtauKernel.h"

#include <cstddef>

#include <carve_effects.h>

#include "voice/SungDynamics.h"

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

} // namespace carve::plugins

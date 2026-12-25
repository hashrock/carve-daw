#include "Sampler.h"

#include <algorithm>
#include <cmath>

namespace carve::kernels::sampler
{

const std::array<ParameterInfo, 1> Sampler::parameters {{
    { "level", "level", NEEDS_TRANS ("Level"), -60.0f, 12.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)               { return juce::String (v, 1) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
}};

namespace
{
    using namespace layout;

    constexpr Item samplerItems[] {
        section ("OUT", 0, true),
            knob (Sampler::level, "Level", Size::large),
    };
} // namespace

const layout::EditorLayout Sampler::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "sampler", .parameters = parameters, .items = samplerItems
};

//==============================================================================
Sampler::Shared::~Shared()
{
    delete incoming.exchange (nullptr);
    delete retired.exchange (nullptr);
}

void Sampler::Shared::publish (std::unique_ptr<SoundSet> set)
{
    auto next = std::make_unique<Published>();
    if (set != nullptr)
        next->sounds = std::move (*set);

    for (const auto& sound : next->sounds)
    {
        SoundView view;
        if (sound.audio != nullptr)
        {
            const auto& buffer = sound.audio->buffer;
            view.left = buffer.getReadPointer (0);
            view.right = buffer.getReadPointer (buffer.getNumChannels() > 1 ? 1 : 0);
            view.audio = sound.audio.get();
            view.sampleRate = sound.audio->sampleRate;
            view.frames = buffer.getNumSamples();
        }
        view.start = sound.start;
        view.length = sound.length;
        view.rootNote = sound.rootNote;
        view.minNote = sound.minNote;
        view.maxNote = sound.maxNote;
        view.gainDb = sound.gainDb;
        view.pan = sound.pan;
        next->views.push_back (view);
    }

    // What the audio thread let go of since last time.
    delete retired.exchange (nullptr);

    // A set published before and never taken was never played: free to go.
    delete incoming.exchange (next.release());
}

const SoundSet* Sampler::Shared::acquire (bool& changed) noexcept
{
    changed = false;

    // One set in the retired slot at a time: until the message thread has
    // collected it, the new one waits.
    if (retired.load (std::memory_order_acquire) == nullptr)
        if (auto* next = incoming.exchange (nullptr, std::memory_order_acq_rel))
        {
            retired.store (current.release(), std::memory_order_release);
            current.reset (next);
            changed = true;
        }

    return current != nullptr ? &current->sounds : nullptr;
}

std::span<const SoundView> Sampler::Shared::currentViews() const noexcept
{
    return current != nullptr ? std::span<const SoundView> (current->views) : std::span<const SoundView>();
}

} // namespace carve::kernels::sampler

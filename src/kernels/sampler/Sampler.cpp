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

//==============================================================================
void Sampler::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    // A short fade at a note's end, where the old sampler cut it dead.
    fadeSamples = juce::jmax (1, juce::roundToInt (0.003 * sampleRate));
}

void Sampler::stop (Voice& voice) noexcept
{
    if (voice.audio != nullptr && voice.fadeLeft < 0)
        voice.fadeLeft = fadeSamples;
}

void Sampler::start (const Sound& sound, int note, float velocity) noexcept
{
    if (sound.audio == nullptr || sound.length <= 0)
        return;

    // A free voice, else the one nearest its end.
    Voice* chosen = nullptr;
    for (auto& v : voices)
        if (v.audio == nullptr)
        {
            chosen = &v;
            break;
        }

    if (chosen == nullptr)
    {
        chosen = &voices[0];
        for (auto& v : voices)
            if (v.end - v.position < chosen->end - chosen->position)
                chosen = &v;
    }

    auto& voice = *chosen;
    voice.audio = sound.audio.get();
    voice.note = note;
    voice.age = nextAge;
    voice.position = sound.start;
    voice.end = sound.start + sound.length;
    voice.step = std::exp2 ((note - sound.rootNote) / 12.0) * sound.audio->sampleRate / sampleRate;
    voice.fadeLeft = -1;

    // Quieter by up to 20 dB as velocity falls; a balance pan, full level
    // on both sides in the middle.
    const auto gain = dbToGain (sound.gainDb - 20.0f * (1.0f - velocity));
    const auto pan = juce::jlimit (-1.0f, 1.0f, sound.pan);
    voice.gainLeft = gain * (pan > 0.0f ? 1.0f - pan : 1.0f);
    voice.gainRight = gain * (pan < 0.0f ? 1.0f + pan : 1.0f);
}

void Sampler::render (float* left, float* right, int numSamples) noexcept
{
    for (auto& voice : voices)
    {
        if (voice.audio == nullptr)
            continue;

        const auto& buffer = voice.audio->buffer;
        const auto* inL = buffer.getReadPointer (0);
        const auto* inR = buffer.getReadPointer (buffer.getNumChannels() > 1 ? 1 : 0);
        const auto last = juce::jmin (voice.end, buffer.getNumSamples()) - 1;

        auto at = [last] (const float* data, int i) noexcept { return data[juce::jlimit (0, last, i)]; };

        for (int s = 0; s < numSamples; ++s)
        {
            if (voice.position >= (double) last || voice.fadeLeft == 0)
            {
                voice.audio = nullptr;
                break;
            }

            // Four-point Hermite between the samples either side.
            const auto i = (int) voice.position;
            const auto t = (float) (voice.position - i);
            auto hermite = [&] (const float* data) noexcept
            {
                const auto y0 = at (data, i - 1), y1 = at (data, i), y2 = at (data, i + 1), y3 = at (data, i + 2);
                const auto c1 = 0.5f * (y2 - y0);
                const auto c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                const auto c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                return ((c3 * t + c2) * t + c1) * t + y1;
            };

            auto fade = 1.0f;
            if (voice.fadeLeft > 0)
                fade = (float) voice.fadeLeft-- / (float) fadeSamples;

            left[s] += hermite (inL) * voice.gainLeft * fade;
            if (right != nullptr)
                right[s] += hermite (inR) * voice.gainRight * fade;

            voice.position += voice.step;
        }
    }
}

void Sampler::process (const ProcessBlock& block) noexcept
{
    if (block.numChannels <= 0)
        return;

    for (int c = 0; c < block.numChannels; ++c)
        std::fill_n (block.channels[c], block.numSamples, 0.0f);

    {
        bool changed = false;
        sounds = shared.acquire (changed);

        // What the new set does not hold is about to be freed: stopped now,
        // without a fade, before anything reads it again.
        if (changed)
            for (auto& voice : voices)
                if (voice.audio != nullptr
                     && (sounds == nullptr
                         || std::none_of (sounds->begin(), sounds->end(),
                                          [&voice] (const Sound& s) { return s.audio.get() == voice.audio; })))
                    voice.audio = nullptr;
    }

    if (block.allNotesOff)
        for (auto& voice : voices)
            stop (voice);

    float* left = block.channels[0];
    float* right = block.numChannels > 1 ? block.channels[1] : nullptr;

    int done = 0;
    for (const auto& message : block.midi)
    {
        const auto at = juce::jlimit (done, block.numSamples, juce::roundToInt (message.getTimeStamp() * sampleRate));
        render (left + done, right != nullptr ? right + done : nullptr, at - done);
        done = at;

        if (message.isNoteOn())
        {
            const auto note = message.getNoteNumber();

            // The same note again cuts the one before.
            for (auto& voice : voices)
                if (voice.audio != nullptr && voice.note == note)
                    stop (voice);

            // Every sound a note starts shares its age: the note-off that
            // ends it ends them all, and nothing struck after.
            if (sounds != nullptr)
                for (const auto& sound : *sounds)
                    if (note >= sound.minNote && note <= sound.maxNote)
                        start (sound, note, message.getFloatVelocity());
            ++nextAge;
        }
        else if (message.isNoteOff())
        {
            // The oldest note on this key still playing, and only it: a
            // note-off sharing an instant with the next note-on on the key
            // ends the note before, in either order.
            std::uint32_t oldest = 0;
            for (const auto& voice : voices)
                if (voice.audio != nullptr && voice.fadeLeft < 0 && voice.note == message.getNoteNumber()
                     && (oldest == 0 || voice.age < oldest))
                    oldest = voice.age;

            for (auto& voice : voices)
                if (voice.audio != nullptr && voice.age == oldest && voice.note == message.getNoteNumber())
                    stop (voice);
        }
        else if (message.isAllNotesOff() || message.isAllSoundOff())
        {
            for (auto& voice : voices)
                stop (voice);
        }
    }

    render (left + done, right != nullptr ? right + done : nullptr, block.numSamples - done);

    const auto target = dbToGain (block.parameters[level]);
    const auto from = levelGain < 0.0f ? target : levelGain;
    const auto slope = (target - from) / (float) juce::jmax (1, block.numSamples);
    for (int c = 0; c < juce::jmin (2, block.numChannels); ++c)
        for (int s = 0; s < block.numSamples; ++s)
            block.channels[c][s] *= from + slope * (float) (s + 1);
    levelGain = target;

    for (int c = 2; c < block.numChannels; ++c)
        std::copy_n (block.channels[c % 2], block.numSamples, block.channels[c]);
}

} // namespace carve::kernels::sampler

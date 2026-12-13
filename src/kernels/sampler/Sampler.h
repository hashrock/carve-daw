#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "../plugin/PluginKernel.h"

namespace carve::kernels::sampler
{

// A file's audio, read once and shared by every sound cut from it (the
// slices of one break on several pads).
struct AudioData
{
    juce::AudioBuffer<float> buffer;
    double sampleRate = 44100.0;
};

// One sound: an excerpt of a file, the keys it answers and how it sits in the
// mix.
struct Sound
{
    std::shared_ptr<const AudioData> audio;
    int start = 0, length = 0;   // in the file's samples
    int rootNote = 60, minNote = 0, maxNote = 127;
    float gainDb = 0.0f, pan = 0.0f;
};

using SoundSet = std::vector<Sound>;

// Carve's sampler, for the Sampler and Drum Kit generators: each note plays
// every sound whose key range holds it, repitched from the sound's root,
// until the note ends. Took over from tracktion's SamplerPlugin and does what
// it did for Carve: gain less 20 dB at no velocity, a balance pan, the same
// note again cutting the one before. Written here, none of its code.
//
// The sounds come from the song (sync/SongPlugins' samplerSoundsOf), not from the plugin's
// state: they are read on the message thread and handed over through Shared.
class Sampler
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveSampler", .name = "Sampler", .shortName = "Sampler",
                                       .instrument = true, .takesMidi = true };

    enum Parameter { level };
    static const std::array<ParameterInfo, 1> parameters;

    // The sounds, from the message thread to the audio thread without a lock.
    //
    // publish() puts a new set where the audio thread will take it at its
    // next block. The set it replaces comes back through `retired` and is
    // freed by the next publish (or with this): the audio thread frees
    // nothing. Before letting the old set go, the audio thread stops every
    // voice playing audio the new set does not hold, so no voice outlives the
    // samples it reads.
    class Shared
    {
    public:
        Shared() = default;
        ~Shared();

        // What was published, for the message thread to show: each sound
        // as the song asked for it, whether its file could be read and how
        // long it plays at its root. Only the message thread touches it.
        struct Summary
        {
            juce::String path;
            int rootNote = 60, minNote = 0, maxNote = 127;
            double seconds = 0.0;
            bool loaded = false;
        };
        std::vector<Summary> summary;

        // What the sounds were published from, for the publisher to tell an
        // unchanged list from a new one. Message thread only, like summary.
        juce::String source;

        // Message thread.
        void publish (std::unique_ptr<SoundSet>);

        // Audio thread: the set to play, taking a published one if there is
        // one and the last retired set has been collected. `changed` is set
        // when it took one.
        const SoundSet* acquire (bool& changed) noexcept;

    private:
        std::atomic<SoundSet*> incoming { nullptr }, retired { nullptr };
        std::unique_ptr<SoundSet> current;   // the audio thread's, once taken

        JUCE_DECLARE_NON_COPYABLE (Shared)
    };

    explicit Sampler (Shared& s) noexcept : shared (s) {}

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    struct Voice
    {
        const AudioData* audio = nullptr;
        int note = -1;
        std::uint32_t age = 0;
        double position = 0.0, step = 1.0;
        int end = 0;
        float gainLeft = 0.0f, gainRight = 0.0f;
        int fadeLeft = -1;   // counting down to silence once stopped; -1 while it plays
    };

    static constexpr int maxVoices = 64;

    void start (const Sound&, int note, float velocity) noexcept;
    void stop (Voice&) noexcept;
    void render (float* left, float* right, int numSamples) noexcept;

    Shared& shared;
    const SoundSet* sounds = nullptr;
    std::array<Voice, maxVoices> voices {};
    double sampleRate = 44100.0;
    int fadeSamples = 128;
    std::uint32_t nextAge = 1;
    float levelGain = -1.0f;
};

} // namespace carve::kernels::sampler

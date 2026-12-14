#include "BreakPlugin.h"

#include <cmath>
#include <cstddef>
#include <map>
#include <mutex>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

namespace carve::plugins
{

// The port reads a LoopView as carve_effects.h's CarveFxLoop.
static_assert (offsetof (kernels::breakslicer::LoopView, left) == offsetof (CarveFxLoop, left)
               && offsetof (kernels::breakslicer::LoopView, right) == offsetof (CarveFxLoop, right)
               && offsetof (kernels::breakslicer::LoopView, audio) == offsetof (CarveFxLoop, audio)
               && offsetof (kernels::breakslicer::LoopView, sampleRate) == offsetof (CarveFxLoop, sample_rate)
               && offsetof (kernels::breakslicer::LoopView, frames) == offsetof (CarveFxLoop, frames)
               && offsetof (kernels::breakslicer::LoopView, numSlices) == offsetof (CarveFxLoop, num_slices)
               && offsetof (kernels::breakslicer::LoopView, slices) == offsetof (CarveFxLoop, slices)
               && offsetof (kernels::breakslicer::LoopView, rate) == offsetof (CarveFxLoop, rate)
               && sizeof (kernels::breakslicer::LoopView) == sizeof (CarveFxLoop));

namespace
{
    // The file's loop, read now or shared from whoever read it already.
    std::shared_ptr<const BreakPlugin::Audio> loadAudio (const juce::File& file, juce::String& error)
    {
        static std::mutex mutex;
        static std::map<juce::String, std::weak_ptr<const BreakPlugin::Audio>> cache;
        const std::lock_guard<std::mutex> lock (mutex);

        const auto key = file.getFullPathName();
        const auto stamp = file.getLastModificationTime();

        for (auto it = cache.begin(); it != cache.end();)
            it = it->second.expired() ? cache.erase (it) : std::next (it);

        if (auto it = cache.find (key); it != cache.end())
            if (auto existing = it->second.lock(); existing != nullptr && existing->stamp == stamp)
                return existing;

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

        if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        {
            error = "Not an audio file this can read: " + file.getFileName();
            return {};
        }

        // A breakbeat is seconds long; anything past ten minutes is not one,
        // and reading it whole would be a lot of memory for a mistake.
        if (reader->lengthInSamples > (juce::int64) (reader->sampleRate * 600.0))
        {
            error = "Too long for a loop: " + file.getFileName();
            return {};
        }

        auto loaded = std::make_shared<BreakPlugin::Audio>();
        loaded->file = file;
        loaded->stamp = stamp;
        loaded->sampleRate = reader->sampleRate;

        const int numFrames = (int) reader->lengthInSamples;
        loaded->buffer.setSize (2, numFrames);
        reader->read (&loaded->buffer, 0, numFrames, 0, true, true);

        // A mono file reads into the left channel only.
        if (reader->numChannels == 1)
            loaded->buffer.copyFrom (1, 0, loaded->buffer, 0, 0, numFrames);

        cache[key] = loaded;
        return loaded;
    }
}

std::shared_ptr<const kernels::breakslicer::Audio> readBreakFile (const juce::File& file)
{
    if (file == juce::File() || ! file.existsAsFile())
        return nullptr;
    juce::String error;
    return loadAudio (file, error);
}

juce::String setBreakSource (kernels::breakslicer::BreakSlicer::Shared& shared, const juce::File& file,
                             const std::vector<double>& sliceStarts, double repitchLoopBeats, double songBpm)
{
    JUCE_ASSERT_MESSAGE_THREAD

    using Audio = kernels::breakslicer::Audio;
    const auto current = shared.program.get();
    const std::shared_ptr<const Audio> audio = current != nullptr ? current->audio : nullptr;

    std::shared_ptr<const Audio> newAudio;
    juce::String loadError;

    if (file == juce::File())
        loadError = {};
    else if (! file.existsAsFile())
        loadError = "File not found: " + file.getFileName();
    else if (audio != nullptr && audio->file == file && audio->stamp == file.getLastModificationTime())
        newAudio = audio;
    else
        newAudio = loadAudio (file, loadError);

    auto next = std::make_shared<kernels::breakslicer::Program>();
    next->audio = newAudio;
    next->rate = 1.0;

    // The loop lasts repitchLoopBeats of the song's beats: its own length
    // over what those beats last at the song's tempo.
    if (newAudio != nullptr && repitchLoopBeats > 0.0 && songBpm > 0.0)
        next->rate = juce::jlimit (0.125, 8.0, newAudio->getLengthSeconds() / (repitchLoopBeats * 60.0 / songBpm));

    if (newAudio != nullptr)
    {
        const double length = newAudio->buffer.getNumSamples();

        for (auto start : sliceStarts)
            next->sliceStartFrames.push_back (juce::jlimit (0.0, length, start * newAudio->sampleRate));
    }

    // Nothing changed, nothing to hand over: the audio thread keeps playing
    // what it has.
    if (current != nullptr && current->audio == next->audio && std::abs (current->rate - next->rate) < 1.0e-12
         && current->sliceStartFrames == next->sliceStartFrames)
        return loadError;

    // A different loop stops what was sounding: the kernel sees the new
    // audio and lets its voices go.
    shared.program.publish (std::move (next));
    return loadError;
}

} // namespace carve::plugins

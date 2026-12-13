#include "SamplerPlugin.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <mutex>
#include <map>

#include <juce_audio_formats/juce_audio_formats.h>

namespace carve::plugins
{

#ifdef CARVE_RUST_WAVETABLE
// The port reads a SoundView as carve_effects.h's CarveFxSound.
static_assert (offsetof (kernels::sampler::SoundView, left) == offsetof (CarveFxSound, left)
               && offsetof (kernels::sampler::SoundView, right) == offsetof (CarveFxSound, right)
               && offsetof (kernels::sampler::SoundView, audio) == offsetof (CarveFxSound, audio)
               && offsetof (kernels::sampler::SoundView, sampleRate) == offsetof (CarveFxSound, sample_rate)
               && offsetof (kernels::sampler::SoundView, frames) == offsetof (CarveFxSound, frames)
               && offsetof (kernels::sampler::SoundView, start) == offsetof (CarveFxSound, start)
               && offsetof (kernels::sampler::SoundView, length) == offsetof (CarveFxSound, length)
               && offsetof (kernels::sampler::SoundView, rootNote) == offsetof (CarveFxSound, root_note)
               && offsetof (kernels::sampler::SoundView, minNote) == offsetof (CarveFxSound, min_note)
               && offsetof (kernels::sampler::SoundView, maxNote) == offsetof (CarveFxSound, max_note)
               && offsetof (kernels::sampler::SoundView, gainDb) == offsetof (CarveFxSound, gain_db)
               && offsetof (kernels::sampler::SoundView, pan) == offsetof (CarveFxSound, pan)
               && sizeof (kernels::sampler::SoundView) == sizeof (CarveFxSound));
#endif

namespace
{
    using kernels::sampler::AudioData;
    using kernels::sampler::Sound;
    using kernels::sampler::SoundSet;

    // Files read, by path, kept while some sampler still plays them: a resync
    // that points a sound at the file it had, or a second kit with the same
    // samples, reads nothing again. A file changed on disk is read afresh.
    struct CachedFile
    {
        std::weak_ptr<const AudioData> audio;
        juce::Time modified;
        juce::int64 size = 0;
    };

    std::shared_ptr<const AudioData> readFile (const juce::File& file)
    {
        // A preview's instruments read their sounds on its worker
        // (sync::CorePreview) while the sync reads on the message thread.
        // The mutex before the cache, so it is destroyed after it at exit.
        static std::mutex mutex;
        const std::lock_guard<std::mutex> lock (mutex);
        static std::map<juce::String, CachedFile> cache;

        const auto path = file.getFullPathName();
        const auto modified = file.getLastModificationTime();
        const auto size = file.getSize();

        if (auto found = cache.find (path); found != cache.end())
            if (auto audio = found->second.audio.lock(); audio != nullptr
                 && found->second.modified == modified && found->second.size == size)
                return audio;

        static juce::AudioFormatManager formats;
        if (formats.getNumKnownFormats() == 0)
            formats.registerBasicFormats();

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
            return nullptr;

        auto audio = std::make_shared<AudioData>();
        const auto length = (int) std::min<juce::int64> (reader->lengthInSamples, std::numeric_limits<int>::max() / 2);
        const auto channels = (int) juce::jlimit (1u, 2u, reader->numChannels);
        audio->buffer.setSize (channels, length);
        reader->read (&audio->buffer, 0, length, 0, true, channels > 1);
        audio->sampleRate = reader->sampleRate;

        // Entries whose audio nobody holds any more go as new ones come.
        for (auto it = cache.begin(); it != cache.end();)
            it = it->second.audio.expired() ? cache.erase (it) : std::next (it);

        cache[path] = { audio, modified, size };
        return audio;
    }

    // What a spec list was last handed over as, so an unchanged one is not
    // read and published again on every resync.
    juce::String describe (const std::vector<SamplerSoundSpec>& specs)
    {
        juce::String text;
        for (const auto& s : specs)
            text << s.file.getFullPathName() << '|' << s.file.getLastModificationTime().toMilliseconds() << '|'
                 << s.startSeconds << '|' << s.playedSeconds << '|' << s.rootNote << '|' << s.minNote << '|'
                 << s.maxNote << '|' << s.gainDb << '|' << s.pan << '\n';
        return text;
    }
} // namespace

void setSamplerSounds (kernels::sampler::Sampler::Shared& shared, const std::vector<SamplerSoundSpec>& specs)
{
    const auto description = describe (specs);

    if (shared.source == description && ! description.isEmpty())
        return;

    auto set = std::make_unique<SoundSet>();
    std::vector<kernels::sampler::Sampler::Shared::Summary> summary;

    for (const auto& spec : specs)
    {
        kernels::sampler::Sampler::Shared::Summary row;
        row.path = spec.file.getFullPathName();
        row.rootNote = spec.rootNote;
        row.minNote = spec.minNote;
        row.maxNote = spec.maxNote;

        if (auto audio = spec.file.existsAsFile() ? readFile (spec.file) : nullptr)
        {
            const auto total = audio->buffer.getNumSamples();
            const auto start = juce::jlimit (0, total, juce::roundToInt (spec.startSeconds * audio->sampleRate));
            const auto length = spec.playedSeconds > 0.0
                                    ? juce::jlimit (0, total - start, juce::roundToInt (spec.playedSeconds * audio->sampleRate))
                                    : total - start;

            Sound sound;
            sound.audio = audio;
            sound.start = start;
            sound.length = length;
            sound.rootNote = spec.rootNote;
            sound.minNote = spec.minNote;
            sound.maxNote = spec.maxNote;
            sound.gainDb = spec.gainDb;
            sound.pan = spec.pan;
            set->push_back (sound);

            row.loaded = true;
            row.seconds = length / audio->sampleRate;
        }

        summary.push_back (row);
    }

    shared.publish (std::move (set));
    shared.summary = std::move (summary);
    shared.source = description;
}


} // namespace carve::plugins

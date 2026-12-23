#include "SfzPlugin.h"

#include <map>
#include <mutex>

#include "SamplerPlugin.h"

#include <carve_effects.h>

namespace carve::plugins
{

// The player and its port read the same bytes (kernels::sfz::RegionView).
static_assert (sizeof (kernels::sfz::RegionView) == sizeof (CarveFxSfzRegion)
               && alignof (kernels::sfz::RegionView) == alignof (CarveFxSfzRegion));
static_assert (offsetof (kernels::sfz::RegionView, offset) == offsetof (CarveFxSfzRegion, offset)
               && offsetof (kernels::sfz::RegionView, numControllers) == offsetof (CarveFxSfzRegion, num_controllers));
static_assert (sizeof (kernels::sfz::ControllerView) == sizeof (CarveFxSfzController));
static_assert (offsetof (kernels::sfz::RegionView, numModulations) == offsetof (CarveFxSfzRegion, num_modulations));
static_assert (sizeof (kernels::sfz::ModulationView) == sizeof (CarveFxSfzModulation));
static_assert (offsetof (kernels::sfz::SourceView, initialSwitch) == offsetof (CarveFxSfz, initial_switch)
               && offsetof (kernels::sfz::SourceView, numCurves) == offsetof (CarveFxSfz, num_curves));

namespace
{
    // The most an .sfz and its #includes may be: a text file of regions, so
    // anything larger is not one.
    constexpr juce::int64 maxTextBytes = 16 * 1024 * 1024;

    std::optional<juce::String> readText (const juce::File& file)
    {
        if (! file.existsAsFile() || file.getSize() > maxTextBytes)
            return std::nullopt;

        return file.loadFileAsString();
    }

    // The key a load is cached under: the file and when it was last written.
    juce::String describe (const juce::File& file)
    {
        return file.getFullPathName() + "|" + juce::String (file.getLastModificationTime().toMilliseconds());
    }

    std::shared_ptr<const SfzLoad> read (const juce::File& file)
    {
        auto load = std::make_shared<SfzLoad>();
        load->file = file;

        const auto text = readText (file);
        if (! text.has_value())
        {
            load->error = "Not an SFZ file this can read: " + file.getFileName();
            return load;
        }

        const auto folder = file.getParentDirectory();
        auto instrument = std::make_shared<kernels::sfz::Instrument> (kernels::sfz::parse (*text, [&folder] (const juce::String& path)
        {
            return readText (folder.getChildFile (path));
        }));

        // Each sample once, then handed to every region that names it.
        std::map<juce::String, std::shared_ptr<const kernels::sampler::AudioData>> decoded;
        for (const auto& path : instrument->samplePaths())
        {
            auto audio = readSamplerFile (folder.getChildFile (path));
            if (audio == nullptr)
                load->missing.add (path);
            decoded[path] = std::move (audio);
        }

        for (const auto& region : instrument->regions)
            load->audio.push_back (decoded[region.sample]);

        if (instrument->regions.empty())
            load->error = "No regions to play in " + file.getFileName();

        load->instrument = std::move (instrument);
        return load;
    }
} // namespace

std::shared_ptr<const SfzLoad> loadSfz (const juce::File& file)
{
    // A render's worker may read while the message thread does.
    static std::mutex mutex;
    const std::lock_guard<std::mutex> lock (mutex);
    static std::map<juce::String, std::weak_ptr<const SfzLoad>> cache;

    for (auto it = cache.begin(); it != cache.end();)
        it = it->second.expired() ? cache.erase (it) : std::next (it);

    const auto key = describe (file);
    if (const auto found = cache.find (key); found != cache.end())
        if (auto existing = found->second.lock())
            return existing;

    auto load = read (file);
    cache[key] = load;
    return load;
}

std::shared_ptr<const kernels::sfz::Source> makeSfzSource (const std::shared_ptr<const SfzLoad>& load, std::uint64_t serial)
{
    auto source = std::make_shared<kernels::sfz::Source>();
    source->serial = serial;

    if (load != nullptr && load->instrument != nullptr)
    {
        source->owner = load;
        source->instrument = load->instrument;
        source->audio = load->audio;
        source->index();
    }

    return source;
}

juce::String setSfzSource (kernels::sfz::SfzKernel::Shared& shared, const juce::File& file)
{
    const auto description = file == juce::File() ? juce::String() : describe (file);
    const auto current = shared.source.get();

    if (current != nullptr && shared.madeFrom == description)
        return shared.report;

    std::shared_ptr<const SfzLoad> load;
    juce::String report;

    if (file != juce::File())
    {
        if (! file.existsAsFile())
            report = "File not found: " + file.getFileName();
        else
        {
            load = loadSfz (file);
            report = load->error;
            if (report.isEmpty() && ! load->missing.isEmpty())
                report = juce::String (load->missing.size()) + " samples not found, first: " + load->missing[0];
        }
    }

    shared.madeFrom = description;
    shared.report = report;
    shared.source.publish (makeSfzSource (load, (current != nullptr ? current->serial : 0) + 1));
    return report;
}

} // namespace carve::plugins

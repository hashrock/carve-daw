#include "SongPlugins.h"

#include "InstrumentTypes.h"
#include "plugins/HostedInstance.h"
#include "plugins/LiveShared.h"
#include "plugins/UtauSinger.h"

namespace carve::sync
{

void forEachEffect (const model::Song& song, const std::function<void (model::Effect)>& visit)
{
    // EFFECTS lie at most this deep (SONG / MASTER / MASTERING / EFFECTS);
    // a pattern's notes, far more of them, lie deeper and are not looked at.
    std::function<void (const juce::ValueTree&, int)> walk = [&] (const juce::ValueTree& node, int depth)
    {
        for (const auto& child : node)
        {
            if (child.hasType (model::ids::EFFECTS))
            {
                for (const auto& effect : child)
                    if (effect.hasType (model::ids::EFFECT))
                        visit (model::Effect (effect));
            }
            else if (depth < 3)
            {
                walk (child, depth + 1);
            }
        }
    };
    walk (song.state, 0);
}

void storeHostedPluginStates (const model::Song& song)
{
    using plugins::LiveShared;
    auto chunkOf = [] (const juce::String& key)
    {
        auto hosted = LiveShared::findObject<plugins::HostedInstance> (key);
        return hosted != nullptr && hosted->isLoaded() ? hosted->saveState() : juce::String();
    };

    forEachEffect (song, [&] (model::Effect effect)
    {
        // Only an external effect has an instance kept for it.
        if (const auto chunk = chunkOf (LiveShared::effectKey (effect.getId())); chunk.isNotEmpty())
            effect.setPluginState (chunk, nullptr);
    });

    for (auto generator : song.getGenerators())
        if (generator.isPlugin())
            if (const auto chunk = chunkOf (LiveShared::instrumentKey (generator.getId())); chunk.isNotEmpty())
                generator.setPluginState (chunk, nullptr);
}

void dropStaleInstrumentStates (const model::Song& song)
{
    for (auto generator : song.getGenerators())
    {
        if (generator.getNumInternalStates() == 0)
            continue;

        // A type that keeps none (an external plugin, a sampler) keeps none of
        // them: replaceInstrument would have taken them all, so they can only
        // be left over from a file written before it did.
        const char* typeName = generator.keepsPluginState() ? sync::findInstrumentPluginType (generator.getType())
                                                            : nullptr;
        generator.dropInternalStatesOtherThan (typeName != nullptr ? juce::String (typeName) : juce::String(),
                                               nullptr);
    }
}

namespace
{
    // The UTAU singers the sync keeps for the song's generators.
    template <typename Visit>
    void forEachSinger (const model::Song& song, Visit&& visit)
    {
        for (const auto& generator : song.getGenerators())
            if (findNoteContent (generator.getType()) == NoteContent::voicebankTriggers)
                if (auto singer = plugins::LiveShared::findObject<plugins::UtauSinger> (
                        plugins::LiveShared::instrumentKey (generator.getId())))
                    visit (*singer);
    }
}

int countPendingVoiceNotes (const model::Song& song)
{
    int pending = 0;
    forEachSinger (song, [&] (plugins::UtauSinger& singer) { pending += singer.getNumPending(); });
    return pending;
}

bool waitForVoiceRenders (const model::Song& song, int timeoutMs)
{
    bool allDone = true;
    forEachSinger (song, [&] (plugins::UtauSinger& singer) { allDone = singer.waitForRenders (timeoutMs) && allDone; });
    return allDone;
}

std::vector<plugins::SamplerSoundSpec> samplerSoundsOf (const model::Generator& generator)
{
    std::vector<plugins::SamplerSoundSpec> specs;
    for (const auto& sound : generator.getSounds())
    {
        plugins::SamplerSoundSpec spec;
        spec.file = sound.getFile();
        spec.startSeconds = sound.getStartSeconds();
        spec.playedSeconds = sound.getPlayedSeconds();
        spec.rootNote = sound.getRootNote();
        spec.minNote = sound.getMinNote();
        spec.maxNote = sound.getMaxNote();
        spec.gainDb = sound.getGainDb();
        spec.pan = sound.getPan();
        specs.push_back (spec);
    }
    return specs;
}

} // namespace carve::sync

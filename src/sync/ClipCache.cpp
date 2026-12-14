#include "ClipCache.h"

#include <algorithm>
#include <atomic>

namespace carve::sync
{

namespace
{
    std::atomic<std::uint64_t> caches { 0 };
}

ClipCache::ClipCache()
    : serial (++caches)
{
}

ClipCache::~ClipCache()
{
    watched.removeListener (this);
}

const std::vector<CoreClip>* ClipCache::find (const model::Song& song, const model::Generator& generator,
                                              const Listening& listening) const
{
    if (! watched.isValid() || song.state != watched)
        return nullptr;
    const auto found = entries.find (generator.getId());
    if (found == entries.end())
        return nullptr;
    const auto& entry = found->second;
    if (entry.node != generator.state || entry.epoch != epoch || entry.version != versionOf (generator.getId())
        || ! (entry.listening == listening))
        return nullptr;
    return &entry.clips;
}

void ClipCache::watch (const model::Song& song)
{
    if (song.state == watched)
        return;
    watched.removeListener (this);
    clear();
    watched = song.state;
    watched.addListener (this);
}

void ClipCache::keep (const model::Song& song, const model::Generator& generator, const Listening& listening,
                      const std::vector<CoreClip>& clips)
{
    jassert (song.state == watched);
    if (song.state == watched)
        entries[generator.getId()] = { generator.state, epoch, versionOf (generator.getId()), listening, clips };
}

std::optional<juce::String> ClipCache::passKey (const model::Song& song, const model::Generator& generator) const
{
    if (! watched.isValid() || song.state != watched)
        return std::nullopt;
    auto& node = nodes[generator.getId()];
    if (node.first != generator.state)
        node = { generator.state, ++nodeSerial };
    return "cache " + juce::String ((juce::int64) serial) + ":" + juce::String ((juce::int64) epoch) + ":"
           + juce::String ((juce::int64) versionOf (generator.getId())) + ":" + juce::String ((juce::int64) node.second);
}

void ClipCache::clear()
{
    entries.clear();
    versions.clear();
    nodes.clear();
    ++epoch;
}

std::uint64_t ClipCache::versionOf (const juce::String& generatorId) const
{
    const auto found = versions.find (generatorId);
    return found != versions.end() ? found->second : 0;
}

// Sorts a change by where it lands in the song's tree (see the header). The
// changed node is `node`, or, for a child just removed (and so no longer
// below `node`), `removedChild` below `node`; `property` for a property's
// change.
void ClipCache::touched (const juce::ValueTree& node, const juce::ValueTree* removedChild, const juce::Identifier* property)
{
    // From the song down to the changed node.
    std::vector<juce::ValueTree> path;
    if (removedChild != nullptr)
        path.push_back (*removedChild);
    for (auto t = node; t.isValid(); t = t.getParent())
        path.push_back (t);
    std::reverse (path.begin(), path.end());

    auto everything = [this] { ++epoch; };
    auto generator = [this] (const juce::String& id) { versions[id] = ++nextVersion; };

    if (path.size() < 2 || path.front() != watched)
        return everything();

    const auto& top = path[1];
    if (top.hasType (model::ids::GROUPS) || top.hasType (model::ids::RETURNS) || top.hasType (model::ids::MASTER)
        || top.hasType (model::ids::MASTERING))
        return;

    if (top.hasType (model::ids::GENERATORS))
    {
        if (path.size() < 3)
            return everything();
        const auto& owner = path[2];
        const bool onOwner = path.size() == 3;
        if (onOwner && property != nullptr)
        {
            if (*property == model::ids::id)
                return everything();
            for (const auto& mixer : { model::ids::volumeDb, model::ids::pan, model::ids::mute, model::ids::solo, model::ids::groupId })
                if (*property == mixer)
                    return;
        }
        if (! onOwner)
            for (const auto& unread : { model::ids::AUTOMATION, model::ids::MODIFIERS, model::ids::SENDS, model::ids::EFFECTS })
                if (path[3].hasType (unread))
                    return;
        return generator (owner[model::ids::id].toString());
    }

    if (top.hasType (model::ids::PLAYLIST))
    {
        if (path.size() < 3)
            return everything();
        const auto& placement = path[2];
        if (placement.hasType (model::ids::AUDIOCLIP) || placement.hasType (model::ids::VISUALCLIP))
            return;
        // Moved from one generator to another: the one it left is not known.
        if (path.size() == 3 && property != nullptr && *property == model::ids::generatorId)
            return everything();
        return generator (placement[model::ids::generatorId].toString());
    }

    everything();
}

void ClipCache::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    touched (tree, nullptr, &property);
}

void ClipCache::valueTreeChildAdded (juce::ValueTree&, juce::ValueTree& child)
{
    touched (child, nullptr, nullptr);
}

void ClipCache::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int)
{
    touched (parent, &child, nullptr);
}

void ClipCache::valueTreeChildOrderChanged (juce::ValueTree& parent, int, int)
{
    touched (parent, nullptr, nullptr);
}

void ClipCache::valueTreeParentChanged (juce::ValueTree&)
{
    ++epoch;
}

void ClipCache::valueTreeRedirected (juce::ValueTree&)
{
    ++epoch;
}

} // namespace carve::sync

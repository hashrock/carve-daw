#pragma once

#include <algorithm>
#include <memory>
#include <mutex>
#include <typeinfo>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// The Shared (kernels::SharedType) of each of Carve's plugins the app is
// playing and editing, found by the plugin's PLUGIN tree rather than by the
// object that made it. What the windows read (meters, a keyboard, a string's
// motion) and what the sync hands a plugin (a singer's prepared notes, a
// break's audio, the ducker's trigger times) live here, so carve-core can play
// a plugin from the same Shared with only its tree in hand (CorePlugin.h):
// nothing of tracktion's te::Plugin is needed to reach it.
//
// KernelPlugin registers its own at construction and the entry goes when the
// last owner lets go. Lookups and registration are cheap and locked, but only
// the message thread does either.
class LiveShared
{
public:
    template <kernels::PluginKernel K>
    static void add (const juce::ValueTree& state, const std::shared_ptr<kernels::SharedType<K>>& shared)
    {
        if (shared == nullptr)
            return;

        const std::lock_guard<std::mutex> lock (mutex());
        auto& all = entries();
        std::erase_if (all, [] (const Entry& e) { return e.shared.expired(); });
        all.push_back ({ state, shared, &typeid (kernels::SharedType<K>) });
    }

    // The Shared registered for `state` (the latest, should a tree have been
    // given to two plugins in turn), or null: none, or one of another type.
    template <kernels::PluginKernel K>
    static std::shared_ptr<kernels::SharedType<K>> find (const juce::ValueTree& state)
    {
        const std::lock_guard<std::mutex> lock (mutex());
        auto& all = entries();
        for (auto it = all.rbegin(); it != all.rend(); ++it)
            if (it->state == state && *it->type == typeid (kernels::SharedType<K>))
                if (auto alive = it->shared.lock())
                    return std::static_pointer_cast<kernels::SharedType<K>> (alive);
        return nullptr;
    }

private:
    struct Entry
    {
        juce::ValueTree state;
        std::weak_ptr<void> shared;
        const std::type_info* type;
    };

    static std::vector<Entry>& entries()
    {
        static std::vector<Entry> all;
        return all;
    }

    static std::mutex& mutex()
    {
        static std::mutex m;
        return m;
    }
};

} // namespace carve::plugins

#pragma once

#include <algorithm>
#include <memory>
#include <mutex>
#include <set>
#include <typeinfo>
#include <vector>

#include <juce_events/juce_events.h>

#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// What each plugin of the song shares at run time, by the plugin's id in the
// song model rather than by any object that plays it:
//
//   - the Shared (kernels::SharedType) of each of Carve's plugins: what the
//     windows read (meters, a keyboard, a string's motion) and what the sync
//     hands a plugin (a break's audio, the ducker's trigger times);
//   - other objects by their type: what prepares a singer's notes
//     (UtauSinger, VocalModelSinger), the instance hosting an external
//     plugin (HostedInstance).
//
// The id is the model's (instrumentKey, effectKey): a generator's or an
// effect's, which an undo puts back as it was and a copy of the song (an
// analysis, an export) keeps. So carve-core plays a plugin with nothing but
// the song in hand, from what the windows and the sync see, and needs no
// te::Plugin to reach it.
//
// The registry owns what is in it; the sync decides for how long. It makes an
// entry as it makes a plugin (obtain, under ScopedCreation, so the tracktion
// shell plays from that same Shared), and drops those its song no longer has
// (forget). Whatever plays a plugin holds a reference of its own while it
// plays. Lookups from any thread; changes from the message thread.
class LiveShared
{
public:
    static juce::String instrumentKey (const juce::String& generatorId)  { return "inst:" + generatorId; }
    static juce::String effectKey (const juce::String& effectId)         { return "fx:" + effectId; }

    // What a drum kit's pads read of the notes its instrument is handed
    // (NoteMonitorKernel): a key of its own, since the instrument's Shared
    // is the sampler's.
    static juce::String monitorKey (const juce::String& generatorId)     { return "mon:" + generatorId; }

    // The Shared of `key`'s plugin, made now if it has none (or one of
    // another type: the generator's instrument was changed).
    template <kernels::PluginKernel K>
    static std::shared_ptr<kernels::SharedType<K>> obtain (const juce::String& key)
    {
        using Shared = kernels::SharedType<K>;
        const std::lock_guard<std::mutex> lock (mutex());
        if (auto found = findLocked (key, typeid (Shared)))
            return std::static_pointer_cast<Shared> (found);

        auto made = std::make_shared<Shared>();
        replaceLocked (key, made, typeid (Shared), true);
        return made;
    }

    // Puts `shared` in as `key`'s: a plugin made outside the sync's
    // ScopedCreation (an Edit restored, a test) that the sync binds later.
    template <kernels::PluginKernel K>
    static void add (const juce::String& key, const std::shared_ptr<kernels::SharedType<K>>& shared)
    {
        if (key.isEmpty() || shared == nullptr)
            return;
        const std::lock_guard<std::mutex> lock (mutex());
        replaceLocked (key, shared, typeid (kernels::SharedType<K>), true);
    }

    // `key`'s Shared, or null: none, or one of another type.
    template <kernels::PluginKernel K>
    static std::shared_ptr<kernels::SharedType<K>> find (const juce::String& key)
    {
        const std::lock_guard<std::mutex> lock (mutex());
        return std::static_pointer_cast<kernels::SharedType<K>> (findLocked (key, typeid (kernels::SharedType<K>)));
    }

    // Any other object of `key`'s plugin, by its type: one per type.
    template <typename T>
    static void addObject (const juce::String& key, const std::shared_ptr<T>& object)
    {
        if (key.isEmpty() || object == nullptr)
            return;
        const std::lock_guard<std::mutex> lock (mutex());
        replaceLocked (key, object, typeid (T), false);
    }

    template <typename T>
    static std::shared_ptr<T> findObject (const juce::String& key)
    {
        const std::lock_guard<std::mutex> lock (mutex());
        return std::static_pointer_cast<T> (findLocked (key, typeid (T)));
    }

    template <typename T>
    static void removeObject (const juce::String& key)
    {
        const std::lock_guard<std::mutex> lock (mutex());
        std::erase_if (entries(), [&] (const Entry& e) { return e.key == key && *e.type == typeid (T); });
    }

    // Drops everything of the plugins `keys` name: ones a song no longer has.
    static void forget (const std::set<juce::String>& keys)
    {
        if (keys.empty())
            return;
        const std::lock_guard<std::mutex> lock (mutex());
        std::erase_if (entries(), [&] (const Entry& e) { return keys.count (e.key) > 0; });
    }

    static size_t size()
    {
        const std::lock_guard<std::mutex> lock (mutex());
        return entries().size();
    }

    // While one is alive on this thread, a Carve plugin's tracktion shell
    // made on it plays from `key`'s Shared (creatingFor): the sync puts one
    // around each plugin it makes.
    class ScopedCreation
    {
    public:
        explicit ScopedCreation (juce::String key) : previous (current())  { current() = std::move (key); }
        ~ScopedCreation()  { current() = previous; }

        static juce::String creatingFor()  { return current(); }

    private:
        static juce::String& current()
        {
            thread_local juce::String key;
            return key;
        }

        juce::String previous;

        JUCE_DECLARE_NON_COPYABLE (ScopedCreation)
    };

private:
    struct Entry
    {
        juce::String key;
        std::shared_ptr<void> object;
        const std::type_info* type;
        bool isShared;   // a kernel's Shared: one per key, of whichever type
    };

    static std::shared_ptr<void> findLocked (const juce::String& key, const std::type_info& type)
    {
        for (const auto& e : entries())
            if (e.key == key && *e.type == type)
                return e.object;
        return nullptr;
    }

    static void replaceLocked (const juce::String& key, std::shared_ptr<void> object, const std::type_info& type, bool isShared)
    {
        auto& all = entries();
        std::erase_if (all, [&] (const Entry& e) { return e.key == key && (*e.type == type || (isShared && e.isShared)); });
        all.push_back ({ key, std::move (object), &type, isShared });
    }

    // Let go of with JUCE's shutdown (DeletedAtShutdown), before the statics
    // what is kept here may still use (a thread pool, a plugin format) go.
    struct Store : juce::DeletedAtShutdown
    {
        ~Store() override  { instance() = nullptr; }
        std::vector<Entry> all;
        static Store*& instance()
        {
            static Store* store = nullptr;
            return store;
        }
    };

    static std::vector<Entry>& entries()
    {
        auto*& store = Store::instance();
        if (store == nullptr)
            store = new Store();
        return store->all;
    }

    static std::mutex& mutex()
    {
        static std::mutex m;
        return m;
    }
};

// What loading a plugin's file last said (a SoundFont, a break's loop): kept
// under the plugin's model id by whatever loads it, for the window to show.
// Message thread only.
struct LoadReport
{
    juce::String error;   // empty: loaded, or nothing to load

    // The report kept for `key`, made and kept now if there is none (and a
    // report of the loader's own for no key).
    static std::shared_ptr<LoadReport> obtain (const juce::String& key)
    {
        if (key.isEmpty())
            return std::make_shared<LoadReport>();

        if (auto found = LiveShared::findObject<LoadReport> (key))
            return found;

        auto made = std::make_shared<LoadReport>();
        LiveShared::addObject (key, made);
        return made;
    }
};

} // namespace carve::plugins

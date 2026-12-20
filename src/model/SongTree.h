#pragma once

// What the .cpp files of the song model share for walking and building the
// tree: ids for new nodes, finding or making a child, and the typed child
// accessors every wrapper's getters are written with. Only for the model's
// own sources (SongModel.cpp and the files split from it); nothing outside
// src/model should need to reach into the tree this way.

#include <vector>

#include <juce_data_structures/juce_data_structures.h>

namespace carve::model::songtree
{
    // A plugin's state tree is named "PLUGIN", as tracktion named it; spelled
    // out here because the model layer cannot see plugins/PluginIds.h.
    inline const juce::Identifier te_pluginStateType ("PLUGIN");

    inline juce::String newId()  { return juce::Uuid().toString(); }

    inline juce::ValueTree getOrCreateChild (juce::ValueTree parent, const juce::Identifier& type)
    {
        auto child = parent.getChildWithName (type);
        if (! child.isValid())
        {
            child = juce::ValueTree (type);
            parent.appendChild (child, nullptr);
        }
        return child;
    }

    template <typename Wrapper>
    std::vector<Wrapper> collectChildren (const juce::ValueTree& parent, const juce::Identifier& type)
    {
        std::vector<Wrapper> result;
        for (const auto& child : parent)
            if (child.hasType (type))
                result.push_back (Wrapper (child));
        return result;
    }

    // The counted-and-indexed half of collectChildren, for the accessors that
    // walk a node without building a vector. Both filter by type on purpose:
    // several of these nodes already hold more than one kind of child (a
    // playlist holds CLIP and AUDIOCLIP), and the ones that do not are only
    // one feature away from it -- an automation lane under a PATTERN would
    // otherwise be counted as a note.
    inline int countChildren (const juce::ValueTree& parent, const juce::Identifier& type)
    {
        int count = 0;
        for (const auto& child : parent)
            if (child.hasType (type))
                ++count;
        return count;
    }

    // An invalid tree for an index past the end, which the wrappers turn into
    // an object whose getters all return their default -- the same thing
    // ValueTree::getChild does, rather than a new way to fail.
    inline juce::ValueTree getChildOfType (const juce::ValueTree& parent, const juce::Identifier& type, int index)
    {
        if (index >= 0)
            for (const auto& child : parent)
                if (child.hasType (type) && index-- == 0)
                    return child;

        return {};
    }
} // namespace carve::model::songtree

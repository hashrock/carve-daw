#pragma once

#include <algorithm>
#include <vector>

#include <juce_core/juce_core.h>

namespace carve::app::browserplaces
{

// A row of the browser's top pane: one of the app's own places, or a folder
// the user made a favourite.
//
// The app's own places are where the app itself puts things -- the factory
// content inside the bundle, the Sound Library's packs, and on the iPad the
// Documents folder the Files app shows as the app's -- and they move with
// every install (see relocateIntoThisInstall), so they are found afresh
// each run rather than stored. They are always there and cannot be removed:
// the user did not add them, and a place the app writes to that the browser
// can lose is one nobody finds again.
struct Place
{
    juce::File folder;
    juce::String name;      // shown instead of the folder's own name; empty to show that
    bool builtIn = false;

    juce::String getDisplayName() const
    {
        return name.isNotEmpty() ? name : folder.getFileName();
    }

    bool operator== (const Place&) const = default;
};

inline bool isBuiltIn (const std::vector<Place>& builtIns, const juce::File& folder)
{
    return std::any_of (builtIns.begin(), builtIns.end(),
                        [&] (const Place& place) { return place.folder == folder; });
}

// The pane's rows: the app's places first, in their order, then the
// favourites in the user's.
//
// A place whose folder is not there is left out -- a build run from a
// half-made tree has no factory content, and a row that goes nowhere is
// worse than none. A favourite that is not there stays, since a drive
// that is unplugged today is back tomorrow. A favourite that is also one
// of the places (made one before the app had places, or the same folder
// twice) shows once, as the place.
inline std::vector<Place> rows (const std::vector<Place>& builtIns, const std::vector<juce::File>& favourites)
{
    std::vector<Place> result;

    for (const auto& place : builtIns)
        if (place.folder.isDirectory() && ! isBuiltIn (result, place.folder))
            result.push_back ({ place.folder, place.name, true });

    for (const auto& folder : favourites)
    {
        const bool shown = std::any_of (result.begin(), result.end(),
                                        [&] (const Place& row) { return row.folder == folder; });

        if (folder != juce::File() && ! shown)
            result.push_back ({ folder, {}, false });
    }

    return result;
}

} // namespace carve::app::browserplaces

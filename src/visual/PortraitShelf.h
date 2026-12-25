#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <set>

#include "Portrait.h"

namespace carve::visual
{

// The characters that are ready to be drawn, by the key a clip names each by
// (model::VisualLook::Portrait): what the pictures' MediaCache is to a file.
// The app puts them here once it has read them (app::Portraits); a scene takes
// what it needs as it is built. Any thread.
class PortraitShelf
{
public:
    // Null for one that is not there: not read yet, or not on this device.
    // `height` is how tall it will be seen; what is given may be a little
    // taller, or as tall as it was drawn.
    std::shared_ptr<const PortraitPicture> get (const juce::String& key, int height);

    void put (const juce::String& key, std::shared_ptr<const PortraitPicture>);
    void remove (const juce::String& key);

    // The ones this device has, read or not.
    void setKnown (std::set<juce::String> keys);
    bool isKnown (const juce::String& key) const;

private:
    struct Entry
    {
        std::shared_ptr<const PortraitPicture> whole;
        std::map<int, std::shared_ptr<const PortraitPicture>> smaller;   // by height
    };

    mutable std::mutex lock;
    std::map<juce::String, Entry> entries;
    std::set<juce::String> known;
};

PortraitShelf& getSharedPortraitShelf();

} // namespace carve::visual

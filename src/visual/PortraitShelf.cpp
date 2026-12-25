#include "PortraitShelf.h"

namespace carve::visual
{

std::shared_ptr<const PortraitPicture> PortraitShelf::get (const juce::String& key, int height)
{
    const std::scoped_lock held (lock);
    const auto found = entries.find (key);

    if (found == entries.end())
        return {};

    // Shrinking one takes long enough to be felt, so a size being dragged
    // stops at every so many pixels only.
    constexpr int step = 32;
    const auto wanted = (juce::jmax (1, height) + step - 1) / step * step;
    auto& [whole, smaller] = found->second;

    if (wanted >= whole->getHeight())
        return whole;

    if (const auto made = smaller.find (wanted); made != smaller.end())
        return made->second;

    if (smaller.size() > 6)
        smaller.clear();

    return smaller[wanted] = std::make_shared<const PortraitPicture> (whole->shrunkTo (wanted));
}

void PortraitShelf::put (const juce::String& key, std::shared_ptr<const PortraitPicture> picture)
{
    const std::scoped_lock held (lock);
    entries[key] = { std::move (picture), {} };
}

void PortraitShelf::remove (const juce::String& key)
{
    const std::scoped_lock held (lock);
    entries.erase (key);
}

void PortraitShelf::setKnown (std::set<juce::String> keys)
{
    const std::scoped_lock held (lock);
    known = std::move (keys);
}

bool PortraitShelf::isKnown (const juce::String& key) const
{
    const std::scoped_lock held (lock);
    return known.contains (key);
}

PortraitShelf& getSharedPortraitShelf()
{
    static PortraitShelf shelf;
    return shelf;
}

} // namespace carve::visual

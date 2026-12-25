#include "MediaCache.h"

#include <numeric>

#include "Flipbook.h"
#include "GifDecoder.h"

namespace carve::visual
{

double Media::getTotalSeconds() const
{
    return std::accumulate (delaysSeconds.begin(), delaysSeconds.end(), 0.0);
}

bool MediaCache::isSupported (const juce::File& file)
{
    return file.hasFileExtension ("png;jpg;jpeg;gif");
}

std::shared_ptr<const Media> decodeMedia (const juce::File& file, int maxWidth, int maxHeight, MediaCache::Room room)
{
    juce::MemoryBlock data;

    if (! file.existsAsFile() || ! file.loadFileAsData (data))
        return nullptr;

    auto media = std::make_shared<Media>();

    // A flipbook is drawn frame by frame, small, and doubled to fill the
    // video. Its frames come from the drawing it carries, not the GIF's
    // pictures -- the same pixels, without decoding them. Its speed is the
    // clip's unless the clip asks for the file's own, which it has only where
    // one was chosen for it (VisualRenderer plays the rest at a dozen).
    if (Flipbook::isFlipbookData (data.getData(), data.getSize()))
    {
        const auto book = Flipbook::fromGif (data.getData(), data.getSize());

        if (! book)
            return nullptr;

        for (int frame = 0; frame < book->getNumFrames(); ++frame)
            media->frames.push_back (book->render (frame));

        if (const auto rate = book->getFrameRate(); rate && media->isAnimated())
            media->delaysSeconds.assign (media->frames.size(), 1.0 / *rate);

        media->fillsFrame = true;
        return media;
    }

    if (file.hasFileExtension ("gif"))
    {
        auto animation = decodeGif (data.getData(), data.getSize(), maxWidth, maxHeight);
        media->frames = std::move (animation.frames);

        if (media->frames.size() > 1)
            media->delaysSeconds = std::move (animation.delaysSeconds);
    }

    if (media->frames.empty())
    {
        auto image = juce::ImageFileFormat::loadFrom (data.getData(), data.getSize());

        if (! image.isValid())
            return nullptr;

        const auto across = (double) maxWidth / image.getWidth(), down = (double) maxHeight / image.getHeight();

        // A strip that covers the frame is still no longer than two of them.
        const auto scale = room == MediaCache::Room::cover ? std::min (std::max (across, down), 2.0 * std::min (across, down))
                                                           : std::min (across, down);

        if (scale < 1.0)
        {
            image = image.rescaled (juce::jmax (1, juce::roundToInt (image.getWidth() * scale)),
                                    juce::jmax (1, juce::roundToInt (image.getHeight() * scale)),
                                    juce::Graphics::mediumResamplingQuality);
        }

        media->frames.push_back (image);
    }

    return media;
}

std::shared_ptr<const Media> MediaCache::get (const juce::File& file, Room room)
{
    if (file == juce::File())
        return nullptr;

    const auto modified = file.getLastModificationTime();
    const std::pair key (file.getFullPathName(), room);

    {
        const juce::ScopedLock sl (lock);

        if (auto it = entries.find (key); it != entries.end() && it->second.modified == modified)
            return it->second.media;
    }

    // Decoded outside the lock: a big GIF takes a while, and the export
    // thread should not hold up the Video window (or the other way round)
    // for a file the other does not need. Two decoding the same file at once
    // is harmless; the second one in wins.
    auto media = decodeMedia (file, maxWidth, maxHeight, room);

    const juce::ScopedLock sl (lock);
    entries[key] = { modified, media };
    return media;
}

MediaCache& getSharedMediaCache()
{
    static MediaCache cache;
    return cache;
}

void MediaCache::invalidate (const juce::File& file)
{
    const juce::ScopedLock sl (lock);
    entries.erase ({ file.getFullPathName(), Room::inside });
    entries.erase ({ file.getFullPathName(), Room::cover });
}

void MediaCache::retainOnly (const std::vector<juce::File>& files)
{
    const juce::ScopedLock sl (lock);

    for (auto it = entries.begin(); it != entries.end();)
    {
        const bool used = std::any_of (files.begin(), files.end(),
                                       [&] (const juce::File& f) { return f.getFullPathName() == it->first.first; });
        it = used ? std::next (it) : entries.erase (it);
    }
}

} // namespace carve::visual

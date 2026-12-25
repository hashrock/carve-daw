#pragma once

#include <map>
#include <memory>
#include <utility>
#include <vector>

#include <juce_graphics/juce_graphics.h>

namespace carve::visual
{

// A pad's picture, decoded: one frame for a still, every frame for an
// animated GIF. Frames are shrunk to fit the video frame as they are loaded,
// so a pad never holds more pixels than the output can show -- the point
// on an iPad, where sixty-four full-size photos would not fit.
struct Media
{
    std::vector<juce::Image> frames;
    std::vector<double> delaysSeconds;   // per frame; empty for a still, or with none of its own

    // Drawn on a canvas a fraction of the video's size, to fill the frame:
    // a flipbook, which is scaled up whole, pixel for pixel, where a picture
    // is only ever fitted down.
    bool fillsFrame = false;

    bool isAnimated() const  { return frames.size() > 1; }
    double getTotalSeconds() const;
};

// Pictures by file, decoded once and shared by whoever draws them: the
// Video window, the pad thumbnails and an export running on its own thread.
// A file is decoded again when its modification time changes, so a picture
// redrawn in another app shows up on the next frame.
class MediaCache
{
public:
    // Either way up: a picture made for a short video is 1280 tall.
    static constexpr int maxWidth = 1280, maxHeight = 1280;

    // What a still is shrunk to: small enough to be seen whole in the frame,
    // or only so far that it still covers one, either way up.
    enum class Room { inside, cover };

    // Null when the file cannot be read as a picture.
    std::shared_ptr<const Media> get (const juce::File&, Room = Room::inside);

    // Drops whatever no song refers to any more: called with the files the
    // current song's pads use.
    void retainOnly (const std::vector<juce::File>&);

    // Forgets one file, so the next get() reads it again: after a save whose
    // modification time may not have moved (it counts in whole seconds on
    // some file systems, and a flipbook is saved as it is drawn).
    void invalidate (const juce::File&);

    // The file types a pad takes, for file choosers and drops.
    static juce::String getWildcard()  { return "*.png;*.jpg;*.jpeg;*.gif"; }
    static bool isSupported (const juce::File&);

private:
    struct Entry
    {
        juce::Time modified;
        std::shared_ptr<const Media> media;
    };

    juce::CriticalSection lock;
    std::map<std::pair<juce::String, Room>, Entry> entries;
};

std::shared_ptr<const Media> decodeMedia (const juce::File&, int maxWidth, int maxHeight, MediaCache::Room = MediaCache::Room::inside);

// The one cache the app shares between its pad thumbnails, previews, the
// Video window and an export, so a picture is decoded once however many
// places show it.
MediaCache& getSharedMediaCache();

} // namespace carve::visual

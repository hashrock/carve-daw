#pragma once

#include <cstdint>
#include <vector>

#include <juce_graphics/juce_graphics.h>

#include "model/VisualSampler.h"
#include "MediaCache.h"

namespace carve::sync
{
// Only the name, for a pointer: sync/ is a layer above, and what is here is drawn without the engine -- in the tests, the playground
// and an export's own thread.
struct Audition;
}

namespace carve::visual
{

// The video's format: HD at thirty frames a second, whatever the window or
// the device -- 1280x720 across, or 720x1280 upright when the song asks for
// a short video (Song::VideoShape). Everything is laid out in these pixels
// and scaled to the area it is drawn into.
constexpr int videoWidth = 1280, videoHeight = 720, videoFps = 30;

struct VideoSize
{
    int width = videoWidth, height = videoHeight;

    bool operator== (const VideoSize&) const = default;
};

VideoSize getVideoSize (model::Song::VideoShape);

// What a frame is drawn from: the song's visual samplers, each a layer, read
// out of a private copy of the song so it can be drawn on any thread while
// the song itself is edited. Built on the message thread whenever the song
// changes (cheap: no pictures are touched), then handed to whoever draws.
struct VisualScene
{
    struct Layer
    {
        juce::String generatorId;
        std::vector<model::VisualHit> hits;

        // Drawn: false for a muted visual sampler, or for one not soloed
        // while another is.
        bool drawn = true;
    };

    // Back to front: the playlist's bottom row is furthest back and its top
    // row in front, as the upper track is in a video editor -- so moving a
    // row up brings its pictures forward. Where a picture is clear, the
    // layers behind it show through.
    std::vector<Layer> layers;

    // The song's tempo map, kept to turn the transport's seconds into beats.
    juce::ValueTree songCopy;

    // The frame the pictures are laid out in: the song's shape.
    VideoSize size;

    // Nothing to draw.
    bool isEmpty() const;

    // A null audition is Song mode. Every visual sampler is a layer, in the
    // order above; the muted ones, and every one but the soloed ones when any
    // is soloed, are not drawn.
    static VisualScene build (const model::Song&, const sync::Audition*);
};

// What an effect does to a picture at a moment of one of its rounds, in video
// pixels: apart from the drawing, for a test to read.
struct Motion
{
    float x = 0.0f, y = 0.0f;
    float scale = 1.0f;
    float radians = 0.0f;   // clockwise
    float flash = 0.0f;     // white over the frame, 0..1
    bool hidden = false;
};

// `seed` is what a shake's direction is drawn from.
Motion motionAt (const model::VisualLook&, model::EffectRound, uint32_t seed);

// Draws the frame at `seconds` on the edit's timeline into `area` (which
// should be the scene's shape; it is letterboxed otherwise). The background
// is black.
void renderFrame (juce::Graphics&, juce::Rectangle<float> area, const VisualScene&, double seconds, MediaCache&);

// A picture, still, for its thumbnail: the first frame.
juce::Image getThumbnail (MediaCache&, const juce::File&);

} // namespace carve::visual

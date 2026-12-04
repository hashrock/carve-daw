#pragma once

#include <vector>

#include <juce_graphics/juce_graphics.h>

#include "model/VisualSampler.h"
#include "sync/EditSync.h"
#include "MediaCache.h"

namespace carve::visual
{

// The video's fixed format: HD at thirty frames a second, whatever the
// window or the device. Everything is laid out in these pixels and scaled
// to the area it is drawn into.
constexpr int videoWidth = 1280, videoHeight = 720, videoFps = 30;

// What a frame is drawn from: the song's visual samplers, each a layer, read
// out of a private copy of the song so it can be drawn on any thread while
// the song itself is edited. Built on the message thread whenever the song
// changes (cheap: no pictures are touched), then handed to whoever draws.
struct VisualScene
{
    struct Layer
    {
        juce::String generatorId;
        std::vector<model::VisualPad> pads;
        std::vector<model::VisualHit> hits;

        // Drawn: false for a muted visual sampler, or for one not soloed
        // while another is. Its hits are still worked out, so its pads
        // still light in its Inst tab, as a muted drum kit's do.
        bool drawn = true;
    };

    // Back to front: the playlist's top row is furthest back.
    std::vector<Layer> layers;

    // The song's tempo map, kept to turn the transport's seconds into beats.
    juce::ValueTree songCopy;

    // Nothing to draw.
    bool isEmpty() const;

    // A null audition is Song mode. Every visual sampler is a layer; the
    // muted ones, and every one but the soloed ones when any is soloed, are
    // not drawn.
    static VisualScene build (const model::Song&, const sync::Audition*);

    // The notes of one visual sampler that are on screen (or would be, were
    // it drawn) at `seconds`: what lights its pads.
    std::vector<int> getShownNotes (const juce::String& generatorId, double seconds) const;

    // Every picture file the scene's pads name, for MediaCache::retainOnly.
    std::vector<juce::File> getFiles() const;
};

// Draws the frame at `seconds` on the edit's timeline into `area` (which
// should be 16:9; it is letterboxed otherwise). The background is black.
void renderFrame (juce::Graphics&, juce::Rectangle<float> area, const VisualScene&, double seconds, MediaCache&);

// One pad's picture, still, for its thumbnail: the first frame.
juce::Image getThumbnail (MediaCache&, const juce::File&);

} // namespace carve::visual

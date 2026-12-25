#pragma once

#include <optional>

#include "VisualRenderer.h"

namespace carve::visual
{

// A short video made straight from the song, with no Video track put on the
// playlist for it: its notes going by, over one picture. Upright, whatever
// shape the song's own video is.
struct ShortVideo
{
    juce::String sourceId;   // the one generator whose notes are shown; empty for all of them
    juce::Image picture;     // fills the frame, cut where it is another shape; none for a plain dark one

    // Who sings it, seen: in front of the picture and behind the notes,
    // singing the shown track's words (the singer's, when all are shown). None
    // for nobody.
    std::shared_ptr<const PortraitPicture> portrait;
    float portraitSize = defaultPortraitSize;       // its height, of the frame's
    float portraitPosition = 0.5f;                  // its middle, across the frame

    static constexpr float defaultPortraitSize = 0.62f, smallestPortrait = 0.3f, largestPortrait = 2.0f;
};

// Where the portrait stands: on the bottom of the frame, until it is so tall
// that its head would leave the frame or go behind the notes. From there on
// it comes nearer, and its feet go out instead.
juce::Rectangle<float> getPortraitPlace (const ShortVideo&, VideoSize);

// What an export of it draws. Of a copy of the song: nothing is added to the
// song itself, so there is nothing to undo or to save. The song's own Video
// tracks are left out.
VisualScene buildShortVideo (const model::Song&, const ShortVideo&);

// The song's parts with something to show, for the choice of one.
std::vector<model::VisualPart> getShortVideoParts (const model::Song&);

// The one to start from: whoever sings, with the words and the sung pitch to
// watch; empty (all of them) in a song where nobody does.
juce::String getDefaultShortVideoSource (const std::vector<model::VisualPart>&);

// A moment that shows what it will look like: a little into the first notes
// from `startSeconds` on.
double getShortVideoPreviewTime (const VisualScene&, double startSeconds);

} // namespace carve::visual

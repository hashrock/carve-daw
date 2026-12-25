#pragma once

#include <optional>

#include "VisualSampler.h"

namespace carve::model
{

// A video for the whole song in a few choices: its notes going by, somebody
// singing them, and something behind. Rows like any other once they are there,
// to be changed by hand; each carries a mark (ids::quickVideo), by which the
// same choices find it again and leave the user's own rows alone.
struct QuickVideo
{
    Song::VideoShape shape = Song::VideoShape::portrait;

    juce::String sourceId;      // whose notes; empty for every part's
    bool showsLyrics = true;

    juce::File picture;         // behind it all, filling the frame; none for the colour
    std::uint32_t colour = VisualLook::defaultColour;

    VisualLook::Portrait portrait;   // empty for nobody

    // Where a character that was not there goes in. One that was stays where
    // it has been put since.
    float portraitSize = VisualLook::defaultPortraitSize, portraitAcross = 0.5f, portraitDown = 0.5f;
};

// What a song's marked rows are now, or nothing in a song without any.
std::optional<QuickVideo> readQuickVideo (const Song&);

// Puts the rows into the song, or changes the ones that are there: only what
// the choices say, and how long they last. The caller's one undo step.
void putQuickVideo (Song&, const QuickVideo&, juce::UndoManager*);

} // namespace carve::model

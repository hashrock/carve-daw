#pragma once

#include <vector>

#include "Singing.h"
#include "SongModel.h"
#include "visual/MouthShape.h"

namespace carve::model
{

// The song's notes laid out along its own time, for a video's piano roll to
// draw: every placement expanded -- looped, transposed, cut off at its end --
// as the engine plays it, and for a UTAU singer the pitch line it is sung at.
// Plain data, read off the song once, so it can be drawn on any thread.
struct VisualNote
{
    double start = 0.0, end = 0.0;   // song beats
    int pitch = 60;
    float level = 1.0f;              // its velocity, 0..1
    juce::String lyric;              // as shown: a VCV note's own vowel only
};

// What a singer sings over one repeat of a pattern. Beats in it count from
// `origin`; see singing::lineSegments and the piano roll's paintSungPitch,
// which draws the same line.
struct VisualSungLine
{
    double origin = 0.0;       // song beat
    double length = 0.0;
    double msPerBeat = 500.0;
    std::vector<singing::LineSegment> segments;
    std::vector<singing::BeatSpan> gaps;               // several notes at once: no one line
    std::vector<Pattern::ControllerPoint> drawn;       // Controller::singPitch

    // The pitch `segment` is sung at, `beat` beats after the origin.
    double pitchAt (const singing::LineSegment& segment, double beat) const;
};

// What the singer's mouth does for a while (visual::Portrait). Between them it
// is shut.
struct VisualMouth
{
    double start = 0.0, end = 0.0;   // song beats
    visual::MouthShape shape = visual::MouthShape::closed;
};

struct VisualPart
{
    juce::String generatorId;
    int index = 0;         // among the song's instruments: its colour
    bool heard = true;     // neither muted nor left out by another's solo
    std::vector<VisualNote> notes;       // by start
    std::vector<VisualSungLine> lines;   // by origin; only a UTAU singer's
    std::vector<VisualMouth> mouths;     // by start, never two at once; only a part with words

    visual::MouthShape getMouthAt (double beat) const;
};

// One for every generator that plays patterns, in playlist order.
std::vector<VisualPart> getVisualParts (const Song&);

// Who sings: the first part that is heard with words to sing. Null in a song
// where nobody does.
const VisualPart* findSinger (const std::vector<VisualPart>&);

} // namespace carve::model

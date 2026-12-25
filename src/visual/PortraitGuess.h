#pragma once

#include <array>
#include <functional>
#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

#include "MouthShape.h"

namespace carve::visual
{

// Which of a character's parts are the mouths a song is sung with, and the
// eyes it blinks with: numbers of its parts, -1 for none.
struct PortraitLook
{
    std::array<int, numMouthShapes> mouths { -1, -1, -1, -1, -1, -1 };   // by MouthShape
    int eyesOpen = -1, eyesClosed = -1;

    bool operator== (const PortraitLook&) const = default;

    bool hasMouth() const;
};

// One of a character's parts, as its artist has them: a layer of a drawing or
// a picture in a folder, or a group of those.
struct PortraitPart
{
    juce::String name;
    int parent = -1;
    bool isGroup = false;
};

// Nobody writes down which layer is which vowel, but nearly everybody names
// them alike: a group called 口 with あ い う え お in it, one called 目 with the
// eyes, for the tools that make talking characters (PSDTool, AviUtl, YMM4).
// Read here by those names, and by the shapes of the mouths where the names
// say something else ("ほあー"). A guess: the app lets it be put right.
namespace guess
{
    struct Outline
    {
        int width = 0, height = 0;
        float filled = 0.0f;       // how much of that box is painted
    };

    // A part's opaque outline. Slow, so asked for only where the name says nothing.
    using OutlineOf = std::function<Outline (int part)>;

    struct Result
    {
        PortraitLook look;
        int mouthGroup = -1, eyeGroup = -1;     // where they were found
    };

    // A drawing in layers. `parts` from the back to the front, `shown` as it
    // was saved.
    Result fromLayers (const std::vector<PortraitPart>& parts, const std::vector<bool>& shown, const OutlineOf&);

    // A name without PSDTool's marks (!, *, :flipx), full-width letters as
    // plain ones: what is compared.
    juce::String plainName (const juce::String&);

    // The vowel a mouth is named after, if that is all its name says.
    std::optional<MouthShape> vowelNamed (const juce::String& plain);

    // How much like shut eyes a name is, 0 the most; -1 for not at all.
    int closedEyesRank (const juce::String& plain);

    // Fills in the mouths still missing with the most like them of `from`.
    void fillByOutline (PortraitLook&, const std::vector<int>& from, const std::vector<PortraitPart>&, const OutlineOf&);

    // Fills them in from pictures of one mouth opening, shut first.
    void fillByStages (PortraitLook&, const std::vector<int>& stages);
}

} // namespace carve::visual

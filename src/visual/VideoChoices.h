#pragma once

#include "VisualRenderer.h"

// What choosing the looks of a song's video needs to know of the song
// (app::QuickVideoComponent).
namespace carve::visual
{

// The song's parts with something to show, for the choice of one.
std::vector<model::VisualPart> getPartsToShow (const model::Song&);

// The one to start from: whoever sings, with the words and the sung pitch to
// watch; empty (all of them) in a song where nobody does.
juce::String getUsualPartToShow (const std::vector<model::VisualPart>&);

// A moment that shows what it will look like: a little into the first notes
// of its piano roll.
double getPreviewTime (const VisualScene&);

} // namespace carve::visual

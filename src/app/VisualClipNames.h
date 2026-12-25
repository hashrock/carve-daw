#pragma once

#include "Localisation.h"
#include "model/VisualSampler.h"

namespace carve::app
{

// What a clip on a visual row is called on the playlist and in the clip
// panel: a picture's file, or what a clip drawn from the song shows.
inline juce::String visualClipName (const model::Song& song, const model::Generator& generator, const model::VisualClip& clip)
{
    const model::VisualLook look (clip.state);

    switch (generator.getVisualContent())
    {
        case model::VisualContent::pianoRoll:
        {
            const auto part = song.findGenerator (look.getSourceId());
            return part ? part->getName() : TRANS ("All parts");
        }

        case model::VisualContent::spectrum:  return TRANS (model::VisualLook::getStyleNames()[(int) look.getStyle()]);
        case model::VisualContent::text:      return juce::StringArray::fromLines (look.getText()).joinIntoString (" ");
        case model::VisualContent::colour:    return "#" + juce::String::toHexString ((int) look.getColour()).substring (2);
        case model::VisualContent::portrait:
        {
            const auto portrait = look.getPortrait();
            return portrait.isEmpty() ? TRANS ("No Character") : portrait.name;
        }

        case model::VisualContent::pictures:
        case model::VisualContent::none:      break;
    }

    return clip.getName();
}

} // namespace carve::app

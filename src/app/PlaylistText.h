#pragma once

// The playlist's text: the sizes it is set in and how its tempo and time
// signature markers read. Shared by the .cpp files PlaylistComponent is split
// across, so the ruler, the rack and the markers stay one size and one style.

#include <cmath>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "model/SongModel.h"

namespace carve::app::playlisttext
{
    // The timeline's text is a size up from the app's smallest. It is read
    // while something else has the attention -- a clip is dragged, a knob is
    // being turned in another window -- and the arrangement should be legible
    // at a glance rather than examined, which is what the smaller sizes are
    // for. The row's name is a size up again: it is what the eye scans down.
    inline constexpr float timelineTextHeight = fonts::normal;
    inline constexpr float rowLabelTextHeight = 15.0f;

    // Built where it is used rather than kept: a Font at namespace scope would
    // be constructed before the graphics side of JUCE is ready for it.
    inline juce::Font markerFont()  { return juce::Font (uiFont (fonts::small)); }

    // "140" rather than "140.00", because a marker is only a few characters
    // wide -- but a tempo that really has a fraction in it still shows it.
    inline juce::String formatBpm (double bpm)
    {
        if (std::abs (bpm - std::round (bpm)) < 0.005)
            return juce::String ((int) std::round (bpm));

        return juce::String (bpm, 2).trimCharactersAtEnd ("0");
    }

    inline juce::String formatTimeSig (model::TimeSignature sig)
    {
        return juce::String (sig.numerator) + "/" + juce::String (sig.denominator);
    }
} // namespace carve::app::playlisttext

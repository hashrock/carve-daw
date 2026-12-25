#pragma once

#include <utility>

#include <juce_core/juce_core.h>

namespace carve::app
{

// A track's name as its narrow labels draw it: the playlist's row and the
// mixer's strip, where "Modelled Piano 3" and "Modelled Bass 4" both came out
// as "Modelled ...". Only names the app gave (one of its own and a number)
// are shortened; one the user typed is shown as typed.
//
// For drawing only. The name itself is part of the song, and is what a paste,
// a replaced instrument and an exported stem's file name go by, so it is
// neither changed nor compared with what this returns.
inline juce::String trackLabel (const juce::String& name)
{
    static constexpr std::pair<const char*, const char*> shortened[]
    {
        { "Modelled Piano ",      "MPiano " },
        { "Modelled Bass ",       "MBass " },
        { "Modelled Voice (JP) ", "MVoc JP " },
        { "Modelled Voice (EN) ", "MVoc EN " },
    };

    for (const auto& [given, shortForm] : shortened)
    {
        if (! name.startsWith (given))
            continue;

        const auto number = name.substring (juce::String (given).length());
        if (number.isNotEmpty() && number.containsOnly ("0123456789"))
            return shortForm + number;
    }

    return name;
}

} // namespace carve::app

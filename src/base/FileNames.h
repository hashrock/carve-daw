#pragma once

#include <juce_core/juce_core.h>

namespace carve
{

// `name`, which may have come from someone else's file, as the name of one
// thing inside a folder: File::getChildFile (nameInFolder (name, "...")) is
// always a child of that folder. createLegalFileName alone does not promise
// that. It takes characters out and stops there, and what is left can still
// be a path to juce::File. `fallback` is for a name with nothing left in it.
inline juce::String nameInFolder (const juce::String& name, const juce::String& fallback)
{
    // The end as well as the start: Windows drops dots and spaces there, so
    // a name that differs from a special one only by those is that one.
    const auto legal = juce::File::createLegalFileName (name)
                           .trimCharactersAtStart ("~")
                           .trimCharactersAtEnd (". ");

    return legal.isNotEmpty() ? legal : fallback;
}

} // namespace carve

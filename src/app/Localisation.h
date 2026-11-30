#pragma once

#include <cstdlib>

#include <juce_core/juce_core.h>

#include "Translations_ja.h"

namespace carve::app
{

// Japanese for the words the app says to the user -- its menus, its dialogs,
// the questions it asks and the errors it reports -- and nothing else. The
// rest of the screen stays English on purpose: BPM, Loop, Pattern, Attack and
// the like are what every DAW, tutorial and video calls them, and a student
// who learns them here can read the next one's manual too.
//
// The text to translate goes through TRANS(); a string with something put
// into it says so with a <name> marker that the call site replaces, since the
// two languages do not put it in the same place:
//
//     TRANS ("Delete <name>?").replace ("<name>", name)
//
// A string missing from the table comes out in English, so a menu item added
// without a translation is still a working menu item.
namespace localisation
{
    // The language to use: CARVE_LANG if it is set ("ja" or "en", to see the
    // other one without changing the system's), otherwise the first of the
    // user's preferred languages.
    inline juce::String chosenLanguage()
    {
        if (const char* forced = std::getenv ("CARVE_LANG"))
            return juce::String (forced);

        return juce::SystemStats::getDisplayLanguage();
    }

    inline bool wantsJapanese (const juce::String& language)
    {
        return language.startsWithIgnoreCase ("ja");
    }

    // Before any window exists: menus and dialogs read the table as they are
    // made. JUCE keeps it, and its own alerts' buttons (OK, Cancel, Yes, No)
    // and the Apple menu's Hide and Quit go through it too.
    inline void install()
    {
        if (wantsJapanese (chosenLanguage()))
            juce::LocalisedStrings::setCurrentMappings (
                new juce::LocalisedStrings (juce::String::fromUTF8 (translations::japanese), false));
    }
} // namespace localisation

} // namespace carve::app

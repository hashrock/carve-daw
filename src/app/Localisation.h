#pragma once

#include <cstdlib>

#include <juce_core/juce_core.h>

#include "Translations_ja.h"

namespace carve::app
{

// Japanese for what the app says to the user -- its menus, dialogs, the
// questions it asks and the errors it reports, tooltips and hints, and the
// plain words for what things do (save, open, delete, play, loop, bar...).
// Names stay English on purpose: Carve's concepts (Pattern, Playlist, Mixer,
// Generator, Piano Roll ...), instrument and effect names, parameter names
// (Attack, Grid, Velocity, BPM ...) and everything the piano roll names are
// what every DAW, tutorial and video calls them, and a student who learns
// them here can read the next one's manual too. The full rule list, word by
// word, is at the top of Translations_ja.h.
//
// The text to translate goes through TRANS(); a string with something put
// into it says so with a <name> marker that the call site replaces, since the
// two languages do not put it in the same place:
//
//     TRANS ("Delete <name>?").replace ("<name>", name)
//
// A string missing from the table comes out in English, so a menu item added
// without a translation is still a working menu item.
//
// Which language: Settings > Language (System, English, 日本語), read once at
// launch -- see install() and LanguageSettings.h.
namespace localisation
{
    // The Japanese table, its pieces (Translations_ja.h) joined.
    inline juce::String japaneseTable()
    {
        juce::String table;

        for (const auto* part : translations::japaneseParts)
            table << juce::String::fromUTF8 (part);

        return table;
    }

    // What the user picked in Settings, kept in the engine's Settings.xml
    // under languageSettingKey as "system", "en" or "ja". Anything else --
    // nothing stored yet, a value from a later version -- is System.
    enum class Choice { system, english, japanese };

    inline constexpr const char* languageSettingKey = "language";

    inline juce::String settingValue (Choice choice)
    {
        switch (choice)
        {
            case Choice::english:   return "en";
            case Choice::japanese:  return "ja";
            case Choice::system:    break;
        }

        return "system";
    }

    inline Choice choiceFromSetting (const juce::String& value)
    {
        if (value == "en")  return Choice::english;
        if (value == "ja")  return Choice::japanese;
        return Choice::system;
    }

    // The language to use, first answer wins:
    //   - CARVE_LANG ("ja" or "en"), for seeing the other language without
    //     touching the setting -- a development and checking aid;
    //   - the setting, unless it is System;
    //   - the first of the user's preferred languages.
    // Taken apart from where each comes from so the order can be tested.
    inline juce::String resolveLanguage (const char* forced, const juce::String& setting,
                                         const juce::String& system)
    {
        if (forced != nullptr && *forced != 0)
            return juce::String (forced);

        switch (choiceFromSetting (setting))
        {
            case Choice::english:   return "en";
            case Choice::japanese:  return "ja";
            case Choice::system:    break;
        }

        return system;
    }

    inline const char* forcedLanguage()
    {
        return std::getenv ("CARVE_LANG");
    }

    inline juce::String chosenLanguage (const juce::String& setting)
    {
        return resolveLanguage (forcedLanguage(), setting, juce::SystemStats::getDisplayLanguage());
    }

    inline bool wantsJapanese (const juce::String& language)
    {
        return language.startsWithIgnoreCase ("ja");
    }

    // Whether the table is in: the language the app is showing now, which a
    // changed setting does not change until the next launch.
    inline bool showingJapanese()
    {
        return juce::LocalisedStrings::getCurrentMappings() != nullptr;
    }

    // Before any window exists: menus and dialogs read the table as they are
    // made, and most components read it once, in their constructors. JUCE
    // keeps it, and its own alerts' buttons (OK, Cancel, Yes, No) and the
    // Apple menu's Hide and Quit go through it too. That is also why a new
    // choice in Settings waits for a restart (see LanguageSettings.h).
    inline void install (const juce::String& setting)
    {
        if (wantsJapanese (chosenLanguage (setting)))
            juce::LocalisedStrings::setCurrentMappings (
                new juce::LocalisedStrings (japaneseTable(), false));
    }
} // namespace localisation

} // namespace carve::app

#pragma once

#include <juce_core/juce_core.h>

// Shortcut text, written once and shown the way the platform names its keys.
//
// The app's strings spell a shortcut the Mac way, "Cmd+D" or "shift-cmd-Z",
// because that is where they were written; the help bars, tooltips and menus
// pass what they show through forPlatform, which turns it into "⌘D" / "⇧⌘Z"
// on the Mac and "Ctrl+D" / "Ctrl+Shift+Z" everywhere else. JUCE's command
// modifier is Ctrl off the Mac, so "Cmd" is simply wrong there: a Windows
// user looking for a Cmd key finds none.
//
// It runs on the text after TRANS(), so the translation table keeps one key
// per string and the Japanese ("Clip を Cmd+ドラッグ") is rewritten the same way.
namespace carve::app::keynames
{

#if JUCE_MAC || JUCE_IOS
inline constexpr bool platformIsMac = true;
#else
inline constexpr bool platformIsMac = false;
#endif

namespace detail
{
    enum Modifier { ctrl, alt, shift, cmd, numModifiers };

    // The modifier a word names, case aside, or -1.
    inline int modifierFor (const juce::String& word)
    {
        const auto lower = word.toLowerCase();

        if (lower == "cmd" || lower == "command")   return cmd;
        if (lower == "ctrl" || lower == "control")  return ctrl;
        if (lower == "alt" || lower == "option")    return alt;
        if (lower == "shift")                       return shift;
        return -1;
    }

    inline bool isWordChar (juce::juce_wchar c)
    {
        return juce::CharacterFunctions::isLetterOrDigit (c) || c == '_';
    }

    // One chain of modifiers and its key, as the platform writes it. The Mac
    // stacks its symbols in Apple's order (⌃⌥⇧⌘) straight onto a one-character
    // key; a word ("drag", "scroll") gets a "+" so it stays readable. Elsewhere
    // the names go Ctrl, Alt, Shift, joined by "+", the order Windows uses.
    inline juce::String render (const bool (&held)[numModifiers], const juce::String& key, bool mac)
    {
        juce::String out;

        if (mac)
        {
            static const char* const symbols[] = { "\xe2\x8c\x83", "\xe2\x8c\xa5", "\xe2\x87\xa7", "\xe2\x8c\x98" };

            for (int m : { ctrl, alt, shift, cmd })
                if (held[m])
                    out << juce::String::fromUTF8 (symbols[m]);

            if (key.isEmpty())
                return out;

            return out + (key.length() == 1 ? key.toUpperCase() : "+" + key);
        }

        // Cmd is Ctrl here: both held is still the one key.
        static const char* const names[] = { "Ctrl", "Alt", "Shift" };

        for (int m : { ctrl, alt, shift })
            if (held[m] || (m == ctrl && held[cmd]))
                out << (out.isEmpty() ? "" : "+") << names[m];

        if (key.isEmpty())
            return out;

        return out + "+" + (key.length() == 1 ? key.toUpperCase() : key);
    }
} // namespace detail

// Rewrites every shortcut in the text: a chain of modifier words, each followed
// by '+' or '-', and the key after them ("Shift+Cmd+R", "cmd-scroll",
// "Cmd+ドラッグ"). A lone "Cmd" (a help-bar cap) is the command key alone. The
// other modifier words standing alone ("hold Alt", "Shift") are left as they
// are: they name the same key everywhere. Nothing else in the text changes.
inline juce::String forPlatform (const juce::String& text, bool mac = platformIsMac)
{
    using namespace detail;

    juce::String out;
    auto p = text.getCharPointer();

    while (! p.isEmpty())
    {
        // Only at the start of a word: "Recmd" is not a shortcut.
        const bool wordStart = out.isEmpty() || ! isWordChar (out.getLastCharacter());

        if (wordStart && isWordChar (*p))
        {
            bool held[numModifiers] = {};
            bool any = false;
            auto q = p;
            auto chainEnd = p;   // past the last modifier and its separator

            // Modifier words, each followed by a separator.
            for (;;)
            {
                auto wordEnd = q;
                while (! wordEnd.isEmpty() && isWordChar (*wordEnd))
                    ++wordEnd;

                const int m = modifierFor (juce::String (q, wordEnd));
                if (m < 0 || (*wordEnd != '+' && *wordEnd != '-'))
                    break;

                held[m] = true;
                any = true;
                q = wordEnd + 1;
                chainEnd = q;
            }

            if (any)
            {
                // The key: up to whitespace, a closing bracket, a slash or a
                // full stop / comma that ends the sentence -- but a key that
                // is itself '.' or ',' ("Cmd+,") is kept.
                auto keyEnd = chainEnd;

                if (! keyEnd.isEmpty() && ! juce::CharacterFunctions::isWhitespace (*keyEnd))
                {
                    ++keyEnd;

                    while (! keyEnd.isEmpty() && ! juce::CharacterFunctions::isWhitespace (*keyEnd)
                           && juce::String::fromUTF8 (")]/,;:\xef\xbc\x89\xe3\x80\x81\xe3\x80\x82").indexOfChar (*keyEnd) < 0
                           && ! (*keyEnd == '.' && (keyEnd + 1).isEmpty()))
                        ++keyEnd;
                }

                out << render (held, juce::String (chainEnd, keyEnd), mac);
                p = keyEnd;
                continue;
            }

            // A word on its own: only "Cmd" changes.
            auto wordEnd = p;
            while (! wordEnd.isEmpty() && isWordChar (*wordEnd))
                ++wordEnd;

            const juce::String word (p, wordEnd);

            if (modifierFor (word) == cmd)
            {
                bool cmdOnly[numModifiers] = {};
                cmdOnly[cmd] = true;
                out << render (cmdOnly, {}, mac);
            }
            else
            {
                out << word;
            }

            p = wordEnd;
            continue;
        }

        out << juce::String::charToString (*p);
        ++p;
    }

    return out;
}

} // namespace carve::app::keynames

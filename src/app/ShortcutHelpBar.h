#pragma once

#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "Shortcuts.h"
#include "TouchSettings.h"
#include "TouchUi.h"

namespace carve::app
{

// A strip along the bottom of a window listing the shortcuts that work *right
// now*. The owner re-sets the entries whenever that changes — a different tool,
// a different selection, a held modifier — so the bar always describes the
// state the user is actually in rather than everything the window can do.
class ShortcutHelpBar : public juce::Component,
                        private shortcuts::Listener
{
public:
    struct Entry
    {
        juce::String keys;     // as printed on the cap, e.g. "Cmd+D" or "drag"
        juce::String action;

        bool operator== (const Entry&) const = default;
    };

    // No height at all on a touch screen: nearly every entry is a key or a
    // mouse button, and the rows it takes are worth more to the editor.
    static constexpr int preferredHeight = isTouchUi ? 0 : 24;

    ShortcutHelpBar()
    {
        setInterceptsMouseClicks (false, false);
        shortcuts::addListener (this);
    }

    ~ShortcutHelpBar() override  { shortcuts::removeListener (this); }

    // A key the user can change is written "<id>" (shortcuts::fill), so the
    // bar can follow a change without being told its entries again.
    void setEntries (std::vector<Entry> newEntries)
    {
        given = std::move (newEntries);
        update();
    }

private:
    void shortcutsChanged() override  { update(); }

    void update()
    {
        auto newEntries = given;

        if (isTouchUi)
            newEntries = forTouch (std::move (newEntries));

        // Translated here, once for every bar, rather than where each list
        // is written: the touch rewording above works on the English, and a
        // key cap ("Cmd+D", "Space") has no entry in the table and stays as
        // printed. See Localisation.h; the checker knows these lists. The
        // keys are then spelled the platform's way: "Cmd+D" is "⌘D" on the
        // Mac and "Ctrl+D" elsewhere (KeyNames.h).
        for (auto& entry : newEntries)
        {
            bool hasNoKey = false;
            entry.keys = shortcuts::fill (TRANS (entry.keys), &hasNoKey);
            entry.action = shortcuts::fill (TRANS (entry.action));

            // A command the user took the key from is not worth a place.
            if (hasNoKey)
                entry = {};
        }

        std::erase (newEntries, Entry());

        if (newEntries == entries)
            return;

        entries = std::move (newEntries);
        repaint();
    }

public:
    // What the bar is showing (translated, and reworded for touch): the
    // touch build's "?" button lists the same in a callout (HelpList below).
    const std::vector<Entry>& getEntries() const  { return entries; }

    // One entry: its key cap, then what it does. Returns the width it took.
    static int paintEntry (juce::Graphics& g, const Entry& entry, juce::Rectangle<int> area)
    {
        const auto capFont = juce::Font (uiFont (fonts::small));
        const auto capWidth = juce::GlyphArrangement::getStringWidthInt (capFont, entry.keys) + 10;
        const auto textWidth = juce::GlyphArrangement::getStringWidthInt (capFont, entry.action) + 4;

        auto cap = area.removeFromLeft (capWidth).reduced (0, 4);
        g.setColour (juce::Colour (0xff35353d));
        g.fillRoundedRectangle (cap.toFloat(), 3.0f);
        g.setColour (juce::Colour (0xffd8d8dc));
        g.setFont (capFont);
        g.drawText (entry.keys, cap, juce::Justification::centred);

        area.removeFromLeft (4);
        g.setColour (juce::Colour (0xff9a9aa4));
        g.drawText (entry.action, area.removeFromLeft (textWidth), juce::Justification::centredLeft);
        return capWidth + 4 + textWidth;
    }

    // The entries one to a line, for a callout: the touch build has no room
    // for the bar, and a finger has no hover to learn the gestures from, so
    // a "?" button shows them on request instead (see MainComponent).
    class HelpList : public juce::Component
    {
    public:
        explicit HelpList (std::vector<Entry> toShow) : shown (std::move (toShow))
        {
            if (shown.empty())
                shown.push_back ({ "", TRANS ("No gestures to show here") });

            const auto font = juce::Font (uiFont (fonts::small));
            int width = 200;

            for (const auto& entry : shown)
                width = juce::jmax (width, juce::GlyphArrangement::getStringWidthInt (font, entry.keys)
                                               + juce::GlyphArrangement::getStringWidthInt (font, entry.action) + 30);

            setSize (juce::jmin (width + 16, 520), (int) shown.size() * lineHeight + 12);
        }

        void paint (juce::Graphics& g) override
        {
            auto area = getLocalBounds().reduced (8, 6);

            for (const auto& entry : shown)
                paintEntry (g, entry, area.removeFromTop (lineHeight));
        }

    private:
        static constexpr int lineHeight = 30;
        std::vector<Entry> shown;
    };

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1c1c20));
        g.setColour (juce::Colour (0xff3a3a40));
        g.drawHorizontalLine (0, 0.0f, (float) getWidth());

        auto area = getLocalBounds().reduced (8, 0);
        const auto font = juce::Font (uiFont (fonts::small));

        for (const auto& entry : entries)
        {
            const auto width = juce::GlyphArrangement::getStringWidthInt (font, entry.keys) + 10 + 4
                               + juce::GlyphArrangement::getStringWidthInt (font, entry.action) + 4;

            // Drop whatever no longer fits rather than crowding: the entries
            // are ordered most-useful-first by the caller.
            if (width + 12 > area.getWidth())
                break;

            area.removeFromLeft (paintEntry (g, entry, area));
            area.removeFromLeft (12);
        }
    }

    // What one finger does on the piano roll's grid and the playlist's rows
    // (FingerEdit.h), in the same words for both; what a double tap does is
    // each one's own.
    static std::vector<Entry> fingerEntries (bool selecting, const touchsettings::Settings& settings = touchsettings::current())
    {
        using Does = gestures::FingerEdit::Does;
        const auto [drags, asks] = touchsettings::meaningOf (settings, selecting, false);
        std::vector<Entry> all;
        all.push_back (selecting ? Entry { "tap", "select" } : Entry { "tap", "add or select" });
        all.push_back ({ "drag selected", "move" });
        all.push_back (drags == Does::band ? Entry { "drag", "select a range" }
                       : drags == Does::draw ? Entry { "drag", "draw" } : Entry { "drag", "move the view" });
        all.push_back (asks ? Entry { "long press", "menu" } : Entry { "long press", "delete" });

        if (drags != Does::band)
            all.push_back ({ "long press and drag", "select a range" });

        all.push_back ({ "two-finger tap", "undo" });
        return all;
    }

private:
    // The entries are written for a mouse and a keyboard. On a touch screen
    // a click is a tap and a drag is still a drag, and those are reworded;
    // a right click is a long press; anything that needs a key has no gesture
    // to stand in for it yet, and a bar that advertised it would be wrong.
    // The playlist's rows and the piano roll's grid, where a finger's gestures
    // are its own, list those instead (fingerEntries).
    static std::vector<Entry> forTouch (std::vector<Entry> all)
    {
        std::vector<Entry> kept;

        for (auto& entry : all)
        {
            const auto keys = entry.keys.toLowerCase();
            // A right click is a long press (see LongPress.h), but only the
            // click: a right-button drag has nothing to stand in for it.
            const bool rightDrag = keys.contains ("right") && keys.contains ("drag");
            const bool needsDesktop = rightDrag || keys.contains ("cmd") || keys.contains ("shift")
                                      || keys.contains ("<")   // a key by id
                                      || keys.contains ("alt") || keys.contains ("ctrl") || keys.contains ("scroll")
                                      || keys.contains ("hover") || keys.contains ("arrow")
                                      || keys.startsWith ("drop");

            // A key on its own: one character, or one of the named ones. What
            // is left after these is a gesture or the name of something on
            // screen ("+ FX", "dot").
            const bool isKey = keys.length() == 1
                               || juce::StringArray { "space", "backspace", "delete", "esc", "enter", "return", "tab" }
                                      .contains (keys);

            if (needsDesktop || isKey)
                continue;

            entry.keys = entry.keys.replace ("right-click", "long press", true)
                                   .replace ("right click", "long press", true)
                                   .replace ("double click", "double tap", true)
                                   .replace ("double-click", "double tap", true)
                                   .replace ("dbl-click", "double tap", true)
                                   .replace ("click", "tap", true);
            entry.action = entry.action.replace ("right-click", "long press", true)
                                       .replace ("double-click", "double tap", true)
                                       .replace ("click", "tap", true);
            kept.push_back (std::move (entry));
        }

        return kept;
    }

    std::vector<Entry> given, entries;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ShortcutHelpBar)
};

} // namespace carve::app

// The strips along an editor's edges: the shortcut help, the touch screen's
// clip action bar and its on-screen keyboard.

#include "app/ActionBar.h"
#include "app/OnScreenKeyboard.h"
#include "app/ShortcutHelpBar.h"
#include "playground/Story.h"

using namespace carve::app;

CARVE_STORY ("Bars", "ShortcutHelpBar")
{
    const auto bar = [] (std::vector<ShortcutHelpBar::Entry> entries, int width)
    {
        return [entries, width]
        {
            auto b = std::make_unique<ShortcutHelpBar>();
            b->setEntries (entries);
            // No height on a touch build (preferredHeight is 0 there): keep it visible.
            b->setSize (width, juce::jmax (24, ShortcutHelpBar::preferredHeight));
            return b;
        };
    };

    const std::vector<ShortcutHelpBar::Entry> roll {
        { "drag", "draw a note" }, { "Alt+drag", "erase" }, { "Cmd+D", "duplicate" },
        { "Shift+drag", "fine" }, { "Q", "quantise" }, { "L", "lyrics" }, { "Del", "delete" },
    };

    story.add ("Piano roll", bar (roll, 900));
    story.add ("Narrow", bar (roll, 420));
    story.add ("One entry", bar ({ { "double click", "a playlist clip to edit its pattern" } }, 900));
    story.add ("Empty", bar ({}, 900));
    story.add ("Very narrow", bar (roll, 200));
    story.add ("Wide", bar (roll, 1800));
    story.add ("Long text", bar ({ { "Cmd+Shift+Alt+drag", "copy the selection to every pattern of this generator, keeping lengths" },
                                   { "double click", "open the generator window on the clicked pattern" } }, 900));
    story.add ("Japanese", bar ({ { juce::String::fromUTF8 ("ドラッグ"), juce::String::fromUTF8 ("ノートを描く") },
                                  { "Alt+" + juce::String::fromUTF8 ("ドラッグ"), juce::String::fromUTF8 ("消す") },
                                  { "Cmd+D", juce::String::fromUTF8 ("複製") },
                                  { "L", juce::String::fromUTF8 ("歌詞") } }, 900));
}

CARVE_STORY ("Bars", "ClipActionBar")
{
    story.add ("Can open", []
    {
        auto bar = std::make_unique<ClipActionBar>();
        bar->setSize (ClipActionBar::preferredWidth, ClipActionBar::preferredHeight);
        return bar;
    });

    story.add ("Cannot open", []
    {
        auto bar = std::make_unique<ClipActionBar>();
        bar->setCanOpen (false);
        bar->setSize (ClipActionBar::preferredWidth, ClipActionBar::preferredHeight);
        return bar;
    });
}

CARVE_STORY ("Bars", "OnScreenKeyboard")
{
    // `around`: the note it opens at, as the app opens it on a generator's home note.
    const auto keyboard = [] (int around, std::vector<int> held, int width)
    {
        return [around, held, width]
        {
            using Holder = carve::playground::Owning<juce::MidiKeyboardState>;
            auto holder = std::make_unique<Holder>();

            for (auto note : held)
                holder->owned.noteOn (1, note, 0.8f);

            auto keys = std::make_unique<OnScreenKeyboard> (holder->owned);
            keys->showAround (around);
            keys->setSize (width, OnScreenKeyboard::preferredHeight);
            holder->setContent (std::move (keys));
            return holder;
        };
    };

    story.add ("Middle C", keyboard (60, {}, 900));
    story.add ("Chord held", keyboard (60, { 60, 64, 67 }, 900));
    story.add ("Kick (C1)", keyboard (36, { 36 }, 900));
    story.add ("iPad mini portrait", keyboard (60, {}, 716));
    story.add ("Phone width", keyboard (60, { 61, 63 }, 320));
    story.add ("Wide", keyboard (48, { 48, 55, 64, 72 }, 1800));
    story.add ("Top of range", keyboard (120, { 127 }, 900));
}

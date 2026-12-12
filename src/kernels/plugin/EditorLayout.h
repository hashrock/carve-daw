#pragma once

#include <span>

#include "PluginKernel.h"

namespace carve::kernels::layout
{

// A knob-based editor's layout as data: which sections a type's editor has,
// what is in each, in what order and how big. The app builds its editor from
// it (app/LayoutPage.h) and the web playground draws the same layout from the
// copy carve-render --dump-web-generators writes, so the two cannot drift
// apart the way two hand-built panels would.
//
// Plain data, next to the type's parameter table and in the same terms (a
// knob is an index into K::parameters), with nothing of the UI in it. When a
// type moves to Rust, its parameter table goes with it and this goes too,
// unchanged in shape.
//
// A layout is a flat list read top to bottom:
//
//   section ("OSC 1")        a box; what follows until the next one is in it
//     choice (...)           a menu in the box's title band
//     knob (...) knob (...)  knobs, left to right
//     row()                  the next knobs go on a new line
//   pageRow()                the next boxes go on a new band under these
//
// Sizes, gaps and colours are the renderers' business: the table says what is
// there and how much it matters, not where its pixels go.

enum class Size { small, medium, large, xlarge };

enum class Kind
{
    pageRow,   // the next section starts a new band of the page
    section,   // a box of controls
    row,       // the next knob starts a new line of the section
    knob,      // a parameter as a rotary knob
    choice,    // a parameter as a menu, in the section's title band
    toggle,    // a parameter as an on/off switch, in the section's title band
    pad        // a button at the head of the section that plays a note
};

struct Item
{
    Kind kind = Kind::knob;

    // knob, choice, toggle: an index into the type's parameter table.
    int parameter = -1;

    // section: its title ("" for none). knob: the name under it. toggle: its
    // text. pad: its name. choice: its tooltip.
    const char* text = "";

    // knob: how much it matters.
    Size size = Size::medium;

    // choice: the menu's entries, '|'-separated, and the parameter's value for
    // each, '|'-separated too ("" for 0, 1, 2 ...).
    const char* options = "";
    const char* values = "";

    // pad: the note it plays, and the instrument's own number for what that
    // note sounds (what lights the pad: a drum, a slot).
    int note = -1;
    int id = -1;

    // section: its width in columns of a fixed size (0: as wide as its
    // contents, plus a share of what the band has spare), and whether its
    // lines of knobs are centred rather than left-aligned.
    int columns = 0;
    bool centred = false;
};

constexpr Item pageRow()  { return { .kind = Kind::pageRow }; }
constexpr Item row()      { return { .kind = Kind::row }; }

constexpr Item section (const char* title, int columns = 0, bool centred = false)
{
    return { .kind = Kind::section, .text = title, .columns = columns, .centred = centred };
}

constexpr Item knob (int parameter, const char* name, Size size)
{
    return { .kind = Kind::knob, .parameter = parameter, .text = name, .size = size };
}

constexpr Item choice (int parameter, const char* options, const char* values = "", const char* tooltip = "")
{
    return { .kind = Kind::choice, .parameter = parameter, .text = tooltip, .options = options, .values = values };
}

constexpr Item toggle (int parameter, const char* text)
{
    return { .kind = Kind::toggle, .parameter = parameter, .text = text };
}

constexpr Item pad (const char* name, int note, int id)
{
    return { .kind = Kind::pad, .text = name, .note = note, .id = id };
}

struct EditorLayout
{
    // The plugin type it lays out (PluginInfo::xmlTypeName).
    const char* pluginType = "";

    // Its page in the interactive help, under help/ on the web
    // (app/HelpLink.h); nullptr while it has none.
    const char* helpPage = nullptr;

    // The parameter table the items' indices are into (K::parameters).
    std::span<const ParameterInfo> parameters;

    std::span<const Item> items;
};

} // namespace carve::kernels::layout

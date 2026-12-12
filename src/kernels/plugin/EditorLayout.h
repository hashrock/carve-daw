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
//   graph ("response", ...)  a box of its own, holding one of the type's graphs
//   pageRow()                the next boxes go on a new band under these
//
// Sizes, gaps and colours are the renderers' business: the table says what is
// there and how much it matters, not where its pixels go.
//
// Words: section titles, knob names, menu entries and switch texts are names,
// and stay English in every language, as parameter names do (the policy at
// the top of app/Translations_ja.h). A choice's tooltip is a sentence: write
// it as NEEDS_TRANS ("...") and give it a line in Translations_ja.h; the
// renderer passes it through TRANS.
//
// Graphs: a graph item names one of the type's graphs in its carve-core port
// (carve-core/src/effects, Port::graphs). Both renderers ask the port for the
// curve over the parameters' current values -- the app through
// kernels::portGraph, the page through the wasm -- and only draw the
// polyline, so a picture and the sound come from the same code. A build
// without carve-core leaves the box out.

enum class Size { small, medium, large, xlarge };

enum class Kind
{
    pageRow,   // the next section starts a new band of the page
    section,   // a box of controls
    row,       // the next knob starts a new line of the section
    knob,      // a parameter as a rotary knob
    choice,    // a parameter as a menu, in the section's title band
    toggle,    // a parameter as an on/off switch, in the section's title band
    pad,       // a button at the head of the section that plays a note
    graph      // a box drawing one of the type's graphs
};

// What a graph's axes are, and what a port's graph takes and gives:
//   frequency  Hz across, on a log scale from 20Hz to 20kHz, and dB up, from
//              `low` to `high` (a filter's response)
//   amplitude  a waveshaper's transfer curve: the input's level across and
//              the output's up, both linear from `low` to `high`
//   level      dB in across and dB out up, both from `low` to `high`, with
//              the unity line drawn (a compressor's transfer curve)
//   time       seconds across, from 0 to `span`, and a gain up, from `low` to
//              `high` (1 = untouched: a ducker's shape after a note)
enum class GraphAxes
{
    frequency,
    amplitude,
    level,
    time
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

    // section, graph: its width in columns of a fixed size (0: as wide as
    // its contents, plus a share of what the band has spare). section:
    // whether its lines of knobs are centred rather than left-aligned.
    int columns = 0;
    bool centred = false;

    // graph: what its axes are, the range of its vertical one, and for a
    // time graph how many seconds across.
    GraphAxes axes = GraphAxes::frequency;
    float low = 0.0f, high = 0.0f;
    float span = 0.0f;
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

// `name`: the graph's in the type's carve-core port ("response").
constexpr Item graph (const char* name, GraphAxes axes, float low, float high, int columns = 0)
{
    return { .kind = Kind::graph, .text = name, .columns = columns, .axes = axes, .low = low, .high = high };
}

// A time graph: `seconds` across.
constexpr Item timeGraph (const char* name, float seconds, float low, float high, int columns = 0)
{
    return { .kind = Kind::graph, .text = name, .columns = columns, .axes = GraphAxes::time, .low = low, .high = high,
             .span = seconds };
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

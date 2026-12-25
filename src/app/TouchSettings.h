#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include "FingerEdit.h"

// What a finger and an Apple Pencil do on the playlist and the piano roll, as
// far as the user has a say in it (Settings > Editing, on a touch screen).
//
// This is the only place that turns a setting into what a press means:
// meaningOf(), asked once as the finger comes down (OneFinger). The editors
// are told what a gesture does and never why, so a setting has no branch in
// them, and one changed halfway through a drag waits for the next.
namespace carve::app::touchsettings
{

// The pen, dragged by a finger from what is not selected.
enum class PenDrag { view, draw, range };

// A clip or a note held still.
enum class Hold { deletes, menu };

// An Apple Pencil, dragged from what is not selected.
enum class PencilDrag { tool, draw, finger };

// An Apple Pencil's side, tapped twice.
enum class PencilTap { system, select, eraser, undo, nothing };

struct Settings
{
    PenDrag penDrag = PenDrag::view;
    Hold hold = Hold::deletes;
    PencilDrag pencilDrag = PencilDrag::tool;
    PencilTap pencilTap = PencilTap::system;

    bool operator== (const Settings&) const = default;
};

constexpr gestures::FingerEdit::Meaning meaningOf (const Settings& settings, bool selectTool, bool isPencil)
{
    using Does = gestures::FingerEdit::Does;

    const auto byFinger = selectTool                              ? Does::band
                          : settings.penDrag == PenDrag::draw     ? Does::draw
                          : settings.penDrag == PenDrag::range    ? Does::band
                                                                  : Does::scroll;

    const auto byPencil = settings.pencilDrag == PencilDrag::finger               ? byFinger
                          : settings.pencilDrag == PencilDrag::tool && selectTool ? Does::band
                                                                                  : Does::draw;

    return { isPencil ? byPencil : byFinger, settings.hold == Hold::menu };
}

// What iPadOS's own settings say a double tap is for, as far as there is such
// a thing here.
enum class SystemTap { nothing, eraser, previousTool };

// What it comes to: the pen for the select tool or back, the eraser for the
// tool in use or back, or the last step undone.
enum class TapDoes { nothing, swapTools, swapEraser, undo };

constexpr TapDoes tapMeaning (const Settings& settings, SystemTap byDefault)
{
    switch (settings.pencilTap)
    {
        case PencilTap::select:   return TapDoes::swapTools;
        case PencilTap::eraser:   return TapDoes::swapEraser;
        case PencilTap::undo:     return TapDoes::undo;
        case PencilTap::nothing:  return TapDoes::nothing;
        case PencilTap::system:   break;
    }

    return byDefault == SystemTap::eraser         ? TapDoes::swapEraser
           : byDefault == SystemTap::previousTool ? TapDoes::swapTools
                                                  : TapDoes::nothing;
}

//==============================================================================
// The one set the app has, and where it is kept. Message thread only.

namespace detail
{
    struct State
    {
        Settings settings;
        juce::PropertiesFile* file = nullptr;
    };

    inline State& state()
    {
        static State s;
        return s;
    }

    // As they are written in the settings file, in the enum's order.
    inline constexpr const char* penDragKey = "touchPenDrag";
    inline constexpr const char* penDragNames[] = { "view", "draw", "range" };
    inline constexpr const char* holdKey = "touchHold";
    inline constexpr const char* holdNames[] = { "delete", "menu" };
    inline constexpr const char* pencilDragKey = "pencilDrag";
    inline constexpr const char* pencilDragNames[] = { "tool", "draw", "finger" };

    inline constexpr const char* pencilTapKey = "pencilDoubleTap";
    inline constexpr const char* pencilTapNames[] = { "system", "select", "eraser", "undo", "nothing" };

    // A name this version does not know -- a newer one's -- is the default.
    template <typename Choice, size_t size>
    void read (const juce::PropertiesFile& file, const char* key, const char* const (&names)[size], Choice& choice)
    {
        const auto stored = file.getValue (key);

        for (size_t i = 0; i < size; ++i)
            if (stored == names[i])
                choice = (Choice) i;
    }

    // Only what differs from the default is kept, as with the shortcuts.
    template <typename Choice, size_t size>
    void write (juce::PropertiesFile& file, const char* key, const char* const (&names)[size], Choice choice, Choice byDefault)
    {
        if (choice == byDefault)
            file.removeValue (key);
        else
            file.setValue (key, names[(size_t) choice]);
    }
}

inline const Settings& current()  { return detail::state().settings; }

inline void set (const Settings& wanted)
{
    using namespace detail;
    state().settings = wanted;

    if (auto* file = state().file)
    {
        const Settings byDefault;
        write (*file, penDragKey, penDragNames, wanted.penDrag, byDefault.penDrag);
        write (*file, holdKey, holdNames, wanted.hold, byDefault.hold);
        write (*file, pencilDragKey, pencilDragNames, wanted.pencilDrag, byDefault.pencilDrag);
        write (*file, pencilTapKey, pencilTapNames, wanted.pencilTap, byDefault.pencilTap);
    }
}

// Takes over what the file says, and keeps every change in it from here on.
// Null lets go of it.
inline void attachTo (juce::PropertiesFile* file)
{
    using namespace detail;
    state().file = file;

    if (file == nullptr)
        return;

    Settings stored;
    read (*file, penDragKey, penDragNames, stored.penDrag);
    read (*file, holdKey, holdNames, stored.hold);
    read (*file, pencilDragKey, pencilDragNames, stored.pencilDrag);
    read (*file, pencilTapKey, pencilTapNames, stored.pencilTap);
    state().settings = stored;
}

} // namespace carve::app::touchsettings

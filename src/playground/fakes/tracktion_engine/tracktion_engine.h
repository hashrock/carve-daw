#pragma once

// NOT tracktion. The UI playground's stand-in for <tracktion_engine/tracktion_engine.h>:
// the handful of tracktion types that a few of the app's UI headers name, with
// just the members those headers call, so the headers compile and their
// components draw without the engine. See docs/ui-playground.md ("フェイク
// tracktion").
//
// Only carve-playground sees this file (its include path lists
// src/playground/fakes before src). carve, carve-tests and the rest compile
// against the real engine and never find it.
//
// What is here, and who needs it:
//   SafeSelectable                         DrumPadGrid.h, InstrumentFxPanels.h
//   Plugin (an empty base)                 InstrumentFxPanels.h
//
// A header that names anything else fails to compile here: add the member
// (doing nothing, or what a story needs to show a state), or leave the
// component out of the playground. The members follow tracktion's names and
// signatures so the app's code reads the same against either.

#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace tracktion
{
inline namespace engine
{
    //==========================================================================
    // Nothing but a base to cast from: a panel that is a template on its
    // plugin type (InstrumentFxPanels.h) holds it as a te::Plugin and casts
    // back, so a story's stand-in plugin derives from this.
    class Plugin
    {
    public:
        virtual ~Plugin() = default;
    };

    //==========================================================================
    // A pointer to something a story owns, outliving nothing: the story keeps
    // the object alive for as long as the component that points at it.
    template <typename Type>
    class SafeSelectable
    {
    public:
        SafeSelectable() = default;
        SafeSelectable (Type* o) : object (o) {}
        SafeSelectable& operator= (Type* o)  { object = o; return *this; }

        Type* get() const         { return object; }
        Type* operator->() const  { return object; }
        explicit operator bool() const  { return object != nullptr; }
        bool operator== (std::nullptr_t) const  { return object == nullptr; }
        bool operator!= (std::nullptr_t) const  { return object != nullptr; }

    private:
        Type* object = nullptr;
    };
}
} // namespace tracktion

// The app's headers say te:: and get the alias from whichever carve header
// got there first (EngineSetup.h, a plugin's header); some of those are not
// in the playground, so it is here too.
namespace te = tracktion;

#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// The app's accent: what is lit, on, chosen or being dropped, and the notes
// in the piano roll. The user picks it in Settings (AccentSettings.h); it
// starts as the orange the app was drawn in.
//
// So it is a function to ask, not a constant to copy. What is painted asks
// each time it paints, and follows by itself. What is handed to a JUCE widget
// with setColour is a copy the widget keeps, so that goes through
// setAccentColour below, which remembers to hand it over again.
//
// Not the accent, though they look like the default one: a colour that means
// something of its own -- a warning, Mute, the hot part of a meter, one band
// of several -- stays as it is whatever the accent.
//
// Message thread only.
namespace palette
{
    constexpr juce::uint32 defaultAccent = 0xffe0a24f;

    namespace detail
    {
        inline juce::Colour& currentAccent()
        {
            static juce::Colour colour { defaultAccent };
            return colour;
        }
    } // namespace detail

    inline juce::Colour accent()  { return detail::currentAccent(); }

    // The deeper of the app's two oranges: the notes, the transport, the
    // tools of the playlist and the piano roll. The default pair was picked
    // by eye; another accent's is the same hue, more saturated.
    inline juce::Colour strongAccent()
    {
        return accent() == juce::Colour (defaultAccent) ? juce::Colour (0xffe08a3c)
                                                        : accent().withMultipliedSaturation (1.13f);
    }

    // A lit fill that sits back, and the words on it.
    inline juce::Colour dimAccent()   { return accent().withMultipliedSaturation (1.2f).withMultipliedBrightness (0.616f); }
    inline juce::Colour paleAccent()  { return accent().interpolatedWith (juce::Colours::white, 0.5f); }

    // Words and symbols on a fill: the dark ink given, unless the fill is too
    // dark to read it on, and then a light one. The accent can be anything.
    inline juce::Colour inkOn (juce::Colour fill, juce::Colour darkInk)
    {
        auto linear = [] (float c) { return c <= 0.04045f ? c / 12.92f : std::pow ((c + 0.055f) / 1.055f, 2.4f); };
        const auto luminance = 0.2126f * linear (fill.getFloatRed()) + 0.7152f * linear (fill.getFloatGreen())
                             + 0.0722f * linear (fill.getFloatBlue());

        // Where black and white contrast with it equally (WCAG).
        return luminance > 0.179f ? darkInk : juce::Colour (0xfff0f0f4);
    }

    inline juce::Colour onAccent()        { return inkOn (accent(), juce::Colour (0xff1c1c20)); }
    inline juce::Colour onStrongAccent()  { return inkOn (strongAccent(), juce::Colours::black); }
} // namespace palette

//==============================================================================
// For what holds copies of the accent and is not a component: a LookAndFeel.
class AccentListener
{
public:
    virtual ~AccentListener() = default;
    virtual void accentChanged() = 0;
};

// Which accent-derived colour: palette::accent, or a lambda capturing nothing.
using AccentSource = juce::Colour (*)();

namespace detail
{
    struct AccentBinding
    {
        juce::Component::SafePointer<juce::Component> component;
        int colourId;
        AccentSource source;
    };

    // Held here rather than found by walking the windows: a component not in
    // one at the moment (a panel put away) has to follow too.
    struct AccentBindings
    {
        std::vector<AccentBinding> bindings;
        size_t sweepAt = 256;   // when to drop the ones whose component has gone

        void sweep()
        {
            std::erase_if (bindings, [] (const auto& b) { return b.component == nullptr; });
            sweepAt = std::max<size_t> (256, bindings.size() * 2);
        }
    };

    inline AccentBindings& accentBindings()
    {
        static AccentBindings held;
        return held;
    }

    inline juce::ListenerList<AccentListener>& accentListeners()
    {
        static juce::ListenerList<AccentListener> listeners;
        return listeners;
    }
} // namespace detail

// Stops a colour following the accent. What it was last set to stays.
inline void clearAccentColour (juce::Component& component, int colourId)
{
    std::erase_if (detail::accentBindings().bindings,
                   [&] (const auto& b) { return b.component == &component && b.colourId == colourId; });
}

// component.setColour with a colour made from the accent, kept up with it.
inline void setAccentColour (juce::Component& component, int colourId, AccentSource source)
{
    clearAccentColour (component, colourId);

    auto& held = detail::accentBindings();

    if (held.bindings.size() >= held.sweepAt)
        held.sweep();

    held.bindings.push_back ({ &component, colourId, source });
    component.setColour (colourId, source());
}

// Changes the accent, everywhere and at once.
inline void setAccent (juce::Colour colour)
{
    colour = colour.withAlpha (1.0f);

    if (colour == palette::accent())
        return;

    palette::detail::currentAccent() = colour;
    detail::accentListeners().call ([] (AccentListener& l) { l.accentChanged(); });

    auto& held = detail::accentBindings();
    held.sweep();

    // By index: a component told its colour changed may bind another.
    for (size_t i = 0; i < held.bindings.size(); ++i)
    {
        const auto binding = held.bindings[i];

        if (auto* component = binding.component.getComponent())
            component->setColour (binding.colourId, binding.source());
    }

    auto& desktop = juce::Desktop::getInstance();

    for (int i = desktop.getNumComponents(); --i >= 0;)
        desktop.getComponent (i)->repaint();
}

//==============================================================================
// In the app's settings file. Absent for the default, so that a default
// changed in a later version reaches whoever never picked one.
inline constexpr const char* accentSettingKey = "accentColour";

inline juce::String accentSettingValue (juce::Colour colour)
{
    return colour == juce::Colour (palette::defaultAccent) ? juce::String() : colour.toDisplayString (false);
}

// Anything but six hex digits is the default.
inline juce::Colour accentFromSetting (const juce::String& value)
{
    if (value.length() != 6 || ! value.containsOnly ("0123456789abcdefABCDEF"))
        return juce::Colour (palette::defaultAccent);

    return juce::Colour ((juce::uint32) value.getHexValue32()).withAlpha (1.0f);
}

} // namespace carve::app

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// What takes the app's other windows in on a touch screen (WindowTabs); null
// on the desktop. An interface, so that the windows need not link it.
struct WindowHost
{
    virtual ~WindowHost() = default;
    virtual void adopt (juce::DocumentWindow&) = 0;
    virtual void show (juce::DocumentWindow*) = 0;

    // The whole screen rather than the place under the tabs, and back.
    virtual void setCoversScreen (juce::DocumentWindow&, bool) = 0;
    virtual bool coversScreen (const juce::DocumentWindow&) const = 0;
};

inline WindowHost*& windowHost()
{
    static WindowHost* host = nullptr;
    return host;
}

// For a window that is open already and is asked for again. Under tabs it may
// be hidden behind another, where toFront alone does nothing.
inline void bringForward (juce::DocumentWindow& window)
{
    if (auto* host = windowHost())
        host->show (&window);
    else
        window.toFront (true);
}

} // namespace carve::app

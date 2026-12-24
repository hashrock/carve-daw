#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "WindowHost.h"

namespace carve::app
{

// A touch screen's windows: the mixer, export, settings and the rest, which on
// the desktop float over the main window. A floating one there covers what is
// under it and is moved about with a finger, so each takes one place in the main
// window's layout instead (setWindowArea), and this row of tabs lists what is
// open: the song first, then every window with a cross to close it by. One is up
// at a time; the others are hidden, not closed, and come back as they were left.
//
// The windows themselves know nothing of it. They all pass through
// useSystemTitleBar, which hands them over (WindowHost).
class WindowTabs final : public juce::Component,
                              public WindowHost,
                              private juce::ComponentListener,
                              private juce::AsyncUpdater
{
public:
    WindowTabs();
    ~WindowTabs() override;

    static constexpr int preferredHeight = 44;

    // Where the windows go, in screen coordinates.
    void setWindowArea (juce::Rectangle<int>);

    bool hasWindows() const;   // so whether the row is there at all

    // Whether a window is up, rather than the song.
    bool isWindowUp() const  { return current != nullptr; }

    // Which is up changed, or the row came or went.
    std::function<void()> onWindowsChanged;

    void adopt (juce::DocumentWindow&) override;
    void show (juce::DocumentWindow*) override;   // null for the song
    void setCoversScreen (juce::DocumentWindow&, bool) override;
    bool coversScreen (const juce::DocumentWindow& window) const override  { return covering == &window; }

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Entry
    {
        juce::DocumentWindow* window;   // taken out in componentBeingDeleted
        bool opened = false;            // has been on screen: some are made before they are shown
    };

    struct Tab;

    void componentVisibilityChanged (juce::Component&) override;
    void componentMovedOrResized (juce::Component&, bool moved, bool resized) override;
    void componentNameChanged (juce::Component&) override;
    void componentBeingDeleted (juce::Component&) override;
    void handleAsyncUpdate() override;

    Entry* entryFor (const juce::Component&);
    void updateSelection();
    juce::Rectangle<int> placeFor (const juce::DocumentWindow*) const;

    std::vector<Entry> entries;
    juce::DocumentWindow* current = nullptr;   // null for the song
    juce::Rectangle<int> windowArea;
    juce::DocumentWindow* covering = nullptr;  // the one that has the whole screen, if any
    bool arranging = false;   // what the windows report then is our own doing

    juce::Component row;
    juce::Viewport viewport;
    std::vector<std::unique_ptr<Tab>> tabs;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WindowTabs)
};

} // namespace carve::app

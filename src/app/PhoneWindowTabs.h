#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "PhoneScreen.h"

namespace carve::app
{

// A phone's windows: the mixer, export, settings and the rest, which on wider
// screens float over the main window. Here a floating one covers half of what
// is under it and hangs off the edge, so each takes the whole screen between
// this row of tabs and the transport, and the tabs list what is open: the
// song first, then every window with a cross to close it by. One is up at a
// time; the others are hidden, not closed, and come back as they were left.
//
// The windows themselves know nothing of it. They all pass through
// useSystemTitleBar, which hands them over (PhoneWindowHost).
class PhoneWindowTabs final : public juce::Component,
                              public PhoneWindowHost,
                              private juce::ComponentListener,
                              private juce::AsyncUpdater
{
public:
    PhoneWindowTabs();
    ~PhoneWindowTabs() override;

    static constexpr int preferredHeight = 44;

    // On, takes over the windows already open; off, gives them all back
    // their title bars and floating places.
    void setActive (bool);

    // Where the windows go, in screen coordinates.
    void setWindowArea (juce::Rectangle<int>);

    bool hasWindows() const;   // so whether the row is there at all

    // A window opened or closed: the row came or went.
    std::function<void()> onWindowsChanged;

    void adopt (juce::DocumentWindow&) override;
    void show (juce::DocumentWindow*) override;   // null for the song

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Entry
    {
        juce::DocumentWindow* window;    // taken out in componentBeingDeleted
        juce::Rectangle<int> floating;   // where it was when it was taken over
        bool opened = false;             // has been on screen: some are made before they are shown
    };

    struct Tab;

    void componentVisibilityChanged (juce::Component&) override;
    void componentMovedOrResized (juce::Component&, bool moved, bool resized) override;
    void componentNameChanged (juce::Component&) override;
    void componentBeingDeleted (juce::Component&) override;
    void handleAsyncUpdate() override;

    Entry* entryFor (const juce::Component&);
    void updateSelection();

    std::vector<Entry> entries;
    juce::DocumentWindow* current = nullptr;   // null for the song
    juce::Rectangle<int> windowArea;
    bool active = false;
    bool arranging = false;   // what the windows report then is our own doing

    juce::Component row;
    juce::Viewport viewport;
    std::vector<std::unique_ptr<Tab>> tabs;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PhoneWindowTabs)
};

} // namespace carve::app

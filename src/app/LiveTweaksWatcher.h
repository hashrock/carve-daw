#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "base/LiveTweaks.h"

namespace carve::app
{
// What makes LIVE() live (src/base/LiveTweaks.h): polls the source files the
// LIVE() call sites came from and, when a saved value differs, lays out and
// repaints every window. Made once at startup, on the message thread, by an
// app that wants it (the app, the playground). Without CARVE_LIVE_TWEAKS it
// does nothing at all.
//
// A timer and modification times rather than an OS file watcher: a handful of
// stat() calls every 300 ms is nothing, and it is the same on every platform.
class LiveTweaksWatcher : private juce::Timer
{
public:
    // sourceRoot: the checkout, where the relative __FILE__ paths are looked
    // for (see Registry::setSourceRoot).
    explicit LiveTweaksWatcher (const juce::File& sourceRoot)
    {
       #if CARVE_LIVE_TWEAKS
        auto& tweaks = live::registry();
        tweaks.setSourceRoot (sourceRoot);
        tweaks.setMessageThread (juce::Thread::getCurrentThreadId());
        startTimer (300);
       #else
        juce::ignoreUnused (sourceRoot);
       #endif
    }

    ~LiveTweaksWatcher() override { stopTimer(); }

    // Every window, as JUCE's own LiveConstantEditor does after a change:
    // layout reads the new values in resized(), drawing in paint().
    static void refreshAllWindows()
    {
        juce::Array<juce::Component*> done;
        auto& desktop = juce::Desktop::getInstance();

        for (auto i = desktop.getNumComponents(); --i >= 0;)
            if (auto* c = desktop.getComponent (i))
                refresh (c, done);
    }

private:
    void timerCallback() override
    {
        if (live::registry().poll())
            refreshAllWindows();
    }

    static void refresh (juce::Component::SafePointer<juce::Component> c, juce::Array<juce::Component*>& done)
    {
        if (c == nullptr || ! c->isVisible() || done.contains (c.getComponent()))
            return;

        done.add (c.getComponent());
        c->resized();

        // resized() may have rebuilt the children, or deleted c itself.
        for (auto i = c != nullptr ? c->getNumChildComponents() : 0; --i >= 0;)
        {
            if (c == nullptr)
                return;

            if (i < c->getNumChildComponents())
                refresh (c->getChildComponent (i), done);
        }

        if (c != nullptr)
            c->repaint();
    }
};
} // namespace carve::app

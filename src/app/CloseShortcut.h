#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// Cmd+W, and Close in the Mac's menu bar: the window in front, as its own
// close button does -- the mixer, an effect, a flipbook, the settings -- and
// the song when that is the main window.
//
// Heard at each window itself, once nothing inside it has taken the key. Not
// among MainComponent's other shortcuts: several windows pass it the keys they
// have no use for, and Cmd+W over the mixer would have closed the song.
class CloseShortcut final : private juce::FocusChangeListener,
                            private juce::KeyListener
{
public:
    // `main`: the component the main window shows.
    CloseShortcut (const juce::Component& main, std::function<void()> closeSong)
        : mainContent (main), onCloseSong (std::move (closeSong))
    {
        juce::Desktop::getInstance().addFocusChangeListener (this);
    }

    ~CloseShortcut() override
    {
        juce::Desktop::getInstance().removeFocusChangeListener (this);

        for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
            juce::TopLevelWindow::getTopLevelWindow (i)->removeKeyListener (this);
    }

    // `window`, or the song with none (no window of the app is in front).
    void close (juce::Component* window)
    {
        if (window == nullptr || window == &mainContent || window->isParentOf (&mainContent))
            onCloseSong();
        else if (auto* other = dynamic_cast<juce::DocumentWindow*> (window))
            other->closeButtonPressed();

        // Anything else is a question or a menu, which is answered, not closed.
    }

    void closeFrontWindow()  { close (juce::TopLevelWindow::getActiveTopLevelWindow()); }

    bool keyPressed (const juce::KeyPress& key, juce::Component* window) override
    {
        if (key != juce::KeyPress ('w', juce::ModifierKeys::commandModifier, 0))
            return false;

        close (window);
        return true;
    }

private:
    // Each window there is by now: a new one takes the focus as it opens.
    // Adding to one that has this already does nothing.
    void globalFocusChanged (juce::Component*) override
    {
        for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
            juce::TopLevelWindow::getTopLevelWindow (i)->addKeyListener (this);
    }

    const juce::Component& mainContent;
    const std::function<void()> onCloseSong;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CloseShortcut)
};

} // namespace carve::app

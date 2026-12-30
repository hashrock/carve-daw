// Return and Home go back to the start of the song (MainComponent::
// handleGlobalKey) whatever was clicked last: they have to get past the
// transport bar's buttons and the playlist's viewport to be heard there.

#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "app/PianoRollWindow.h"
#include "app/PlaylistComponent.h"
#include "app/ReturnToStartKeys.h"
#include "app/TransportBar.h"
#include "WindowlessPeer.h"

using namespace carve;
using namespace carve::app;

namespace
{
// The main window as far as its keys go: a window that can have the focus, and
// hears what nothing inside it took.
struct Window : test::WindowlessComponent
{
    struct Peer : test::WindowlessPeer
    {
        using WindowlessPeer::WindowlessPeer;
        bool isFocused() const override  { return true; }
    };

    Window()
    {
        setWantsKeyboardFocus (true);
        // Where the machine's own pointer never is: a button let go of asks
        // where that is, not where the test's is (WindowlessPeer.h). With it
        // over the logo, the press was a click, and the File menu that opened
        // took the keys of the buttons after it.
        setBounds (-30000, -30000, 1200, 400);
    }

    ~Window() override  { removeFromDesktop(); }

    void open()
    {
        setVisible (true);
        addToDesktop (0);
        REQUIRE (isShowing());
    }

    juce::ComponentPeer* createNewPeer (int, void*) override  { return new Peer (*this); }

    bool keyPressed (const juce::KeyPress& key) override
    {
        heard.push_back (key);
        return true;
    }

    void mouse (juce::Point<float> at, bool down)
    {
        getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, at,
                                     juce::ModifierKeys (down ? juce::ModifierKeys::leftButtonModifier : 0),
                                     0.0f, 0.0f, ++time);
    }

    // Pressed, and let go of somewhere else: the focus moves on the press, and
    // what a button does is not what is asked here.
    void press (juce::Component& target)
    {
        const auto at = getLocalPoint (&target, target.getLocalBounds().getCentre().toFloat());
        mouse (at, false);
        mouse (at, true);
        mouse ({ 600.0f, 390.0f }, true);
        mouse ({ 600.0f, 390.0f }, false);
    }

    bool hears (int keyCode)
    {
        heard.clear();
        getPeer()->handleKeyPress (juce::KeyPress (keyCode));
        return heard.size() == 1 && heard.front() == juce::KeyPress (keyCode);
    }

    std::vector<juce::KeyPress> heard;
    juce::int64 time = juce::Time::currentTimeMillis();
};

template <typename Type>
Type* findIn (juce::Component& parent)
{
    for (auto* child : parent.getChildren())
    {
        if (auto* found = dynamic_cast<Type*> (child))
            return found;

        if (auto* found = findIn<Type> (*child))
            return found;
    }

    return nullptr;
}

void addButtonsIn (juce::Component& parent, std::vector<juce::Button*>& found)
{
    for (auto* child : parent.getChildren())
    {
        if (auto* button = dynamic_cast<juce::Button*> (child))
            found.push_back (button);

        addButtonsIn (*child, found);
    }
}
} // namespace

TEST_CASE ("Return after a click on any of the transport bar's buttons is the window's", "[return-to-start]")
{
    juce::UndoManager undo;
    TransportBar bar { model::Song::create ("Untitled"), undo };
    Window window;
    window.addAndMakeVisible (bar);
    bar.setVideoAvailable (true);
    bar.setBounds (0, 0, window.getWidth(), TransportBar::preferredHeight);

    // The main window places the strip under the bar.
    auto& strip = bar.getTransportStrip();
    window.addAndMakeVisible (strip);
    strip.setBounds (0, bar.getBottom(), window.getWidth(), bar.getTransportStripHeight (window.getWidth()));
    window.open();

    std::vector<juce::Button*> buttons;
    addButtonsIn (bar, buttons);
    addButtonsIn (strip, buttons);
    int pressed = 0;

    for (auto* button : buttons)
    {
        // Capture, Record and the like wait for something to do; a disabled
        // button takes no focus.
        button->setEnabled (true);

        if (! button->isShowing() || button->getBounds().isEmpty())
            continue;

        INFO ("button \"" << button->getButtonText() << "\" " << button->getTooltip());
        window.press (*button);
        CHECK (juce::Component::getCurrentlyFocusedComponent() == button);
        CHECK (window.hears (juce::KeyPress::returnKey));
        CHECK (window.hears (juce::KeyPress::homeKey));
        ++pressed;
    }

    CHECK (pressed >= 16);   // the bar's own and the strip's, less what only a phone shows
}

TEST_CASE ("Return still presses a button that Tab went to", "[return-to-start]")
{
    Window window;
    LeavesReturn<juce::TextButton> first { "First" }, second { "Second" };
    window.addAndMakeVisible (first);
    window.addAndMakeVisible (second);
    first.setBounds (0, 0, 100, 40);
    second.setBounds (100, 0, 100, 40);
    window.open();

    window.press (second);
    CHECK (window.hears (juce::KeyPress::returnKey));

    window.press (first);
    first.moveKeyboardFocusToSibling (true);
    REQUIRE (second.hasKeyboardFocus (false));
    CHECK_FALSE (window.hears (juce::KeyPress::returnKey));
}

TEST_CASE ("Home after a click on the playlist is the window's, and does not scroll it", "[return-to-start]")
{
    juce::UndoManager undo;
    auto song = model::Song::create ("Test");

    for (int i = 0; i < 30; ++i)
        song.addGenerator ("Synth", model::Generator::synthType, nullptr);

    PlaylistComponent playlist { undo };
    LeavesHomeViewport viewport;
    Window window;
    viewport.setViewedComponent (&playlist, false);
    viewport.setBounds (window.getLocalBounds());
    window.addAndMakeVisible (viewport);
    playlist.setSong (song);
    window.open();

    // The bar's own place: the viewport follows it in a message.
    const auto scrolledTo = [&viewport] { return viewport.getVerticalScrollBar().getCurrentRangeStart(); };
    REQUIRE (viewport.isVerticalScrollBarShown());
    viewport.setViewPosition (0, 100);
    playlist.grabKeyboardFocus();
    REQUIRE (playlist.hasKeyboardFocus (false));

    CHECK (window.hears (juce::KeyPress::homeKey));
    CHECK (window.hears (juce::KeyPress::returnKey));
    CHECK (juce::exactlyEqual (scrolledTo(), 100.0));

    // The other keys still scroll.
    CHECK_FALSE (window.hears (juce::KeyPress::pageDownKey));
    CHECK (scrolledTo() > 100.0);
}

TEST_CASE ("Home after a click on the piano roll is the window's, and does not scroll it", "[return-to-start]")
{
    juce::UndoManager undo;
    auto song = model::Song::create ("Test");
    auto pattern = song.addGenerator ("Synth", model::Generator::synthType, nullptr).addPattern ("A", 4.0, nullptr);

    PianoRollContent editor { undo };
    Window window;
    window.addAndMakeVisible (editor);
    editor.setBounds (window.getLocalBounds());
    editor.setPattern (pattern);
    window.open();

    auto* roll = findIn<PianoRollComponent> (editor);
    REQUIRE (roll != nullptr);
    auto* viewport = roll->findParentComponentOfClass<juce::Viewport>();
    REQUIRE (viewport != nullptr);
    REQUIRE (viewport->isVerticalScrollBarShown());

    viewport->setViewPosition (0, 100);
    roll->grabKeyboardFocus();
    REQUIRE (roll->hasKeyboardFocus (false));

    CHECK (window.hears (juce::KeyPress::homeKey));
    CHECK (window.hears (juce::KeyPress::returnKey));
    CHECK (juce::exactlyEqual (viewport->getVerticalScrollBar().getCurrentRangeStart(), 100.0));
}

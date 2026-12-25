// Settings > Editing: its list is scrolled by a finger that lands on its
// buttons, and a scroll is no click.

#include <catch2/catch_test_macros.hpp>

#include <functional>

#include "app/EditingSettings.h"
#include "app/Localisation.h"
#include "app/PhoneScreen.h"
#include "app/Shortcuts.h"
#include "app/TouchSettings.h"

using namespace carve::app;
using shortcuts::Command;

namespace
{
// The shortcuts are one set for the process: put back after each test.
struct Defaults
{
    Defaults()   { shortcuts::attachTo (nullptr); shortcuts::restoreDefaults(); }
    ~Defaults()  { shortcuts::restoreDefaults(); }
};

template <typename Type>
Type* find (juce::Component& parent, const std::function<bool (Type&)>& wanted)
{
    for (auto* child : parent.getChildren())
    {
        if (auto* c = dynamic_cast<Type*> (child); c != nullptr && wanted (*c))
            return c;

        if (auto* c = find<Type> (*child, wanted))
            return c;
    }

    return nullptr;
}

struct Page
{
    Page()
    {
        page.setSize (560, 400);
        list = find<juce::Viewport> (page, [] (juce::Viewport&) { return true; });
        const auto name = TRANS (shortcuts::definitionOf (Command::record).name);
        key = find<juce::TextButton> (page, [&] (juce::TextButton& b) { return b.getTitle() == name; });
        remove = find<juce::TextButton> (page, [] (juce::TextButton& b) { return b.getTitle() == TRANS ("Remove the key"); });
        REQUIRE (list != nullptr);
        REQUIRE (key != nullptr);
        REQUIRE (remove != nullptr);
    }

    // A press and a lift on the button, the list moved by so much between them.
    void press (juce::Component& button, int scrolledBy)
    {
        const auto now = juce::Time::getCurrentTime();
        const auto at = button.getLocalBounds().toFloat().getCentre();
        const juce::MouseEvent e { juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                   0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &button, &button, now, at, now, 1, scrolledBy != 0 };
        button.mouseDown (e);
        list->setViewPosition (0, list->getViewPositionY() + scrolledBy);
        button.mouseUp (e);
    }

    Defaults defaults;
    EditingSettings page;
    juce::Viewport* list = nullptr;
    juce::TextButton* key = nullptr;      // Record's, the first row
    juce::TextButton* remove = nullptr;   // the first row's too
};
} // namespace

TEST_CASE ("Scrolling the shortcuts by a row's buttons presses neither", "[shortcuts]")
{
    Page p;

    p.press (*p.remove, 60);
    REQUIRE (p.list->getViewPositionY() == 60);
    CHECK (shortcuts::keyFor (Command::record).isValid());

    p.press (*p.key, 60);
    CHECK_FALSE (p.key->getToggleState());   // not waiting for a key
}

TEST_CASE ("A tap on a row's buttons works them", "[shortcuts]")
{
    Page p;

    p.press (*p.key, 0);
    CHECK (p.key->getToggleState());
    p.press (*p.key, 0);
    CHECK_FALSE (p.key->getToggleState());

    p.press (*p.remove, 0);
    CHECK_FALSE (shortcuts::keyFor (Command::record).isValid());
}

TEST_CASE ("The touch screen's page says what a finger does, and puts it back", "[shortcuts]")
{
    using namespace carve::app::touchsettings;
    const Defaults defaults;
    set ({ PenDrag::draw, Hold::menu, PencilDrag::finger, PencilTap::undo });
    EditingSettings page (true);
    const auto shows = [&page] (const char* text)
    {
        return find<juce::TextButton> (page, [&] (juce::TextButton& b) { return b.getButtonText() == TRANS (text); }) != nullptr;
    };

    CHECK (shows ("Draws"));
    CHECK (shows ("Opens a menu"));
    CHECK (shows ("Same as a finger"));
    CHECK (shows ("Undoes"));

    auto* restore = find<juce::TextButton> (page, [] (juce::TextButton& b) { return b.getButtonText() == TRANS ("Restore Defaults"); });
    REQUIRE (restore != nullptr);
    restore->onClick();
    CHECK (current() == Settings());
    CHECK (shows ("Moves the view"));
    CHECK (shows ("Deletes it at once"));
    CHECK (shows ("Follows the tool"));
    CHECK (shows ("As set for the iPad"));

    // A phone has no pencil to set.
    const auto pencil = [&page]
    {
        return find<juce::TextButton> (page, [] (juce::TextButton& b) { return b.getTitle() == TRANS ("Drag with an Apple Pencil"); })->isVisible();
    };

    CHECK (pencil());
    juce::Component phone;
    phoneWindow() = &phone;
    page.resized();
    CHECK_FALSE (pencil());
    phoneWindow() = nullptr;
}

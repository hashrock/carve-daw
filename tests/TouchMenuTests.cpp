// Menus worked with a finger (PopupMenu::setOptimisedForTouch, from
// patches/juce-popup-menu-for-touch.patch): a tap picks, a drag scrolls and
// picks nothing, and a long menu leaves room to tap beside it. The presses go
// through a window's peer, as the system's do.

#include <optional>

#include <catch2/catch_test_macros.hpp>

#include "MessagePump.h"
#include "WindowlessPeer.h"
#include "app/MenuRise.h"

namespace
{
    struct ShownMenu
    {
        explicit ShownMenu (int numItems, bool submenuFirst = false, bool openedUnderFinger = false)
        {
            juce::PopupMenu::setOptimisedForTouch (true);
            window.setBounds (0, 0, 360, 600);
            window.setVisible (true);
            window.addToDesktop (0);

            if (openedUnderFinger)
                touch ({ 100.0f, 300.0f }, true);

            juce::PopupMenu menu;
            if (submenuFirst)
            {
                juce::PopupMenu inner;
                inner.addItem (1000, "Inside");
                menu.addSubMenu ("More", inner);
            }

            for (int i = 1; i <= numItems; ++i)
                menu.addItem (i, "Item " + juce::String (i));

            menu.showMenuAsync (juce::PopupMenu::Options().withParentComponent (&window).withStandardItemHeight (40)
                                    .withTargetScreenArea ({ 0, 599, 1, 1 }),
                                [this] (int chosen) { result = chosen; });

            // A menu does not take a release in its first quarter of a second.
            juce::Thread::sleep (260);
        }

        ~ShownMenu()
        {
            touch (last, false);
            juce::PopupMenu::dismissAllActiveMenus();
            carve::test::deliverMessages();
            juce::PopupMenu::setOptimisedForTouch (false);
        }

        void touch (juce::Point<float> at, bool down)
        {
            last = at;
            window.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, at,
                                                down ? juce::ModifierKeys::leftButtonModifier : 0, 0.0f, 0.0f,
                                                juce::Time::currentTimeMillis());
        }

        void tap (juce::Point<float> at)
        {
            touch (at, true);
            touch (at.translated (2.0f, 3.0f), true);   // no finger is quite still
            touch (at.translated (2.0f, 3.0f), false);
        }

        void drag (juce::Point<float> from, float dy)
        {
            touch (from, true);
            for (int i = 1; i <= 20; ++i)
                touch (from.translated (0.0f, dy * (float) i / 20.0f), true);
            juce::Thread::sleep (100);   // stopped before it lifts: no glide
            touch (from.translated (0.0f, dy), false);
        }

        juce::Component* menuWindow() const  { return window.getChildComponent (0); }

        // Where the menu's nth line is, scrolled as it is.
        juce::Point<float> line (int index) const
        {
            auto* menu = menuWindow();
            return window.getLocalArea (menu->getChildComponent (index), menu->getChildComponent (index)->getLocalBounds())
                         .getCentre().toFloat();
        }

        bool isOpen() const  { return window.getNumChildComponents() > 0 && menuWindow()->isVisible(); }

        std::optional<int> chosen()
        {
            carve::test::deliverMessages();
            return result;
        }

        carve::test::WindowlessComponent window;
        std::optional<int> result;
        juce::Point<float> last;
    };
}

TEST_CASE ("A tap picks a menu's item", "[touch-menu]")
{
    ShownMenu shown (4);
    REQUIRE (shown.isOpen());
    shown.tap (shown.line (2));
    CHECK (shown.chosen() == 3);
}

TEST_CASE ("A drag scrolls a long menu and picks nothing", "[touch-menu]")
{
    ShownMenu shown (60);
    REQUIRE (shown.isOpen());
    const auto fourth = shown.line (3);

    shown.drag (fourth.translated (0.0f, 100.0f), -120.0f);
    REQUIRE (shown.isOpen());
    CHECK_FALSE (shown.result.has_value());

    // As far as the finger went, but for what it took to tell it from a tap.
    const auto scrolled = fourth.y - shown.line (3).y;
    CHECK (scrolled > 95.0f);
    CHECK (scrolled <= 120.0f);

    // Back past the top: it stops there.
    shown.drag (shown.line (4), 150.0f);
    REQUIRE (shown.isOpen());
    CHECK (shown.line (3) == fourth);

    // And a tap still picks what is under it.
    shown.drag (shown.line (8), -150.0f);
    shown.tap (shown.line (9));
    CHECK (shown.chosen() == 10);
}

TEST_CASE ("A drag over a menu that fits picks nothing either", "[touch-menu]")
{
    ShownMenu shown (4);
    shown.drag (shown.line (0), 80.0f);
    CHECK (shown.isOpen());
    CHECK_FALSE (shown.result.has_value());
}

TEST_CASE ("A long menu leaves room to tap beside it, which closes it", "[touch-menu]")
{
    ShownMenu shown (60);
    REQUIRE (shown.isOpen());
    CHECK (shown.menuWindow()->getHeight() <= 400);

    shown.tap ({ 180.0f, 20.0f });
    CHECK (shown.chosen() == 0);
}

TEST_CASE ("The finger that opened a menu picks nothing as it lifts", "[touch-menu]")
{
    ShownMenu shown (60, false, true);
    REQUIRE (shown.isOpen());
    shown.touch (shown.line (3), true);
    shown.touch (shown.line (4), true);
    shown.touch (shown.line (4), false);
    CHECK (shown.isOpen());
    CHECK_FALSE (shown.result.has_value());

    shown.tap (shown.line (4));
    CHECK (shown.chosen() == 5);
}

TEST_CASE ("A tap opens a submenu", "[touch-menu]")
{
    ShownMenu shown (3, true);
    REQUIRE (shown.window.getNumChildComponents() == 1);
    shown.tap (shown.line (0));
    CHECK (shown.window.getNumChildComponents() == 2);
    CHECK_FALSE (shown.result.has_value());
}

// On JUCE's own timer, as the animator is.
TEST_CASE ("A menu at the bottom comes up from under the edge, and goes down again", "[touch-menu]")
{
    struct Look final : juce::LookAndFeel_V4
    {
        void preparePopupMenuWindow (juce::Component& menu) override  { carve::app::menurise::prepare (menu); }
    };

    const auto runUntil = [] (const std::function<bool()>& done)
    {
        for (int i = 0; i < 1000 && ! done(); ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);

        return done();
    };

    juce::ScopedJuceInitialiser_GUI gui;
    Look look;
    carve::test::WindowlessComponent window;
    window.setBounds (0, 0, 360, 600);
    window.setVisible (true);
    window.addToDesktop (0);

    const auto show = [&] (int bottom)
    {
        juce::PopupMenu menu;
        menu.setLookAndFeel (&look);

        for (int i = 1; i <= 4; ++i)
            menu.addItem (i, "Item " + juce::String (i));

        menu.showMenuAsync (juce::PopupMenu::Options().withParentComponent (&window).withStandardItemHeight (40)
                                .withTargetScreenArea ({ 0, bottom - 1, 1, 1 })
                                .withPreferredPopupDirection (juce::PopupMenu::Options::PopupDirection::upwards),
                            [] (int) {});
        return juce::Component::SafePointer (window.getChildComponent (0));
    };

    SECTION ("at the bottom")
    {
        auto menu = show (600);
        REQUIRE (menu != nullptr);
        CHECK (menu->getY() >= 600);
        REQUIRE (runUntil ([&] { return menu->getBottom() <= 600; }));
        const auto up = menu->getY();

        SECTION ("nothing chosen")
        {
            menu->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
        }

        SECTION ("chosen from")  { menu->exitModalState (2); }

        SECTION ("a line that shows the next level: that is there instead")
        {
            menu->exitModalState (carve::app::menurise::firstStepResult);
            REQUIRE (runUntil ([&] { return menu == nullptr; }));
            CHECK (window.getNumChildComponents() == 0);
            return;
        }

        REQUIRE (runUntil ([&] { return menu == nullptr; }));
        juce::Component::SafePointer picture (window.getChildComponent (0));
        REQUIRE (picture != nullptr);
        REQUIRE (runUntil ([&] { return picture == nullptr || picture->getY() > up; }));
        CHECK (runUntil ([&] { return picture == nullptr; }));
    }

    SECTION ("elsewhere it is just there")
    {
        auto menu = show (400);
        REQUIRE (menu != nullptr);
        CHECK (menu->getBottom() <= 400);
        menu->exitModalState (2);
        REQUIRE (runUntil ([&] { return menu == nullptr; }));
        CHECK (window.getNumChildComponents() == 0);
    }

    SECTION ("nor does it move where the system asks for less of that")
    {
        const juce::ScopedValueSetter<std::function<bool()>> reduced (carve::app::menurise::motionIsReduced(), [] { return true; }, {});
        auto menu = show (600);
        REQUIRE (menu != nullptr);
        CHECK (menu->getBottom() <= 600);
        menu->exitModalState (2);
        REQUIRE (runUntil ([&] { return menu == nullptr; }));
        CHECK (window.getNumChildComponents() == 0);
    }
}

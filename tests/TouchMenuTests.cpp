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
        explicit ShownMenu (int numItems, bool submenuFirst = false, bool openedUnderFinger = false, int menuAtX = 0)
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
                                    .withTargetScreenArea ({ menuAtX, 599, 1, 1 }),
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
    // Of a press outside it, a menu asks whether the pointer is over it, and
    // JUCE answers for a mouse with where the machine's own is: over the menu,
    // it stayed open. So it goes to the side of the window that one is not on.
    // (Not a window off the screen: a menu is only as big as what shows of it.)
    const auto menuAtX = juce::Desktop::getMousePosition().x < 180 ? 359 : 0;
    ShownMenu shown (60, false, false, menuAtX);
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

TEST_CASE ("A menu at the bottom comes up from under the edge, and goes down again", "[touch-menu]")
{
    struct Look final : juce::LookAndFeel_V4
    {
        void preparePopupMenuWindow (juce::Component& menu) override  { carve::app::menurise::prepare (menu); }
    };

    struct Touch
    {
        Touch()   { juce::PopupMenu::setOptimisedForTouch (true); }
        ~Touch()  { juce::PopupMenu::setOptimisedForTouch (false); }
    };

    // What came into the window besides the menu, and how far down it went:
    // written down as it happens, since on a slow machine it can be over
    // before a test gets to look.
    struct Seen final : juce::ComponentListener
    {
        void componentChildrenChanged (juce::Component& parent) override
        {
            for (auto* child : parent.getChildren())
                if (child != menu && child != picture)
                {
                    picture = child;
                    ++pictures;
                    child->addComponentListener (this);
                }
        }

        void componentMovedOrResized (juce::Component& c, bool, bool) override
        {
            if (&c == picture)
                lowest = juce::jmax (lowest, c.getY());
        }

        juce::Component::SafePointer<juce::Component> menu, picture;
        int pictures = 0, lowest = 0;
    };

    const Touch touch;
    Look look;
    Seen seen;
    carve::test::WindowlessComponent window;
    window.setBounds (0, 0, 360, 600);
    window.setVisible (true);
    window.addToDesktop (0);

    // The finger that opened the menu stays down. A menu asks twenty times a
    // second where the pointer is, and closes if it is elsewhere and the app
    // not in front, as a test is not; and for a mouse, all there is on a
    // desktop, JUCE answers with where the machine's own is, whatever was sent
    // to the window. It does not ask about a finger that has yet to lift.
    struct Finger
    {
        explicit Finger (juce::Component& c) : pressed (c)  { send (juce::ModifierKeys::leftButtonModifier); }
        ~Finger()                                           { send (0); }

        void send (int buttons)
        {
            pressed.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, { 100.0f, 100.0f },
                                                 buttons, 0.0f, 0.0f, juce::Time::currentTimeMillis());
        }

        juce::Component& pressed;
    };

    const Finger finger (window);
    auto& animator = juce::Desktop::getInstance().getAnimator();
    juce::Component::SafePointer<juce::Component> menu;
    int startedAt = 0;

    // Shown, and all the way up.
    const auto show = [&] (int bottom)
    {
        juce::PopupMenu items;
        items.setLookAndFeel (&look);

        for (int i = 1; i <= 4; ++i)
            items.addItem (i, "Item " + juce::String (i));

        items.showMenuAsync (juce::PopupMenu::Options().withParentComponent (&window).withStandardItemHeight (40)
                                 .withTargetScreenArea ({ 0, bottom - 1, 1, 1 })
                                 .withPreferredPopupDirection (juce::PopupMenu::Options::PopupDirection::upwards),
                             [] (int) {});
        menu = window.getChildComponent (0);
        startedAt = menu->getY();
        seen.menu = menu;
        window.addComponentListener (&seen);
        animator.cancelAnimation (menu, true);
        carve::test::deliverMessages();
        REQUIRE (menu != nullptr);
    };

    const auto goesDown = [&]
    {
        for (int i = 0; i < 1000 && (menu != nullptr || seen.pictures == 0 || seen.picture != nullptr); ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);

        CHECK (menu == nullptr);
        CHECK (seen.pictures == 1);
        CHECK (seen.picture == nullptr);
        CHECK (seen.lowest >= 600);
    };

    const auto isJustGone = [&]
    {
        carve::test::deliverMessages();
        CHECK (menu == nullptr);
        CHECK (seen.pictures == 0);
    };

    SECTION ("nothing chosen")
    {
        show (600);
        CHECK (startedAt >= 600);
        CHECK (menu->getBottom() <= 600);
        menu->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
        goesDown();
    }

    SECTION ("chosen from")
    {
        show (600);
        menu->exitModalState (2);
        goesDown();
    }

    SECTION ("a line that shows the next level: that is there instead")
    {
        show (600);
        menu->exitModalState (carve::app::menurise::firstStepResult);
        isJustGone();
    }

    SECTION ("elsewhere it is just there")
    {
        show (400);
        CHECK (startedAt == menu->getY());
        CHECK (menu->getBottom() <= 400);
        menu->exitModalState (2);
        isJustGone();
    }

    SECTION ("nor does it move where the system asks for less of that")
    {
        const juce::ScopedValueSetter<std::function<bool()>> reduced (carve::app::menurise::motionIsReduced(), [] { return true; });
        show (600);
        CHECK (startedAt == menu->getY());
        menu->exitModalState (2);
        isJustGone();
    }
}

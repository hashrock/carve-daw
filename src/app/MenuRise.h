#pragma once

#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "MenuLevel.h"

namespace carve::app
{

// A menu along the bottom of a touch screen (menuOptions, and any other that
// ends up there) comes up from under the edge and goes back down, so it is
// seen where it belongs. CarveLookAndFeel sends every menu JUCE makes through
// prepare(); one anywhere else on the screen appears and goes as it did.
namespace menurise
{
    // Up a little slower than down: what comes is to be read, what goes is
    // in the way.
    constexpr int riseMs = 220, fallMs = 160;

    // Results of a walked menu's own lines (TouchUi.h) are this or more: the
    // next level is in the menu's place already, and nothing goes down.
    constexpr int firstStepResult = 0x7ffe0000;

    // Whether the system asks for less movement. The app says (ReducedMotion.h,
    // which not every target that has menus links).
    inline std::function<bool()>& motionIsReduced()
    {
        static std::function<bool()> isReduced;
        return isReduced;
    }

    // Set while a walked menu's next level is made: that one comes in from
    // the side, but goes down like any other.
    inline bool& comesFromTheSide()
    {
        static bool fromTheSide = false;
        return fromTheSide;
    }

    // How far down the menu has to go to be out of sight, or 0 for one that
    // is not along the bottom.
    inline int depthOf (const juce::Component& menu)
    {
        // The home indicator's strip, and the few pixels JUCE keeps clear.
        constexpr int nearTheEdge = 48;

        int bottom = 0;

        if (const auto* parent = menu.getParentComponent())
            bottom = parent->getHeight();
        else if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (menu.getScreenBounds()))
            bottom = display->logicalBounds.toNearestInt().getBottom();

        return bottom - menu.getBottom() <= nearTheEdge ? juce::jmax (0, bottom - menu.getY()) : 0;
    }

    // A picture of a menu, which JUCE deletes as it is chosen from, going
    // down in its place. Deletes itself once it is there, and not after so
    // long: on a busy machine that was with the menu still in sight.
    struct Falling final : juce::Component,
                           private juce::ChangeListener
    {
        explicit Falling (juce::Component& menu)
        {
            const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (menu.getScreenBounds());
            picture = menu.createComponentSnapshot (menu.getLocalBounds(), false, display != nullptr ? (float) display->scale : 1.0f);

            setAccessible (false);
            setWantsKeyboardFocus (false);
            setInterceptsMouseClicks (false, false);
            setAlwaysOnTop (true);
            setBounds (menu.getBounds());

            if (auto* parent = menu.getParentComponent())
                parent->addAndMakeVisible (this);
            else
            {
                addToDesktop (juce::ComponentPeer::windowIsTemporary | juce::ComponentPeer::windowIgnoresKeyPresses
                              | juce::ComponentPeer::windowIgnoresMouseClicks);
                setVisible (true);
                keepMenuAboveWindows (*this);
            }
        }

        ~Falling() override  { animator().removeChangeListener (this); }

        void goDown (int depth)
        {
            animator().animateComponent (this, getBounds().translated (0, depth), 1.0f, fallMs, false, 1.0, 1.0);
            animator().addChangeListener (this);
        }

        void paint (juce::Graphics& g) override  { g.drawImage (picture, getLocalBounds().toFloat()); }

    private:
        static juce::ComponentAnimator& animator()  { return juce::Desktop::getInstance().getAnimator(); }

        // Some animation, this or another, began or ended.
        void changeListenerCallback (juce::ChangeBroadcaster*) override
        {
            if (! animator().isAnimating (this))
                delete this;
        }

        juce::Image picture;
    };

    inline void fall (juce::Component& menu)
    {
        const auto depth = depthOf (menu);

        if (depth == 0)
            return;

        // From wherever it is: it may not have been all the way up.
        (new Falling (menu))->goDown (depth);
    }

    // Sees a menu go: hidden, when nothing was chosen, or chosen from.
    class Watch final : public juce::ModalComponentManager::Callback,
                        private juce::ComponentListener
    {
    public:
        explicit Watch (juce::Component& menuToWatch) : menu (&menuToWatch), look (&menuToWatch.getLookAndFeel())
        {
            menu->addComponentListener (this);
        }

        ~Watch() override
        {
            if (menu != nullptr)
                menu->removeComponentListener (this);
        }

        void modalStateFinished (int result) override  { gone (result < firstStepResult); }

    private:
        void componentVisibilityChanged (juce::Component& c) override
        {
            if (! c.isVisible())
                gone (true);
        }

        void gone (bool falls)
        {
            // JUCE takes the look away from the menus it dismisses all at
            // once: there is no picture of ours to be had.
            if (! std::exchange (isGone, true) && falls && menu != nullptr && &menu->getLookAndFeel() == look)
                fall (*menu);
        }

        juce::Component::SafePointer<juce::Component> menu;
        const juce::LookAndFeel* look;
        bool isGone = false;
    };

    // From LookAndFeel::preparePopupMenuWindow: the menu is where it will be,
    // and not shown yet.
    inline void prepare (juce::Component& menu)
    {
        const auto depth = depthOf (menu);

        if (depth == 0 || (motionIsReduced() && motionIsReduced()()))
            return;

        if (! comesFromTheSide())
        {
            const auto up = menu.getBounds();
            menu.setTopLeftPosition (up.getX(), up.getY() + depth);
            juce::Desktop::getInstance().getAnimator().animateComponent (&menu, up, 1.0f, riseMs, false, 2.0, 0.0);
        }

        // The menu is modal once whoever is showing it returns. The last
        // callback given to it is the first called, while there is still a
        // menu to take a picture of.
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer (&menu)]
        {
            if (safe != nullptr && safe->isVisible() && safe->isCurrentlyModal (false))
                juce::ModalComponentManager::getInstance()->attachCallback (safe, new Watch (*safe));
        });
    }
} // namespace menurise

} // namespace carve::app

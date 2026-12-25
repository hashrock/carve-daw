#pragma once

#include <algorithm>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchSettings.h"

namespace carve::app
{

// An editor's part in a double tap on an Apple Pencil's side: registered for
// as long as this lives, and told what the tap is to do there.
//
// The tap comes with no place on the screen, so it goes to the editor the
// pencil last touched, or, where that was a toolbar or nothing yet, to the one
// in front in the same window. With the pencil last in a window that has none
// (the flipbook's), it does nothing: the tool behind it is not what was meant.
class PencilTapTarget
{
public:
    using Does = touchsettings::TapDoes;

    PencilTapTarget (juce::Component& editorToUse, std::function<void (Does)> onTapToUse)
        : editor (editorToUse), onTap (std::move (onTapToUse))
    {
        all().push_back (this);
    }

    ~PencilTapTarget()  { std::erase (all(), this); }

    // The pencil came down on this, whatever it is.
    static void pencilTouched (juce::Component* component)  { lastTouched() = component; }

    static void tapped (Does does)
    {
        // Halfway through a drag a change of tool or an undo would pull the
        // song out from under it.
        if (does == Does::nothing || juce::Desktop::getInstance().getNumDraggingMouseSources() > 0)
            return;

        if (auto* target = find())
            target->onTap (does);
    }

private:
    static PencilTapTarget* find()
    {
        auto* touched = lastTouched().getComponent();
        const bool known = touched != nullptr && touched->isShowing();
        PencilTapTarget* inFront = nullptr;

        for (auto* target : all())
        {
            if (! target->editor.isShowing())
                continue;

            if (known && (touched == &target->editor || target->editor.isParentOf (touched)))
                return target;

            // The last made is the one in front: the piano roll, over the
            // playlist.
            if (! known || touched->getTopLevelComponent() == target->editor.getTopLevelComponent())
                inFront = target;
        }

        return inFront;
    }

    static std::vector<PencilTapTarget*>& all()
    {
        static std::vector<PencilTapTarget*> targets;
        return targets;
    }

    static juce::Component::SafePointer<juce::Component>& lastTouched()
    {
        static juce::Component::SafePointer<juce::Component> component;
        return component;
    }

    juce::Component& editor;
    std::function<void (Does)> onTap;

    JUCE_DECLARE_NON_COPYABLE (PencilTapTarget)
};

// Hears the taps from the system while it lives, and where the pencil comes
// down. On an iPad only; made elsewhere it is nothing.
#if JUCE_IOS
class PencilTaps : private juce::MouseListener
{
public:
    // In any window that stays on the screen: the main one.
    explicit PencilTaps (juce::Component& window);
    ~PencilTaps() override;

private:
    void mouseDown (const juce::MouseEvent&) override;

    struct Native;
    std::unique_ptr<Native> native;
};
#else
struct PencilTaps
{
    explicit PencilTaps (juce::Component&) {}
};
#endif

} // namespace carve::app

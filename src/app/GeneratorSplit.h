#pragma once

#include <functional>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "GeneratorSplitLayout.h"
#include "IconButton.h"
#include "TouchUi.h"

// The Generator window's frame, apart from what it frames: the tab row, and
// the body that shows the instrument, the piano roll, or both at once. Free
// of tracktion so the playground can show it with stand-ins (stories/
// GeneratorSplit.cpp).

namespace carve::app
{

// What the Generator window's body shows. Split is the two together, the
// instrument above and the roll below, for turning a knob while the notes it
// plays are in sight. It is a setting rather than a tab (Settings, kept under
// generatorSplitSettingKey in the app's settings file): split, the window has
// no tabs at all.
enum class GeneratorView { instrument, pianoRoll, split };

inline constexpr const char* generatorSplitSettingKey = "generatorWindowSplit";

// Whether the split's instrument is closed away (InstrumentRollSplit's Inst
// button), kept beside it so the window opens the way it was left.
inline constexpr const char* generatorInstCollapsedSettingKey = "generatorWindowInstCollapsed";

//==============================================================================
// A tab: the chosen one is cut from the same cloth as the view under it and
// joins it, the others sit back in the header.
class GeneratorTabButton : public juce::Button
{
public:
    GeneratorTabButton (const juce::String& name, Icon iconToShow) : juce::Button (name), icon (iconToShow)
    {
        setWantsKeyboardFocus (false);
        setClickingTogglesState (false);
    }

    static inline const juce::Colour tabFill { 0xff2a2a2f };   // the roll's toolbar

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        const auto selected = getToggleState();
        auto area = getLocalBounds().toFloat();

        if (selected || highlighted || down)
        {
            juce::Path shape;
            shape.addRoundedRectangle (area.getX(), area.getY(), area.getWidth(), area.getHeight() + 4.0f,
                                       6.0f, 6.0f, true, true, false, false);
            g.setColour (selected ? tabFill : juce::Colours::white.withAlpha (down ? 0.1f : 0.05f));
            g.fillPath (shape);

            if (selected)
            {
                g.setColour (juce::Colour (0xff4a4a54));
                g.strokePath (shape, juce::PathStrokeType (1.0f));
                g.setColour (tabFill);
                g.fillRect (area.getX() + 1.0f, area.getBottom() - 1.0f, area.getWidth() - 2.0f, 2.0f);
                g.setColour (juce::Colour (0xffe08a3c));
                g.fillRoundedRectangle (area.getX() + 10.0f, area.getY() + 1.0f, area.getWidth() - 20.0f, 2.0f, 1.0f);
            }
        }

        const auto text = selected ? juce::Colour (0xfff0f0f4) : juce::Colour (highlighted ? 0xffc8c8d0 : 0xff8a8a94);
        const auto font = uiFont (fonts::normal, selected ? juce::Font::bold : juce::Font::plain);
        const auto label = getButtonText();
        const auto textWidth = juce::GlyphArrangement::getStringWidth (font, label);
        constexpr float iconSize = 12.0f, gap = 6.0f;
        const auto x = area.getCentreX() - (iconSize + gap + textWidth) * 0.5f;
        const auto cy = area.getCentreY() + 1.0f;

        g.setColour (text);
        g.fillPath (icons::make (icon, { x, cy - iconSize * 0.5f, iconSize, iconSize }));
        g.setFont (font);
        g.drawText (label, juce::Rectangle<float> (x + iconSize + gap, area.getY(), textWidth + 2.0f, area.getHeight()).translated (0.0f, 1.0f),
                    juce::Justification::centredLeft, false);
    }

private:
    Icon icon;
};

//==============================================================================
// The window's header while it is not split: Inst and Piano Roll, one of
// them chosen.
class GeneratorTabBar : public juce::Component
{
public:
    static constexpr int height = 30;

    GeneratorTabBar()
    {
        for (auto* tab : { &instTab, &rollTab })
            addAndMakeVisible (tab);

        instTab.onClick = [this] { choose (GeneratorView::instrument); };
        rollTab.onClick = [this] { choose (GeneratorView::pianoRoll); };
        setView (GeneratorView::pianoRoll);
    }

    // A tab was clicked: the view the user asked for.
    std::function<void (GeneratorView)> onViewChosen;

    void setView (GeneratorView view)
    {
        instTab.setToggleState (view == GeneratorView::instrument, juce::dontSendNotification);
        rollTab.setToggleState (view == GeneratorView::pianoRoll, juce::dontSendNotification);
    }

    // A generator that plays no patterns has no roll.
    void setRollAvailable (bool available)
    {
        rollTab.setVisible (available);
    }

    void resized() override
    {
        auto tabRow = getLocalBounds().withTrimmedTop (5).withTrimmedLeft (8);
        instTab.setBounds (tabRow.removeFromLeft (92));
        tabRow.removeFromLeft (2);
        rollTab.setBounds (tabRow.removeFromLeft (122));
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1c1c20));
        g.setColour (juce::Colour (0xff4a4a54));
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    }

    GeneratorTabButton instTab { "Inst", Icon::instrument },
                       rollTab { TRANS ("Piano Roll"), Icon::pianoRoll };

private:
    void choose (GeneratorView view)
    {
        if (onViewChosen)
            onViewChosen (view);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GeneratorTabBar)
};

//==============================================================================
// The window's body. One of the two views fills it, or -- split -- the
// instrument sits above at its own height and the roll takes the rest, with a
// bar between them to drag.
//
// The instrument is never shrunk: an editor that has a size it cannot do
// without (a plugin's fixed picture, the pad grid; setTopMinimumSize) scrolls
// in its pane when the pane is smaller, as the built-in editors already
// scroll inside themselves.
//
// The bar's Inst button closes the instrument away: the bar moves to the
// top and the roll has the whole window, until the button (or a drag of the
// bar downwards) brings it back.
class InstrumentRollSplit : public juce::Component
{
public:
    static constexpr int barThickness = forTouch (20, 32);
    static constexpr int minTopHeight = forTouch (60, 88);
    // The roll's toolbar, ruler, a few rows and its lane.
    static constexpr int minBottomHeight = forTouch (240, 300);

    InstrumentRollSplit()
    {
        topPane.setScrollBarsShown (true, true);
        addAndMakeVisible (topPane);
        addChildComponent (bar);
        bar.owner = this;
    }

    ~InstrumentRollSplit() override
    {
        topPane.setViewedComponent (nullptr, false);
    }

    // The user opened or closed the instrument (the bar's button, or a drag
    // that opened it).
    std::function<void (bool collapsed)> onTopCollapsedChanged;

    // Neither is owned. Called once, before the first layout.
    void setComponents (juce::Component& instrument, juce::Component& roll)
    {
        top = &instrument;
        bottom = &roll;
        topPane.setViewedComponent (top, false);
        addChildComponent (bottom);
        resized();
    }

    void setView (GeneratorView newView)
    {
        view = newView;
        resized();
    }

    GeneratorView getView() const  { return view; }

    // Whether the split shows only its bar above the roll. The tabs' views
    // are not affected.
    void setTopCollapsed (bool shouldCollapse)
    {
        topCollapsed = shouldCollapse;
        bar.update();
        resized();
    }

    bool isTopCollapsed() const  { return topCollapsed; }

    // What the instrument cannot be laid out smaller than, or nothing for
    // one that fills whatever it is given (or scrolls itself).
    void setTopMinimumSize (std::optional<juce::Point<int>> size)
    {
        topMinimum = size;
        layoutTop();
    }

    // The instrument's own height: what it gets in the split until the
    // bar is dragged.
    void setTopNaturalHeight (int height)
    {
        topNatural = juce::jmax (minTopHeight, height);
        resized();
    }

    // Back to the instrument's own height, for a new instrument or a double
    // click on the bar.
    void resetDivider()
    {
        draggedTop.reset();
        resized();
    }

    // The instrument pane's height while split, as laid out (0 when closed).
    int getTopPaneHeight() const  { return topPane.isVisible() ? topPane.getHeight() : 0; }

    void resized() override
    {
        auto area = getLocalBounds();
        const auto split = view == GeneratorView::split;

        topPane.setVisible (view == GeneratorView::instrument || (split && ! topCollapsed));
        bar.setVisible (split);

        if (bottom != nullptr)
            bottom->setVisible (view != GeneratorView::instrument);

        if (view == GeneratorView::instrument)
        {
            topPane.setBounds (area);
        }
        else if (view == GeneratorView::pianoRoll)
        {
            if (bottom != nullptr)
                bottom->setBounds (area);
        }
        else
        {
            const auto available = area.getHeight() - barThickness;
            const auto height = topCollapsed ? 0
                                             : splitlayout::topHeight (available, draggedTop.value_or (topNatural),
                                                                       minTopHeight, minBottomHeight);
            topPane.setBounds (area.removeFromTop (height));
            bar.setBounds (area.removeFromTop (barThickness));

            if (bottom != nullptr)
                bottom->setBounds (area);
        }

        layoutTop();
    }

private:
    void setTopCollapsedByUser (bool shouldCollapse)
    {
        if (shouldCollapse == topCollapsed)
            return;

        setTopCollapsed (shouldCollapse);

        if (onTopCollapsedChanged)
            onTopCollapsedChanged (topCollapsed);
    }

    // The Inst button at the bar's left end: a chevron that points down
    // while the instrument is open and right while it is closed.
    struct CollapseButton : public juce::Button
    {
        CollapseButton() : juce::Button ("Inst")
        {
            setWantsKeyboardFocus (false);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        bool collapsed = false;

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            auto area = getLocalBounds().toFloat();

            if (highlighted || down)
            {
                g.setColour (juce::Colours::white.withAlpha (down ? 0.12f : 0.06f));
                g.fillRoundedRectangle (area.reduced (1.0f), 4.0f);
            }

            const auto colour = highlighted ? juce::Colour (0xfff0f0f4) : juce::Colour (0xffc8c8d0);
            const auto size = forTouch (8.0f, 11.0f);
            const auto chevron = area.removeFromLeft (area.getHeight()).withSizeKeepingCentre (size, size);

            juce::Path p;
            if (collapsed)
            {
                p.startNewSubPath (chevron.getX() + size * 0.3f, chevron.getY());
                p.lineTo (chevron.getRight() - size * 0.2f, chevron.getCentreY());
                p.lineTo (chevron.getX() + size * 0.3f, chevron.getBottom());
            }
            else
            {
                p.startNewSubPath (chevron.getX(), chevron.getY() + size * 0.3f);
                p.lineTo (chevron.getCentreX(), chevron.getBottom() - size * 0.2f);
                p.lineTo (chevron.getRight(), chevron.getY() + size * 0.3f);
            }

            g.setColour (colour);
            g.strokePath (p, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            g.setFont (uiFont (fonts::small, juce::Font::bold));
            g.drawText (getButtonText(), area, juce::Justification::centredLeft, false);
        }
    };

    // Between the two: drag it to share the height, double-click it to give
    // the instrument its own height back, its button to close the instrument.
    struct SplitBar : public juce::Component,
                      public juce::SettableTooltipClient
    {
        SplitBar()
        {
            setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
            setRepaintsOnMouseActivity (true);
            addAndMakeVisible (collapseButton);
            collapseButton.onClick = [this] { owner->setTopCollapsedByUser (! owner->topCollapsed); };
            update();
        }

        void update()
        {
            const auto collapsed = owner != nullptr && owner->topCollapsed;
            collapseButton.collapsed = collapsed;
            collapseButton.setTooltip (collapsed ? TRANS ("Show the instrument") : TRANS ("Hide the instrument"));
            setTooltip (collapsed ? TRANS ("Drag down to show the instrument.")
                                  : TRANS ("Drag to resize. Double-click to fit the instrument."));
            collapseButton.repaint();
            repaint();
        }

        void resized() override
        {
            collapseButton.setBounds (getLocalBounds().withTrimmedLeft (4).withTrimmedTop (1).withTrimmedBottom (1)
                                          .withWidth (forTouch (52, 72)));
        }

        void paint (juce::Graphics& g) override
        {
            const auto active = isMouseOverOrDragging();
            g.fillAll (juce::Colour (0xff1c1c20));
            g.setColour (juce::Colour (0xff4a4a54));
            g.drawHorizontalLine (0, 0.0f, (float) getWidth());
            g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

            // A grip in the middle, so it reads as something to take hold of.
            const auto grip = getLocalBounds().toFloat().withSizeKeepingCentre (forTouch (36.0f, 56.0f), 3.0f);
            g.setColour (active ? juce::Colour (0xffe08a3c) : juce::Colour (0xff6a6a74));
            g.fillRoundedRectangle (grip, 1.5f);
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            startHeight = owner->getTopPaneHeight();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            const auto dy = e.getDistanceFromDragStartY();

            // Closed, the bar is pulled down to open it; pushing it up has
            // nowhere to go.
            if (owner->topCollapsed)
            {
                if (dy < minTopHeight / 2)
                    return;

                owner->setTopCollapsedByUser (false);
            }

            // Measured from the press, so the bar stays under the pointer
            // after it has been held at a limit.
            owner->draggedTop = startHeight + dy;
            owner->resized();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            // Where it settled: a wish past a limit would otherwise come back
            // when the window is next made taller.
            if (! owner->topCollapsed)
                owner->draggedTop = owner->getTopPaneHeight();
        }

        void mouseDoubleClick (const juce::MouseEvent&) override
        {
            owner->setTopCollapsedByUser (false);
            owner->resetDivider();
        }

        InstrumentRollSplit* owner = nullptr;
        CollapseButton collapseButton;
        int startHeight = 0;
    };

    void layoutTop()
    {
        if (top == nullptr || ! topPane.isVisible())
            return;

        const auto minimum = topMinimum.value_or (juce::Point<int>());
        const auto size = splitlayout::scrolledContentSize (topPane.getWidth(), topPane.getHeight(),
                                                            minimum.x, minimum.y,
                                                            topPane.getScrollBarThickness());
        top->setSize (size.width, size.height);
    }

    juce::Component* top = nullptr;
    juce::Component* bottom = nullptr;
    BarScrolledViewport topPane;
    SplitBar bar;
    GeneratorView view = GeneratorView::pianoRoll;
    std::optional<juce::Point<int>> topMinimum;
    int topNatural = 300;
    std::optional<int> draggedTop;
    bool topCollapsed = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InstrumentRollSplit)
};

} // namespace carve::app

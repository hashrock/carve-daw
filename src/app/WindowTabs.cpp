#include "WindowTabs.h"

#include <algorithm>
#include <utility>

#include "Fonts.h"
#include "IconButton.h"
#include "TouchUi.h"

namespace carve::app
{

namespace
{
    const juce::Colour selectedColour { 0xff26262c };
}

struct WindowTabs::Tab : juce::Component
{
    // Only its words: the tab behind it is what lights up.
    struct Name : juce::Button
    {
        Name() : juce::Button ({}) {}

        void paintButton (juce::Graphics& g, bool, bool down) override
        {
            g.setFont (uiFont (fonts::normal));
            g.setColour (juce::Colour (0xffe6e6ea).withMultipliedAlpha (down ? 0.6f : 1.0f));
            g.drawText (getButtonText(), getLocalBounds().withTrimmedLeft (14), juce::Justification::centredLeft, true);
        }
    };

    Tab (WindowTabs& o, juce::DocumentWindow* w) : window (w)
    {
        name.setWantsKeyboardFocus (false);
        name.setMouseClickGrabsKeyboardFocus (false);
        name.onClick = [&o, w] { o.show (w); };
        addAndMakeVisible (name);

        if (window == nullptr)
            return;

        close.setTitle (TRANS ("Close"));
        close.setFlat (true);
        close.setIconSize (13.0f);
        close.setWantsKeyboardFocus (false);
        close.onClick = [w] { w->closeButtonPressed(); };
        addAndMakeVisible (close);
    }

    void setLabel (const juce::String& text)
    {
        name.setButtonText (text);
        const auto words = juce::GlyphArrangement::getStringWidthInt (uiFont (fonts::normal), text);
        setSize (juce::jlimit (72, 168, words + 28 + (window != nullptr ? closeWidth : 0)), preferredHeight);
    }

    // The one that is up is the top of what is under it: the same colour, and
    // open at the bottom. The rest are words on the strip, with a hairline
    // between two that are neighbours.
    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();

        if (selected)
        {
            juce::Path shape;
            shape.addRoundedRectangle (area.getX() + 1.0f, area.getY() + 7.0f, area.getWidth() - 2.0f, area.getHeight() - 7.0f,
                                       9.0f, 9.0f, true, true, false, false);
            g.setColour (selectedColour);
            g.fillPath (shape);
        }
        else if (divider)
        {
            g.setColour (juce::Colour (0xff3a3a40));
            g.fillRect (area.withTrimmedTop (18.0f).withTrimmedBottom (11.0f).removeFromRight (1.0f));
        }
    }

    void setSelected (bool isSelected, bool hasDivider)
    {
        selected = isSelected;
        divider = hasDivider;
        name.setAlpha (selected ? 1.0f : 0.55f);
        close.setAlpha (selected ? 0.7f : 0.4f);
        repaint();
    }

    void resized() override
    {
        auto area = getLocalBounds().withTrimmedTop (7);

        if (window != nullptr)
            close.setBounds (area.removeFromRight (closeWidth));

        name.setBounds (area);
    }

    static constexpr int closeWidth = 38;

    juce::DocumentWindow* const window;
    Name name;
    IconButton close { "", Icon::close };
    bool selected = false, divider = false;
};

WindowTabs::WindowTabs()
{
    viewport.setViewedComponent (&row, false);
    viewport.setScrollBarsShown (false, false, false, true);
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::all);
    addAndMakeVisible (viewport);
}

WindowTabs::~WindowTabs()
{
    if (windowHost() == this)
        windowHost() = nullptr;

    for (auto& entry : entries)
        entry.window->removeComponentListener (this);
}

void WindowTabs::setActive (bool shouldBeActive)
{
    if (std::exchange (active, shouldBeActive) == shouldBeActive)
        return;

    windowHost() = active ? this : nullptr;

    if (active)
    {
        // The ones useSystemTitleBar made while they floated, from the back to
        // the front: the last taken is the one that stays up, which is
        // Settings when this was switched there.
        std::vector<juce::Component::SafePointer<juce::DocumentWindow>> floating;
        const auto& desktop = juce::Desktop::getInstance();

        for (int i = 0; i < desktop.getNumComponents(); ++i)
            if (auto* window = dynamic_cast<juce::DocumentWindow*> (desktop.getComponent (i)); window != nullptr && window->isAlwaysOnTop())
                floating.emplace_back (window);

        for (const auto& window : floating)
            if (window != nullptr)
                adopt (*window);
    }
    else
    {
        const juce::ScopedValueSetter<bool> ours (arranging, true);

        for (auto& entry : entries)
        {
            entry.window->removeComponentListener (this);
            entry.window->setTitleBarHeight (touchTarget::minimum);

            if (entry.limits != nullptr)
                entry.window->setConstrainer (entry.limits);

            entry.window->setBounds (entry.floating.isEmpty() ? entry.window->getBounds() : entry.floating);
            entry.window->setVisible (entry.opened);
        }

        entries.clear();
        current = covering = nullptr;
        keepWindowsOnScreen();
    }

    triggerAsyncUpdate();
}

juce::Rectangle<int> WindowTabs::placeFor (const juce::DocumentWindow* window) const
{
    return window != nullptr && window == covering ? usableScreenArea() : windowArea;
}

// Whatever sizes it allows itself while it floats: held to those, one would
// leave part of the place empty or hang out of it. Looked for each time, as a
// window may set them after it was taken over.
void WindowTabs::putInPlace (juce::DocumentWindow& window)
{
    if (auto* limits = window.getConstrainer())
        if (auto* entry = entryFor (window))
        {
            entry->limits = limits;
            window.setConstrainer (nullptr);
        }

    window.setBounds (placeFor (&window));
}

void WindowTabs::setCoversScreen (juce::DocumentWindow& window, bool shouldCover)
{
    covering = shouldCover ? &window : nullptr;
    show (&window);
}

void WindowTabs::setWindowArea (juce::Rectangle<int> area)
{
    windowArea = area;

    if (current != nullptr)
    {
        const juce::ScopedValueSetter<bool> ours (arranging, true);
        putInPlace (*current);
    }
}

bool WindowTabs::hasWindows() const
{
    return std::any_of (entries.begin(), entries.end(), [] (const Entry& e) { return e.opened; });
}

void WindowTabs::adopt (juce::DocumentWindow& window)
{
    if (entryFor (window) != nullptr)
        return;

    const auto up = window.isVisible();
    entries.push_back ({ .window = &window, .floating = up ? window.getBounds() : juce::Rectangle<int>(), .opened = up });
    window.setTitleBarHeight (0);   // its tab has the name and the cross
    window.addComponentListener (this);

    if (up)
        show (&window);
}

void WindowTabs::show (juce::DocumentWindow* window)
{
    const bool changed = std::exchange (current, window) != window;

    {
        const juce::ScopedValueSetter<bool> ours (arranging, true);

        // The new one up before the last goes, so the song does not flash
        // between them.
        if (current != nullptr)
        {
            putInPlace (*current);
            current->setVisible (true);
            current->toFront (true);
        }

        for (auto& entry : entries)
            if (entry.window != current)
                entry.window->setVisible (false);
    }

    updateSelection();

    if (changed)
        triggerAsyncUpdate();
}

void WindowTabs::componentVisibilityChanged (juce::Component& component)
{
    auto* entry = entryFor (component);

    if (arranging || entry == nullptr || ! component.isVisible())
        return;

    if (! std::exchange (entry->opened, true))
    {
        entry->floating = component.getBounds();
        triggerAsyncUpdate();
    }

    show (entry->window);
}

void WindowTabs::componentMovedOrResized (juce::Component& component, bool, bool)
{
    // Several size themselves to what they show, whenever that changes.
    if (arranging || &component != current || component.getBounds() == placeFor (current))
        return;

    const juce::ScopedValueSetter<bool> ours (arranging, true);
    putInPlace (*current);
}

void WindowTabs::componentNameChanged (juce::Component&)  { triggerAsyncUpdate(); }

void WindowTabs::componentBeingDeleted (juce::Component& component)
{
    std::erase_if (entries, [&component] (const Entry& e) { return e.window == &component; });
    // Before the tab can be pressed again.
    std::erase_if (tabs, [&component] (const std::unique_ptr<Tab>& t) { return t->window == &component; });

    if (covering == &component)
        covering = nullptr;

    if (current == &component)
        show (nullptr);

    triggerAsyncUpdate();
}

WindowTabs::Entry* WindowTabs::entryFor (const juce::Component& component)
{
    const auto found = std::find_if (entries.begin(), entries.end(), [&component] (const Entry& e) { return e.window == &component; });
    return found != entries.end() ? &*found : nullptr;
}

// Later than what asked for it, which may be a press on one of the tabs.
void WindowTabs::handleAsyncUpdate()
{
    tabs.clear();

    auto add = [this] (juce::DocumentWindow* window, const juce::String& label)
    {
        auto tab = std::make_unique<Tab> (*this, window);
        tab->setLabel (label);
        // The song's stays put, so the way back never scrolls off.
        (window == nullptr ? static_cast<juce::Component&> (*this) : row).addAndMakeVisible (*tab);
        tabs.push_back (std::move (tab));
    };

    if (hasWindows())
    {
        add (nullptr, TRANS ("Song"));

        for (const auto& entry : entries)
            if (entry.opened)
                add (entry.window, entry.window->getName());
    }

    if (onWindowsChanged)
        onWindowsChanged();

    resized();
    updateSelection();
}

void WindowTabs::updateSelection()
{
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        auto& tab = tabs[i];
        const bool nextIsUp = i + 1 < tabs.size() && tabs[i + 1]->window == current;
        tab->setSelected (tab->window == current, ! nextIsUp && i + 1 < tabs.size());

        if (tab->selected && tab->window != nullptr)
        {
            // Scrolled only as far as brings the whole of it in.
            const auto left = juce::jmax (viewport.getViewPositionX(), tab->getRight() - viewport.getWidth());
            viewport.setViewPosition (juce::jmin (left, tab->getX()), 0);
        }
    }
}

void WindowTabs::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff101013));
}

void WindowTabs::resized()
{
    auto area = getLocalBounds();
    int x = 0;

    for (auto& tab : tabs)
    {
        if (tab->window == nullptr)
        {
            tab->setTopLeftPosition (4, 0);
            area.removeFromLeft (tab->getRight());
            continue;
        }

        tab->setTopLeftPosition (x, 0);
        x = tab->getRight();
    }

    viewport.setBounds (area);

    row.setSize (x + 4, preferredHeight);
}

} // namespace carve::app

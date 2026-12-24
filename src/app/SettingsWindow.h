#pragma once

#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "AccentColour.h"
#include "AudioDevices.h"
#include "EditingSettings.h"
#include "SettingsComponent.h"
#include "TouchUi.h"

namespace carve::app
{

// The settings' two pages, General (SettingsComponent) and Editing
// (EditingSettings), behind a button each.
//
// General scrolls where it cannot have the height it needs: an iPad held
// sideways is shorter than the page. By its bar only, as its controls take
// the drags. Editing has a list in it that scrolls instead.
class SettingsPages : public juce::Component
{
public:
    SettingsPages (juce::AudioDeviceManager& deviceManager, MidiInputs& midiInputs, std::function<void()> onRestart)
        : general (deviceManager, midiInputs, std::move (onRestart))
    {
        generalScroll.setViewedComponent (&general, false);
        generalScroll.setScrollBarsShown (true, false);
        addAndMakeVisible (generalScroll);
        addChildComponent (editing);

        for (auto* b : { &generalButton, &editingButton })
        {
            setAccentColour (*b, juce::TextButton::buttonOnColourId, palette::strongAccent);
            setAccentColour (*b, juce::TextButton::textColourOnId, palette::onStrongAccent);
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }

        generalButton.setConnectedEdges (juce::Button::ConnectedOnRight);
        editingButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
        generalButton.onClick = [this] { show (false); };
        editingButton.onClick = [this] { show (true); };

        show (false);
        setSize (SettingsComponent::preferredWidth, tabsHeight + SettingsComponent::preferredHeight);
    }

    ~SettingsPages() override  { generalScroll.setViewedComponent (nullptr, false); }

    static constexpr int tabsHeight = forTouch (40, touchTarget::minimum + 12);

    void show (bool showEditing)
    {
        generalScroll.setVisible (! showEditing);
        editing.setVisible (showEditing);
        generalButton.setToggleState (! showEditing, juce::dontSendNotification);
        editingButton.setToggleState (showEditing, juce::dontSendNotification);
    }

    void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }

    void resized() override
    {
        auto area = getLocalBounds();
        auto tabs = area.removeFromTop (tabsHeight).withSizeKeepingCentre (forTouch (240, 320), forTouch (26, touchTarget::minimum));
        generalButton.setBounds (tabs.removeFromLeft (tabs.getWidth() / 2));
        editingButton.setBounds (tabs);
        editing.setBounds (area);

        const bool scrolls = area.getHeight() < SettingsComponent::minimumHeight;
        generalScroll.setBounds (area);
        general.setSize (area.getWidth() - (scrolls ? generalScroll.getScrollBarThickness() : 0),
                         juce::jmax (area.getHeight(), SettingsComponent::minimumHeight));
    }

private:
    juce::TextButton generalButton { TRANS ("General") }, editingButton { TRANS ("Editing") };
    SettingsComponent general;
    BarScrolledViewport generalScroll;
    EditingSettings editing;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SettingsPages)
};

// The settings panel in a floating window, in the same shape as the export and
// mixer windows: the owner passes a close callback and destroys the window
// from it, deferred. Not modal -- changing the audio device restarts playback,
// and there is no reason the rest of the app cannot be used around it.
class SettingsWindow : public juce::DocumentWindow
{
public:
    SettingsWindow (AudioDevices& devices, std::function<void()> onCloseCallback,
                    std::function<void()> onRestart)
        : juce::DocumentWindow (TRANS ("Settings"),
                                juce::Colour (0xff232327),
                                juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback)),
          content (devices.getDeviceManager(), devices.getMidiInputs(), std::move (onRestart))
    {
        setContentNonOwned (&content, true);
        useSystemTitleBar (*this);
        setResizable (true, false);

        // A touch screen may be shorter than General, which scrolls there.
        setResizeLimits (420, SettingsPages::tabsHeight + forTouch (SettingsComponent::minimumHeight, 400), 900, 1100);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        toFront (true);
    }

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();
    }

private:
    std::function<void()> onClose;
    SettingsPages content;
};

} // namespace carve::app

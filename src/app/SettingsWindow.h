#pragma once

#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "AccentColour.h"
#include "EditingSettings.h"
#include "SettingsComponent.h"
#include "TouchUi.h"

namespace carve::app
{

// The settings' two pages, General (SettingsComponent) and Editing
// (EditingSettings), behind a button each. The touch build has only the first:
// the second is all keys.
class SettingsPages : public juce::Component
{
public:
    SettingsPages (AudioDevices& devices, std::function<void()> onRestart)
        : general (devices, std::move (onRestart))
    {
        addAndMakeVisible (general);
        addChildComponent (editing);

        if (! isTouchUi)
        {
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
        }

        show (false);
        setSize (SettingsComponent::preferredWidth, tabsHeight + SettingsComponent::preferredHeight);
    }

    static constexpr int tabsHeight = isTouchUi ? 0 : 40;

    void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }

    void resized() override
    {
        auto area = getLocalBounds();
        auto tabs = area.removeFromTop (tabsHeight).withSizeKeepingCentre (240, 26);
        generalButton.setBounds (tabs.removeFromLeft (120));
        editingButton.setBounds (tabs);
        general.setBounds (area);
        editing.setBounds (area);
    }

private:
    void show (bool showEditing)
    {
        general.setVisible (! showEditing);
        editing.setVisible (showEditing);
        generalButton.setToggleState (! showEditing, juce::dontSendNotification);
        editingButton.setToggleState (showEditing, juce::dontSendNotification);
    }

    juce::TextButton generalButton { TRANS ("General") }, editingButton { TRANS ("Editing") };
    SettingsComponent general;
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
          content (devices, std::move (onRestart))
    {
        setContentNonOwned (&content, true);
        useSystemTitleBar (*this);
        setResizable (true, false);
        setResizeLimits (420, 380 + SettingsPages::tabsHeight + SettingsComponent::sectionsHeight, 900, 1100);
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

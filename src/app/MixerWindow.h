#pragma once

#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "AppSettings.h"
#include "MixerComponent.h"
#include "ShortcutHelpBar.h"
#include "TouchUi.h"

namespace carve::app
{

// Floating mixer, in the same spirit as the Pattern Editor window: the main
// window keeps the playlist, everything else is a popup.
//
// The width is not the user's to pick: it is exactly as wide as the channel
// strips need, so the window re-fits itself whenever a generator appears or
// disappears. Position and height are remembered between sessions.
class MixerWindow : public juce::DocumentWindow
{
public:
    MixerWindow (juce::UndoManager& um, EffectWindows& effectWindows,
                 std::function<void()> onCloseCallback,
                 std::function<bool (const juce::KeyPress&)> keyHandler)
        : juce::DocumentWindow ("Mixer",
                                juce::Colour (0xff232327),
                                juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback)),
          onKey (std::move (keyHandler)),
          settings (createSettingsFile()),
          mixer (um, effectWindows)
    {
        viewport.setViewedComponent (&mixer, false);
        viewport.setScrollBarsShown (false, true);

        // The slot gestures are mouse-only and invisible until you try them,
        // which is exactly what the help bar is for. They are always available,
        // so unlike the pattern editor's this list never changes.
        helpBar.setEntries ({ { "+ FX", "add effect" },
                              { "dbl-click name", "open generator" },
                              { "click", "open FX editor" },
                              { "drag", "reorder FX" },
                              { "dot", "bypass" },
                              { "right-click", "FX menu" },
                              { "MASTERING", "mastering mode (<mastering>)" } });

        content.setSize (mixer.getWidth(), defaultHeight + ShortcutHelpBar::preferredHeight);

        setContentNonOwned (&content, true);
        useSystemTitleBar (*this);
        setResizable (true, false);

        mixer.onContentWidthChanged = [this] { fitToContent(); };
        fitToContent();
        restoreBounds();
        boundsAreLive = true;

        setVisible (true);
        toFront (true);
    }

    void setSong (model::Song song)
    {
        mixer.setSong (std::move (song));
    }

    // Double-clicking a strip's name opens that generator's window, which only
    // the app can do -- so it hands the mixer the way there.
    void setOpenGeneratorHandler (std::function<void (const juce::String& generatorId)> handler)
    {
        mixer.onOpenGenerator = std::move (handler);
    }

    // Mastering mode belongs to the app; the master strip shows it and asks
    // to change it.
    void setMasteringMode (bool on)  { mixer.setMasteringMode (on); }
    void setPeakSource (PeakSource source)  { mixer.setPeakSource (std::move (source)); }

    void setMasteringModeHandler (std::function<void (bool)> handler)
    {
        mixer.onMasteringModeChanged = std::move (handler);
    }

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();   // owner destroys this window (deferred)
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (onKey != nullptr && onKey (key))
            return true;
        return juce::DocumentWindow::keyPressed (key);
    }

    void moved() override
    {
        juce::DocumentWindow::moved();
        storeBounds();
    }

    void resized() override
    {
        juce::DocumentWindow::resized();

        // strips fill the window height; width stays content-driven so the
        // viewport scrolls horizontally when there are many generators
        mixer.setSize (mixer.getWidth(), viewport.getMaximumVisibleHeight());

        storeBounds();
    }

private:
    static constexpr int minWidth = 280;
    // The rows above and below the faders are a finger's on a touch screen,
    // and at a mouse's heights they left the faders next to nothing. There it
    // is never opened lower than it starts: its edge is hard to take hold of.
    static constexpr int minHeight = forTouch (300, 500);
    static constexpr int defaultHeight = forTouch (340, 500);
    static constexpr const char* boundsKey = "mixerWindowBounds";

    // Window geometry is UI state, not part of the song: a small file of its
    // own, in the folder the app keeps its settings in (AppSettings.h).
    static std::unique_ptr<juce::PropertiesFile> createSettingsFile()
    {
        juce::PropertiesFile::Options options;
        options.storageFormat = juce::PropertiesFile::storeAsXML;
        options.millisecondsBeforeSaving = 500;   // a drag writes on every frame

        return std::make_unique<juce::PropertiesFile> (
            AppSettings::getFolder().getChildFile ("windows.settings"),
            options);
    }

    juce::Rectangle<int> getDisplayArea() const
    {
        if (auto* display = juce::Desktop::getInstance().getDisplays()
                                .getDisplayForRect (getScreenBounds()))
            return display->userBounds.toNearestInt();

        return { 1280, 800 };
    }

    // Sizes the window to the strips it actually has, up to what the display
    // can show — beyond that the viewport scrolls instead of the window growing
    // off the screen.
    void fitToContent()
    {
        const auto border = getContentComponentBorder();
        const auto screen = getDisplayArea();

        const auto width = juce::jlimit (minWidth,
                                         juce::jmax (minWidth, screen.getWidth()),
                                         mixer.getWidth() + border.getLeftAndRight());

        // Pinning both width limits keeps a resize drag from fighting the next
        // re-fit; the height stays free.
        const auto smallest = minHeight + ShortcutHelpBar::preferredHeight;

        setResizeLimits (width, smallest + border.getTopAndBottom(),
                         width, juce::jmax (smallest, screen.getHeight()));
    }

    void restoreBounds()
    {
        const auto saved = juce::Rectangle<int>::fromString (settings->getValue (boundsKey));

        // Everything below here moves the window, so what was saved is now
        // safe to overwrite -- and has already been read.
        const juce::ScopedValueSetter<bool> restoring (boundsAreLive, true);

        if (saved.isEmpty())
        {
            centreWithSize (getWidth(), getHeight());
            return;
        }

        // Only the position and the height were the user's choice; the width
        // has just been recomputed from the strips.
        setBoundsConstrained ({ saved.getX(), saved.getY(), getWidth(), saved.getHeight() });
        ensureOnScreen();
    }

    // The display a position was saved on may be gone (or smaller) by the next
    // run. If none of the title bar is reachable any more, start over centred.
    void ensureOnScreen()
    {
        const auto titleStrip = getScreenBounds().withHeight (24);

        for (const auto& display : juce::Desktop::getInstance().getDisplays().displays)
            if (display.userBounds.toNearestInt().getIntersection (titleStrip).getWidth() >= 80)
                return;

        centreWithSize (getWidth(), getHeight());
    }

    void storeBounds()
    {
        // In a tab (WindowTabs) the size is the tab's, not one to come back to.
        if (windowHost() != nullptr)
            return;

        // Not before the window has been put where it belongs. Building it
        // resizes it several times -- setContentNonOwned, then fitToContent --
        // and each of those calls resized() while the window is still at
        // whatever position it was constructed at. Saving those would overwrite
        // the position from last session with a default one before
        // restoreBounds ever got to read it, which is why the window kept
        // coming back in the same place however it was moved.
        if (! boundsAreLive || settings == nullptr)
            return;

        // cheap: PropertiesFile keeps the value in memory and writes the file
        // on a timer (and once more when it is destroyed)
        settings->setValue (boundsKey, getScreenBounds().toString());
    }

    // Whether moving or resizing the window is now the user doing it, rather
    // than the window being built or restored. See storeBounds.
    bool boundsAreLive = false;

    std::function<void()> onClose;
    std::function<bool (const juce::KeyPress&)> onKey;
    std::unique_ptr<juce::PropertiesFile> settings;   // flushes itself on destruction
    juce::Viewport viewport;
    ShortcutHelpBar helpBar;
    MixerComponent mixer;

    // The strips scroll, the help bar does not, so they need a parent between
    // them and the window.
    struct Content : public juce::Component
    {
        Content (juce::Viewport& v, ShortcutHelpBar& b) : viewport (v), helpBar (b)
        {
            addAndMakeVisible (viewport);
            addAndMakeVisible (helpBar);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            helpBar.setBounds (area.removeFromBottom (ShortcutHelpBar::preferredHeight));
            viewport.setBounds (area);
        }

        juce::Viewport& viewport;
        ShortcutHelpBar& helpBar;
    };

    Content content { viewport, helpBar };
};

} // namespace carve::app

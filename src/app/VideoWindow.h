#pragma once

#include <functional>
#include <memory>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchUi.h"
#include "visual/VisualRenderer.h"

namespace carve::app
{

// The picture the song's visual samplers make, at the playhead: the only
// place a song's video is seen before it is exported. Every visual sampler
// is a layer, the playlist's top row in front; there is no mixer of its
// own -- muting and soloing a row is how a layer is taken out, and dragging
// a row up or down is how one is brought forward or sent back.
//
// It reads no engine state but the transport's position. What is on screen
// is worked out from the model (VisualScene), so it shows the same frame
// whether the song is playing, stopped or being scrubbed, and the same frame
// the export will write.
class VideoView final : public juce::Component,
                        private juce::Timer
{
public:
    std::function<double()> getPositionSeconds;

    // The scene as it stands: the owner keeps it, and rebuilds it when the
    // song or what plays changes.
    std::function<const visual::VisualScene&()> getScene;

    // The sound just heard, asked for only when a spectrum is on screen.
    std::function<visual::SpectrumLevels()> getSpectrum;

    // The scene's frame has changed shape (the song's Song::VideoShape): the
    // window is resized to it.
    std::function<void (visual::VideoSize)> onFrameSizeChanged;

    // The menu's choice of shape, for the owner to write into the song.
    std::function<void (model::Song::VideoShape)> onChooseShape;

    VideoView()
    {
        setOpaque (true);
        startTimerHz (visual::videoFps);
    }

    visual::VideoSize getFrameSize() const  { return frameSize; }

    // Right-click: which way up the video is.
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu() || onChooseShape == nullptr)
            return;

        const bool portrait = frameSize.height > frameSize.width;
        juce::PopupMenu menu;
        menu.addItem (TRANS ("Landscape 16:9 (1280x720)"), true, ! portrait,
                      [this] { onChooseShape (model::Song::VideoShape::landscape); });
        menu.addItem (TRANS ("Portrait 9:16, short video (720x1280)"), true, portrait,
                      [this] { onChooseShape (model::Song::VideoShape::portrait); });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition());
    }

    void paint (juce::Graphics& g) override
    {
        const auto seconds = getPositionSeconds ? getPositionSeconds() : 0.0;

        if (getScene)
        {
            const auto& scene = getScene();
            const auto spectrum = getSpectrum && scene.showsSpectrumAt (seconds) ? getSpectrum() : visual::SpectrumLevels {};
            visual::renderFrame (g, getLocalBounds().toFloat(), scene, seconds, visual::getSharedMediaCache(), &spectrum);
        }
        else
            g.fillAll (juce::Colours::black);
    }

private:
    void timerCallback() override
    {
        if (getScene)
        {
            const auto size = getScene().size;

            if (size != frameSize)
            {
                frameSize = size;

                if (onFrameSizeChanged != nullptr)
                    onFrameSizeChanged (size);
            }
        }

        repaint();
    }

    visual::VideoSize frameSize;
};

class VideoWindow final : public juce::DocumentWindow
{
public:
    VideoWindow (std::function<void()> onCloseCallback,
                 std::function<bool (const juce::KeyPress&)> keyHandler)
        : juce::DocumentWindow ("Video", juce::Colours::black, juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback)),
          onKey (std::move (keyHandler))
    {
        view.setSize (visual::videoWidth / 2, visual::videoHeight / 2);
        setContentNonOwned (&view, true);
        useSystemTitleBar (*this);
        setResizable (true, false);
        setResizeLimits (135, 135, 3840, 3840);

        // Turned on its side when the song's frame is: a 16:9 window would
        // show an upright video as a strip down the middle.
        view.onFrameSizeChanged = [this] (visual::VideoSize size)
        {
            const auto longSide = juce::jmax (view.getWidth(), view.getHeight());
            const auto scale = (float) longSide / (float) juce::jmax (size.width, size.height);
            setContentComponentSize (juce::roundToInt ((float) size.width * scale),
                                     juce::roundToInt ((float) size.height * scale));
        };

        // Beside the main window rather than over the middle of it, which
        // is where the playlist being worked on is.
        if (auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        {
            const auto area = display->userBounds.toNearestInt();
            setTopLeftPosition (area.getRight() - getWidth() - 40, area.getY() + 80);
        }

        setVisible (true);
        toFront (true);
    }

    VideoView& getView()  { return view; }

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();   // the owner destroys this window (deferred)
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (onKey != nullptr && onKey (key))
            return true;

        return juce::DocumentWindow::keyPressed (key);
    }

private:
    std::function<void()> onClose;
    std::function<bool (const juce::KeyPress&)> onKey;
    VideoView view;
};

} // namespace carve::app

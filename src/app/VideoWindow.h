#pragma once

#include <functional>
#include <memory>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchUi.h"
#include "VideoShapeSwitch.h"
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

    // A choice of shape, the menu's or the switch's over the picture
    // (VideoPanel), for the owner to write into the song.
    std::function<void (model::Song::VideoShape)> onChooseShape;

    explicit VideoView (visual::VideoSize initialSize = {}) : frameSize (initialSize)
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

// The picture, and over it the switch that turns it upright or across. A bar of
// its own rather than on the picture: what is on the picture is the video.
class VideoPanel final : public juce::Component
{
public:
    explicit VideoPanel (visual::VideoSize initialSize) : view (initialSize)
    {
        shapeSwitch.onChoose = [this] (model::Song::VideoShape shape) { if (view.onChooseShape) view.onChooseShape (shape); };
        addAndMakeVisible (shapeSwitch);
        addAndMakeVisible (view);
        showShape();

        view.onFrameSizeChanged = [this] (visual::VideoSize size)
        {
            showShape();

            if (onFrameSizeChanged != nullptr)
                onFrameSizeChanged (size);
        };
    }

    std::function<void (visual::VideoSize)> onFrameSizeChanged;

    VideoView& getView()  { return view; }

    // The panel's size with the picture's longer side `longSide`.
    juce::Point<int> getSizeFor (int longSide) const
    {
        const auto size = view.getFrameSize();
        const auto scale = (float) longSide / (float) juce::jmax (size.width, size.height);
        return { juce::roundToInt ((float) size.width * scale), juce::roundToInt ((float) size.height * scale) + barHeight };
    }

    static constexpr int barHeight = VideoShapeSwitch::preferredHeight + 2 * forTouch (5, 6);

    void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff2b2b30)); }

    void resized() override
    {
        auto area = getLocalBounds();
        const auto bar = area.removeFromTop (barHeight);
        shapeSwitch.setBounds (bar.withSizeKeepingCentre (juce::jmin (VideoShapeSwitch::preferredWidth, bar.getWidth() - 8),
                                                          VideoShapeSwitch::preferredHeight));
        view.setBounds (area);
    }

private:
    void showShape()
    {
        const auto size = view.getFrameSize();
        shapeSwitch.setShape (size.height > size.width ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape);
    }

    VideoShapeSwitch shapeSwitch;
    VideoView view;
};

class VideoWindow final : public juce::DocumentWindow
{
public:
    VideoWindow (visual::VideoSize initialSize,
                 std::function<void()> onCloseCallback,
                 std::function<bool (const juce::KeyPress&)> keyHandler)
        : juce::DocumentWindow ("Video", juce::Colours::black, juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback)),
          onKey (std::move (keyHandler)),
          panel (initialSize)
    {
        const auto size = panel.getSizeFor (visual::videoWidth / 2);
        panel.setSize (size.x, size.y);
        setContentNonOwned (&panel, true);
        useSystemTitleBar (*this);
        setResizable (true, false);
        setResizeLimits (VideoShapeSwitch::preferredWidth + 8, 135 + VideoPanel::barHeight, 3840, 3840);

        // Turned on its side when the song's frame is: a 16:9 window would
        // show an upright video as a strip down the middle.
        panel.onFrameSizeChanged = [this] (visual::VideoSize)
        {
            const auto turned = panel.getSizeFor (juce::jmax (getView().getWidth(), getView().getHeight()));
            setContentComponentSize (turned.x, turned.y);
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

    VideoView& getView()  { return panel.getView(); }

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
    VideoPanel panel;
};

} // namespace carve::app

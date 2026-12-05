#pragma once

#include <functional>
#include <map>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "IconButton.h"
#include "LongPress.h"
#include "TouchUi.h"
#include "visual/Flipbook.h"

namespace carve::app
{

// The Flipbook editor: a visual sampler's pad drawn frame by frame. Every
// control is down the left and along the bottom, so the canvas is one
// unbroken area to draw on:
//
//   left     the tools (pen, eraser, fill), the brush (three sizes, then
//            five tones) and the twenty colours, then the layers -- up to eight,
//            each with its eye, over the paper
//   bottom   play, the frames, and the onion skin
//
// It edits a file, not the song: a flipbook is a pad's picture as much as a
// PNG is. It saves as it is drawn (shortly after each change, and on close),
// and has its own undo. How fast it plays is the pad's Speed, set in the
// Inst tab; here it always loops.
class FlipbookEditor final : public juce::Component,
                             private juce::Timer
{
public:
    using Flipbook = visual::Flipbook;

    // Saved: the pad's picture is new, wherever it is shown.
    std::function<void (const juce::File&)> onSaved;

    FlipbookEditor (Flipbook bookToEdit, juce::File fileToSave, double secondsPerFrame);

    ~FlipbookEditor() override;

    // Saves now if anything is unsaved. False when that failed: the drawing
    // is still here, still unsaved, and the bar says so.
    bool saveNow();

    const juce::File& getFile() const  { return file; }

    //==============================================================================
    void paint (juce::Graphics& g) override;

    void resized() override;

    //==============================================================================
    void mouseDown (const juce::MouseEvent& e) override;

    void mouseDrag (const juce::MouseEvent& e) override;

    void mouseUp (const juce::MouseEvent& e) override;

    void mouseMagnify (const juce::MouseEvent& e, float scaleFactor) override;

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

    void mouseMove (const juce::MouseEvent& e) override;

    void mouseExit (const juce::MouseEvent&) override;

    bool keyPressed (const juce::KeyPress& key) override;

private:
    enum class DragKind { none, stroke, layer, frames, pan, pinch };

    static constexpr int panelWidth = 200, barHeight = 76;
    static constexpr int brushRowHeight = 24, brushRowGap = 6;
    static inline const juce::Colour accent { 0xffe0a24f };
    static constexpr int swatchSize = 30, swatchGap = 6;
    static constexpr int layerHeaderHeight = 26;

    // As tall as there is room for, so eight layers and the paper fit in
    // whatever height the window has: forty pixels while they fit.
    int layerRowHeight() const;
    static constexpr int thumbWidth = 96, thumbHeight = 54, thumbGap = 6;

    //==============================================================================
    // Tools and brush

    void setTool (Flipbook::Tool tool);

    // Three sizes in one row, the five tones under them: a tone wants room
    // enough to show its dots.
    static constexpr int numBrushCells = 3 + Flipbook::numTones;

    juce::Rectangle<int> brushRowCell (int index) const;

    void paintBrushRow (juce::Graphics& g);

    void clickBrushRow (juce::Point<int> pos);

    juce::String getBrushRowTip (juce::Point<int> pos) const;

    //==============================================================================
    // Palette

    juce::Rectangle<int> swatchBounds (int index) const;

    void paintPalette (juce::Graphics& g);

    void clickPalette (juce::Point<int> pos);

    //==============================================================================
    // Layers: a header ("Layers 2 / 8 +"), the layers top first, the paper.

    juce::Rectangle<int> layerHeaderBounds() const  { return layersBounds.withHeight (layerHeaderHeight); }
    juce::Rectangle<int> addLayerBounds() const     { return layerHeaderBounds().removeFromRight (layerHeaderHeight); }

    juce::Rectangle<int> paperRowBounds() const;

    // The row of layer `index` (0 = the bottom one), drawn top first.
    juce::Rectangle<int> layerRowBounds (int index) const;

    juce::Rectangle<int> eyeBounds (int index) const;

    std::optional<int> layerAt (juce::Point<int> pos) const;

    void paintLayers (juce::Graphics& g);

    void paintPaper (juce::Graphics& g, juce::Rectangle<int> area);

    void clickLayers (const juce::MouseEvent& e);

    void showLayerMenu (int layer);

    void showPaperMenu();

    //==============================================================================
    // Canvas

    juce::Point<int> toCanvas (juce::Point<int> pos) const;

    // Screen pixels per canvas pixel.
    float canvasScale() const  { return canvasRect.getWidth() / (float) Flipbook::width; }

    // Zoom 1 is the canvas as large as fits; pan moves its centre from the
    // view's. It may be pushed partly out of view, never all the way.
    void placeCanvas();

    // To `newZoom`, the canvas pixel under `at` staying under it.
    void zoomAround (juce::Point<float> at, float newZoom);

    void fitCanvas();

    // Two fingers: the canvas point between them stays between them, and
    // their spread is the zoom.
    void startPinch();

    void updatePinch();

    // What the first finger did before the second came down.
    void cancelEdit();

    // The zoom, in the view's corner, once it is not the fitted one; a tap
    // on it fits the canvas again.
    juce::Rectangle<int> zoomLabelBounds() const;

    void toggleFullScreen();

    void paintCanvas (juce::Graphics& g);

    // The layers of a frame without their paper, tinted, for the onion skin.
    juce::Image renderOnion (int frame) const;

    void beginStroke (juce::Point<int> at);

    void continueStroke (juce::Point<int> at);

    void endStroke();

    //==============================================================================
    // Frames: the strip of thumbnails, then a "+".

    juce::Rectangle<int> frameCellBounds (int index) const;

    std::optional<int> frameAt (juce::Point<int> pos) const;

    // Whether the frames and the "+" after them are wider than the strip.
    bool framesOverflow() const;

    // The part of the strip the frames scroll in: all of it, less the pinned
    // "+" when they overflow.
    juce::Rectangle<int> frameListBounds() const;

    juce::Rectangle<int> addFrameBounds() const;

    void setFramesScroll (int scroll);

    void keepCurrentFrameInView();

    void paintFrames (juce::Graphics& g);

    void clickFrames (const juce::MouseEvent& e);

    void showFrameMenu (int frame);

    // Shared by every open editor, so a frame can be carried from one pad's
    // flipbook to another's.
    static std::vector<Flipbook::Cell>& frameClipboard();

    void copyFrame();

    // Pasted over the current frame, as a picture pasted over a selection.
    void pasteFrame();

    void deleteFrame();

    void selectFrame (int frame);

    //==============================================================================
    // Thumbnails, rendered once and kept until what they show changes.

    const juce::Image& getFrameThumbnail (int frame);

    juce::Image getLayerThumbnail (int layer) const;

    //==============================================================================
    // Playback, always looping, at the pad's speed.

    void setPlaying (bool shouldPlay);

    void timerCallback() override;

    //==============================================================================
    // Undo: the whole flipbook before each change. Cheap -- a copy shares
    // every cell -- so a hundred steps cost only what was drawn over.

    void pushUndo();

    void updateUndoButtons();

    void undo();

    void redo();

    // After an undo: frames and layers may have come or gone.
    void structureChanged();

    // Something drawn or rearranged: redraw, and save shortly.
    void canvasChanged();

    //==============================================================================
    // A long press: the right-click a finger has.

    void startLongPress (std::function<void()> action);

    struct CallbackTimer : juce::Timer
    {
        std::function<void()> callback;
        void timerCallback() override  { if (callback) callback(); }
    };

    Flipbook book;
    juce::File file;
    double frameSeconds;
    bool dirty = false, saveFailed = false;

    Flipbook::Brush brush;
    int currentFrame = 0, currentLayer = 0;
    bool playing = false;

    std::vector<Flipbook> undoStack, redoStack;

    DragKind dragKind = DragKind::none;
    juce::Point<int> lastPoint;
    int draggedLayer = 0;
    std::optional<juce::Point<int>> hoverPoint;

    juce::Image currentImage, onionImage;
    std::map<int, juce::Image> frameThumbnails;
    int framesScroll = 0, framesScrollAtPress = 0;

    juce::Rectangle<int> panelBounds, barBounds, canvasBounds, brushRowBounds, paletteBounds,
                         layersBounds, framesBounds, statusBounds;

    IconButton penButton { "", Icon::pencil }, eraserButton { "", Icon::eraser }, fillButton { "", Icon::fill };
    IconButton playButton { "", Icon::play }, onionButton { "", Icon::onionSkin };
    IconButton undoButton { "", Icon::undo }, redoButton { "", Icon::redo };
    IconButton fullScreenButton { "", Icon::fullScreen };

    // The view of the canvas: where it may be seen, how far zoomed, how far
    // moved, and where that puts it.
    juce::Rectangle<int> viewBounds;
    juce::Rectangle<float> canvasRect;
    float zoom = 1.0f;
    juce::Point<float> pan, panAtPress;

    // Fingers on the canvas, by touch index, for the two-finger pinch.
    std::map<int, juce::Point<float>> touches;
    float pinchDistance = 1.0f, pinchZoom = 1.0f;
    juce::Point<float> pinchCanvasPoint;
    bool touchEdited = false;

    juce::Rectangle<int> boundsBeforeFullScreen;

    CallbackTimer saveLater, longPress;
    std::function<void()> longPressAction;
    juce::Point<int> longPressStart;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FlipbookEditor)
};

//==============================================================================
// The editor in a window of its own, one at a time.
class FlipbookWindow final : public juce::DocumentWindow
{
public:
    FlipbookWindow (const juce::String& title, std::unique_ptr<FlipbookEditor> editorToShow,
                    std::function<void()> onCloseCallback);

    FlipbookEditor& getEditor()  { return *editor; }

    void closeButtonPressed() override;

    // Whether the window can go without losing anything: false, and the
    // user told, when the last save failed.
    bool closeQuietly();

private:
    std::unique_ptr<FlipbookEditor> editor;
    std::function<void()> onClose;
};

} // namespace carve::app

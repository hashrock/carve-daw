#pragma once

#include <functional>
#include <map>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "Fonts.h"
#include "IconButton.h"
#include "LongPress.h"
#include "TouchUi.h"
#include "visual/Flipbook.h"

namespace carve::app
{

// A colour picker for the Flipbook editor's palette and paper, shown in a
// call-out by the swatch it changes. Reports every change as it is made, so
// the drawing recolours under the pointer; the editor makes the whole
// picking one undo step.
class FlipbookColourPicker final : public juce::Component,
                                   private juce::ChangeListener
{
public:
    // `original`: the colour the swatch starts as a new flipbook, which the
    // button under the picker goes back to.
    FlipbookColourPicker (juce::Colour current, juce::Colour original);
    ~FlipbookColourPicker() override;

    std::function<void (juce::Colour)> onChange;

    void resized() override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    juce::ColourSelector selector { juce::ColourSelector::showColourAtTop
                                    | juce::ColourSelector::editableColour
                                    | juce::ColourSelector::showColourspace };
    juce::TextButton resetButton;
    juce::Colour original;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FlipbookColourPicker)
};

//==============================================================================
// The Flipbook editor: a visual sampler's pad drawn frame by frame. Every
// control is down one side (the left unless the user moves it) and along the
// bottom, so the canvas is one unbroken area to draw on:
//
//   side     the tools (pen, eraser, fill), the brush (three sizes, then
//            five tones) and the twenty colours, then the layers -- up to eight,
//            each with its eye, over the paper
//   bottom   play, the frames, and the onion skin
//
// A frame or a layer dragged along its list moves there; a swatch
// double-clicked (or held) opens a picker to change the colour, everywhere it
// is drawn. The paper, off unless put down, has its own colour; while it is
// off, its row offers what to show through instead.
//
// It edits a file, not the song: a flipbook is a pad's picture as much as a
// PNG is. It saves as it is drawn (shortly after each change, and on close),
// and has its own undo. How fast it plays is the pad's Speed, set in the
// Inst tab; here it always loops.
class FlipbookEditor final : public juce::Component,
                             public juce::TooltipClient,
                             private juce::Timer
{
public:
    using Flipbook = visual::Flipbook;

    // Saved: the pad's picture is new, wherever it is shown.
    std::function<void (const juce::File&)> onSaved;

    // How the editor shows things, which is the user's and not the file's:
    // what is seen where nothing is drawn and there is no paper (chosen on
    // the paper's row), and which side the panel is on (in the settings
    // menu). Whoever opens the editor keeps it between runs.
    enum class Backdrop { checker, black, white, grey10, grey50 };

    struct View
    {
        Backdrop backdrop = Backdrop::checker;
        bool panelOnRight = false;
    };

    void setView (const View&);
    const View& getView() const  { return view; }

    // Changed here, in the editor.
    std::function<void (const View&)> onViewChanged;

    // For keeping it: a name that stays the same across versions.
    static juce::String backdropName (Backdrop);
    static Backdrop backdropFromName (const juce::String&);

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

    void mouseDoubleClick (const juce::MouseEvent& e) override;

    void mouseMagnify (const juce::MouseEvent& e, float scaleFactor) override;

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

    void mouseMove (const juce::MouseEvent& e) override;

    void mouseExit (const juce::MouseEvent&) override;

    bool keyPressed (const juce::KeyPress& key) override;

    // The backdrop buttons' names: they are painted, not components.
    juce::String getTooltip() override;

private:
    // `frames` scrolls the strip; `frame` moves one frame along it.
    enum class DragKind { none, stroke, layer, frames, frame, pan, pinch };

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

    void clickPalette (const juce::MouseEvent& e);

    std::optional<int> swatchAt (juce::Point<int> pos) const;

    // The picker by a palette swatch (1..numColours), or by the paper's
    // (clear). Every change it makes, while it is open, is one undo step.
    void showColourPicker (std::uint8_t index);

    //==============================================================================
    // Layers: a header ("Layers 2 / 8 +"), the layers top first, the paper.

    juce::Rectangle<int> layerHeaderBounds() const  { return layersBounds.withHeight (layerHeaderHeight); }
    juce::Rectangle<int> addLayerBounds() const     { return layerHeaderBounds().removeFromRight (layerHeaderHeight); }

    juce::Rectangle<int> paperRowBounds() const;

    // The row of layer `index` (0 = the bottom one), drawn top first.
    juce::Rectangle<int> layerRowBounds (int index) const;

    juce::Rectangle<int> eyeBounds (int index) const;

    juce::Rectangle<int> paperEyeBounds() const;

    // While there is no paper, its row holds a small button for each
    // backdrop, at its right-hand end, in place of the swatch.
    static constexpr int numBackdrops = 5;
    juce::Rectangle<int> backdropButtonBounds (int index) const;
    std::optional<int> backdropButtonAt (juce::Point<int> pos) const;
    static const char* backdropLabel (Backdrop);
    void chooseBackdrop (Backdrop);

    std::optional<int> layerAt (juce::Point<int> pos) const;

    void paintLayers (juce::Graphics& g);

    // What is under the drawing: the paper, or the backdrop where there is
    // none. Checks `checkSize` screen pixels across.
    void paintPaper (juce::Graphics& g, juce::Rectangle<float> area, float checkSize = 8.0f) const;

    static void paintBackdrop (juce::Graphics& g, juce::Rectangle<float> area, float checkSize, Backdrop);

    void clickLayers (const juce::MouseEvent& e);

    void showLayerMenu (int layer);

    //==============================================================================
    // The settings menu: the panel's side.

    void showSettingsMenu();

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

    // The place along the strip a frame dragged to `x` would take.
    int frameSlotAt (int x) const;

    // A frame picked up, by a mouse at once or by a finger held on it, is
    // dragged to its new place; near either end the strip scrolls on.
    void liftFrame (int frame);

    void dragFrame (juce::Point<int> pos);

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
    int draggedLayer = 0, draggedFrame = 0;

    // Whether this drag has its undo step yet: a layer or frame moved
    // several places in one drag is undone in one.
    bool dragUndoPushed = false;

    // A frame held by a finger and not moved yet: let go, it opens the menu.
    bool frameLiftedByHold = false;

    // Whether the frame under a mouse has been dragged at all, which is
    // when it is shown picked up: not for a click.
    bool frameDragged = false;

    // Whether the open picker has its undo step yet.
    bool pickerUndoPushed = false;
    std::optional<juce::Point<int>> hoverPoint;

    juce::Image currentImage, onionImage;
    std::map<int, juce::Image> frameThumbnails;
    int framesScroll = 0, framesScrollAtPress = 0;

    juce::Rectangle<int> panelBounds, barBounds, canvasBounds, brushRowBounds, paletteBounds,
                         layersBounds, framesBounds, statusBounds;

    IconButton penButton { "", Icon::pencil }, eraserButton { "", Icon::eraser }, fillButton { "", Icon::fill };
    IconButton playButton { "", Icon::play }, onionButton { "", Icon::onionSkin };
    IconButton undoButton { "", Icon::undo }, redoButton { "", Icon::redo };
    IconButton fullScreenButton { "", Icon::fullScreen }, settingsButton { "", Icon::settings };

    View view;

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

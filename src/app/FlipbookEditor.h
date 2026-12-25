#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "FingerTaps.h"
#include "FlipbookToolSizes.h"
#include "Fonts.h"
#include "IconButton.h"
#include "LongPress.h"
#include "FirstFingerWait.h"
#include "PressHold.h"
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
// The brush's sizes, each a dot as big as the others are to it and its
// diameter under it, for the size the panel shows to open in a call-out.
// One press picks a size and puts the call-out away. The cells are a
// finger's on a touch screen.
class FlipbookSizePicker final : public juce::Component
{
public:
    explicit FlipbookSizePicker (int current);

    std::function<void (int)> onChoose;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

    // A size's dot where the thickest is `room` points across.
    static float dotDiameter (int size, float room);

private:
    static constexpr int columns = 4, margin = 6;
    static constexpr int cellSize = isTouchUi ? 56 : 48;

    juce::Rectangle<int> cellBounds (int index) const;

    int current;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FlipbookSizePicker)
};

//==============================================================================
// A switch with choices behind it: a click turns it on and off, a right click
// or a press held, a finger's too, opens them. The corner is marked, as such
// a button is in other drawing programs.
class HoldForMenuButton : public IconButton
{
public:
    using IconButton::IconButton;

    std::function<void()> onMenu;

    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    void openMenu();

    PressHold hold;
    bool menuOpened = false;   // by this press, which then is no click

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HoldForMenuButton)
};

//==============================================================================
// The Flipbook editor: a visual sampler's pad drawn frame by frame. Every
// control is down one side (the left unless the user moves it) and along the
// bottom, so the canvas is one unbroken area to draw on:
//
//   rail     down the window's edge, icons alone: the tools (pen, eraser,
//            fill, rectangle and lasso selection), undo and redo, and at the
//            foot full screen and the settings
//   column   beside it, what the tools draw with: the brush (its size, then
//            five tones) and the twenty colours, then the layers -- up to eight,
//            each with its eye, over the paper
//   bottom   play, the frames, and what is done to them: the onion skin,
//            duplicate, delete, and Place in Song
//
// On a phone there is no width for a side: the canvas goes right across, and
// everything a thumb is for is under it -- the frames, play and what adds a
// frame, the colours, the tools. The brush's size and tones, and the layers,
// come up over the tools when their button is pressed (Sheet).
//
// A frame or a layer dragged along its list moves there; a swatch
// double-clicked (or held) opens a picker to change the colour, everywhere it
// is drawn. The paper, off unless put down, has its own colour; while it is
// off, its row offers what to show through instead.
//
// The pen and the eraser keep a size each: choosing one finds it as it was
// left.
//
// A selection, on the current layer, is copied, cut or deleted, or dragged
// to lift it off the layer: then it floats, to be moved and scaled (by its
// nearest pixels: this is pixel art) until it is put down -- Done, Return,
// or a press elsewhere -- or put back with Cancel or Escape. A bar over the
// canvas has the buttons a finger needs for all of that.
//
// It edits a file, not the song: a flipbook is a pad's picture as much as a
// PNG is. It saves as it is drawn (shortly after each change, and on close),
// and has its own undo. How fast it plays is the file's own, chosen in the
// bar, unless a clip in the song shows it at a Speed of the clip's: then it
// plays here as it does there, and the choice is the clip's. Here it always
// loops.
class FlipbookEditor final : public juce::Component,
                             public juce::TooltipClient,
                             private juce::Timer
{
public:
    using Flipbook = visual::Flipbook;

    // Saved: the pad's picture is new, wherever it is shown.
    std::function<void (const juce::File&)> onSaved;

    // The Speed of the clip that shows this file, in seconds a frame, or none
    // where no clip does or the clip leaves it to the file. Asked each time
    // it matters rather than given once: the clip can change, come or go
    // while the editor is open.
    std::function<std::optional<double>()> getClipFrameSeconds;

    // Place in Song, a button in the bar once this is set: called with the
    // file saved as it is drawn. Gives back what to tell the user, for the
    // bar to show a moment. Not there while isInSong says a clip shows the
    // file already: pressed then, it would put down the same picture again.
    void setPlaceInSong (std::function<juce::String (const juce::File&)> place,
                         std::function<bool (const juce::File&)> isInSong = {});

    // A clip may have come or gone: the button goes or comes back.
    void updatePlaceButton();

    // The onion skin: the frames either side of this one, faintly over it, to
    // draw against. The one before is reddish and the one after bluish, and
    // only where they differ from this frame: what stays put is not tinted
    // over. Going round, the last frame comes before the first, as it plays.
    enum class OnionSide { before, after };

    struct Onion
    {
        bool shown = true;
        bool before = true, after = false;   // one of them at least
        bool loops = false;
    };

    // How the editor shows things, which is the user's and not the file's:
    // what is seen where nothing is drawn and there is no paper (chosen on
    // the paper's row), which side the panel is on (in the settings menu),
    // and the onion skin (its button). Whoever opens the editor keeps it between runs.
    enum class Backdrop { checker, black, white, grey10, grey50 };

    struct View
    {
        Backdrop backdrop = Backdrop::checker;
        bool panelOnRight = false;
        Onion onion {};
    };

    void setView (const View&);
    const View& getView() const  { return view; }

    // As its button and that button's menu set it: nothing to save.
    void setOnion (const Onion&);

    // The frame the onion skin shows on that side now, if any.
    std::optional<int> getOnionFrame (OnionSide) const;

    // Changed here, in the editor.
    std::function<void (const View&)> onViewChanged;

    // For keeping it: a name that stays the same across versions.
    static juce::String backdropName (Backdrop);
    static Backdrop backdropFromName (const juce::String&);

    FlipbookEditor (Flipbook bookToEdit, juce::File fileToSave);

    ~FlipbookEditor() override;

    // Saves now if anything is unsaved. False when that failed: the drawing
    // is still here, still unsaved, and the bar says so.
    bool saveNow();

    const juce::File& getFile() const  { return file; }

    // The file's own speed, one undo step: what the bar's menu sets. Nothing
    // while the speed is a clip's.
    void setFrameRate (int framesPerSecond);

    // How long each frame is held: the clip's Speed, else the file's own,
    // else a dozen a second.
    double getFrameSeconds() const;

    // Where the drawing is seen, for a test of the layouts.
    juce::Rectangle<int> getCanvasBounds() const  { return canvasBounds; }

    // The clip that shows this may have changed: the bar says whose the speed
    // is now, and playback takes it up.
    void updateSpeed();

    void placeInSong();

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
    // `colours` scrolls the one row of them a small phone has.
    // `select` draws a selection; `moveSelection` and `scaleSelection` drag
    // a floating one, or its handles.
    enum class DragKind { none, stroke, colour, colours, layer, frames, frame, pan, pinch, select, moveSelection, scaleSelection };

    // The panel is the rail and the column.
    static constexpr int railWidth = 48, columnWidth = 184, barHeight = 76;
    static constexpr int panelWidth = railWidth + columnWidth;
    static constexpr int brushRowGap = 6;
    int brushRowHeight() const  { return compact ? 36 : 24; }
    int sizeRowHeight() const   { return compact ? touchTarget::minimum : isTouchUi ? 40 : 28; }
    static constexpr int swatchSize = 28, swatchGap = 6;
    int layerHeaderHeight() const  { return compact ? touchTarget::minimum : isTouchUi ? 30 : 28; }
    int eyeWidth() const           { return compact ? touchTarget::minimum : 28; }

    // The phone's layout: by the width there is, as the editors' own are, so
    // the playground and the tests see it on a Mac. A window on the desktop
    // is never this narrow.
    static constexpr int compactBelow = 600;
    bool compact = false;

    // A layer's row where a small screen has many of them to show.
    static constexpr int smallestCompactRow = 28;
    void layOutCompact();

    // What is up over the tools, in the phone's layout.
    enum class Sheet { none, brush, layers };
    Sheet sheet = Sheet::none;
    void toggleSheet (Sheet);

    // The tools' row has the brush's size as a button: its dot and number.
    juce::Rectangle<int> sizeButtonBounds;
    void paintBrushSize (juce::Graphics&, juce::Rectangle<int> cell);

    // As tall as there is room for, so eight layers and the paper fit in
    // whatever height the window has: forty pixels while they fit.
    int layerRowHeight() const;
    static constexpr int thumbHeight = 54, thumbGap = 6;

    // An upright frame is 30 across, too little to tap: its cell is wider,
    // the picture in the middle of it.
    int thumbWidth() const  { return book.getShape() == Flipbook::Shape::portrait ? 44 : 96; }

    // The canvas in small, as large as fits in the middle of `area`.
    juce::Rectangle<int> inCanvasShape (juce::Rectangle<int> area) const;

    //==============================================================================
    // Tools and brush

    void setTool (Flipbook::Tool tool);

    // The selection tools take the place of the brush's tool while they are
    // in use; the brush's comes back when a painting tool is chosen.
    enum class SelectTool { none, rectangle, lasso };

    void setSelectTool (SelectTool);

    void updateToolButtons();

    // The size in one row, the five tones under them: a tone wants room
    // enough to show its dots. The size is the one in use, with its dot,
    // between a button to thin it and one to thicken it (as [ and ] do); a
    // press on it opens them all (showSizePicker).
    static constexpr int numBrushCells = 1 + Flipbook::numTones;

    juce::Rectangle<int> brushRowCell (int index) const;

    void paintBrushRow (juce::Graphics& g);

    void clickBrushRow (juce::Point<int> pos);

    juce::String getBrushRowTip (juce::Point<int> pos) const;

    void showSizePicker();

    void setBrushSize (int size);

    // To the next size up or down.
    void stepBrushSize (int steps);

    void updateSizeButtons();

    //==============================================================================
    // Palette

    juce::Rectangle<int> swatchBounds (int index) const;

    void paintPalette (juce::Graphics& g);

    void clickPalette (const juce::MouseEvent& e);
    void chooseColour (int swatch);

    // A small phone's colours, in one row wider than it is.
    bool paletteScrolls() const;
    void setPaletteScroll (int);
    int paletteScroll = 0, paletteScrollAtPress = 0;

    std::optional<int> swatchAt (juce::Point<int> pos) const;

    // The picker by a palette swatch (1..getNumColours()), or by the paper's
    // (clear). Every change it makes, while it is open, is one undo step.
    void showColourPicker (Flipbook::Index index);

    //==============================================================================
    // Layers: a header ("Layers 2 / 8", and buttons to duplicate, delete and
    // add), the layers top first, the paper.

    juce::Rectangle<int> layerHeaderBounds() const  { return layersBounds.withHeight (layerHeaderHeight()); }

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

    void addLayer();
    void duplicateLayer (int layer);
    void deleteLayer (int layer);

    void updateLayerButtons();

    //==============================================================================
    // The settings menu: the panel's side.

    void showSettingsMenu();
    void showSpeedMenu();

    //==============================================================================
    // Canvas

    juce::Point<int> toCanvas (juce::Point<int> pos) const;

    // Screen pixels per canvas pixel.
    float canvasScale() const  { return canvasRect.getWidth() / (float) book.getWidth(); }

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

    // Two fingers tapped the canvas, or three (see FingerTaps): two undo,
    // three redo, and what their pinch did to the view is put back.
    void fingersTapped (int fingers);

    // The zoom, in the view's corner, once it is not the fitted one; a tap
    // on it fits the canvas again.
    juce::Rectangle<int> zoomLabelBounds() const;

    void toggleFullScreen();

    void paintCanvas (juce::Graphics& g);

    juce::Image withoutPaper (int frame) const;

    // What another frame has that this one (`now`) has not, without the paper
    // and in shades of the side's colour.
    juce::Image renderOnion (int frame, const juce::Image& now, OnionSide) const;
    void paintOnion (juce::Graphics&);
    void showOnionMenu();

    void beginStroke (juce::Point<int> at);

    void continueStroke (juce::Point<int> at);

    void endStroke();

    //==============================================================================
    // Selection: what is picked out of the current layer, and what floats
    // above it once lifted (or pasted) until it is put down.

    bool hasSelection() const  { return selection.has_value() || floating.has_value(); }

    // The canvas point under a screen point, not rounded to a pixel.
    juce::Point<float> toCanvasPoint (juce::Point<float> pos) const;

    juce::Rectangle<float> toScreen (juce::Rectangle<int> canvasArea) const;

    // The rectangle the handles go round: the floating patch's, or the
    // selection's.
    std::optional<juce::Rectangle<int>> selectionFrame() const;

    // Eight handles, clockwise from the top left corner; a finger's are
    // bigger to aim at.
    static constexpr int numHandles = 8;
    juce::Rectangle<float> handleBounds (int index) const;
    std::optional<int> handleAt (juce::Point<int> pos) const;

    void beginSelectionDrag (const juce::MouseEvent& e);
    void continueSelectionDrag (const juce::MouseEvent& e);
    void endSelectionDrag (const juce::MouseEvent& e);

    // A second finger came down: what the first one was doing to the
    // selection is put back as it was.
    void abandonSelectionDrag();

    // The selection taken off the layer, to float.
    void liftSelection();

    // The floating patch put down where it is: one undo step for the lift
    // and all the moving and scaling. Anything else that changes the drawing
    // puts it down first (see pushUndo).
    void commitFloating();

    // The floating patch put back where it came from, or a paste dropped.
    void cancelFloating();

    void copySelection();
    void cutSelection();
    void deleteSelection();
    void pasteSelection();
    void selectAll();
    void deselect();

    // Where something copied is from, and the shape of the canvas there. Its pixels are indices into that
    // flipbook's palette: pasted into another, they take the colours nearest
    // theirs there; in the same one they are what they were, whatever colour
    // that is by now.
    struct ClipSource
    {
        juce::File file;
        Flipbook::Palette palette;
        Flipbook::Shape shape = Flipbook::Shape::landscape;
    };

    // What each index becomes in this flipbook, or empty for no change.
    std::vector<Flipbook::Index> coloursFrom (const ClipSource&) const;

    // What is copied, and where it sat at what size: a paste puts it there,
    // or in the middle of a canvas of the other shape, where that place may
    // be off the edge.
    struct SelectionClip
    {
        Flipbook::Patch patch;
        juce::Rectangle<int> area;
        ClipSource source;
    };

    // Shared by every open editor, like the frame clipboard. Copying a
    // frame empties it, so Cmd+V pastes whichever was copied last.
    static std::optional<SelectionClip>& selectionClipboard();

    void paintSelection (juce::Graphics& g);

    // The floating patch in its colours, at its own size.
    const juce::Image& getFloatingImage();

    // The drawing as it would be with the floating patch put down: what is
    // saved, so a save while it floats loses nothing.
    Flipbook bookAsSeen() const;

    // The buttons over the canvas: shown while a selection tool is in use
    // and there is something for them to do.
    struct SelectionBar final : public juce::Component
    {
        SelectionBar();

        // The edits by their icons; putting down and putting back, which
        // only this bar has, with their words too.
        IconButton copyButton { "", Icon::clone }, cutButton { "", Icon::cut },
                   pasteButton { "", Icon::paste }, deleteButton { "", Icon::trash };
        IconButton doneButton { TRANS ("Done"), Icon::check }, cancelButton { TRANS ("Cancel"), Icon::close };

        // Laid out for what is shown; its width is what that needs.
        void layOut (int height, bool withWords);
        void paint (juce::Graphics&) override;
    };

    void updateSelectionBar();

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
    struct FrameClip
    {
        std::vector<Flipbook::Cell> cells;
        ClipSource source;
    };

    static FrameClip& frameClipboard();

    void copyFrame();

    // Pasted over the current frame, as a picture pasted over a selection;
    // from a canvas of the other shape, made smaller to fit.
    void pasteFrame();

    void addFrame (int index);

    void duplicateFrame (int frame);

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

    // Puts any floating patch down first, as its own step: an undo step
    // taken with it still floating would hold the hole it left.
    void pushUndo();

    void pushUndoState (Flipbook state);

    void updateUndoButtons();

    void undo();

    void redo();

    // After an undo: frames and layers may have come or gone.
    void structureChanged();

    // Something drawn or rearranged: redraw, and save shortly.
    void canvasChanged();

    //==============================================================================
    struct CallbackTimer : juce::Timer
    {
        std::function<void()> callback;
        void timerCallback() override  { if (callback) callback(); }
    };

    Flipbook book;
    juce::File file;
    bool dirty = false, saveFailed = false;

    Flipbook::Brush brush;
    FlipbookToolSizes toolSizes;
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

    // The current frame pressed again by a finger: let go, it opens the menu.
    bool currentFrameTapped = false;

    // Whether the frame under a mouse has been dragged at all, which is
    // when it is shown picked up: not for a click.
    bool frameDragged = false;

    // Whether the open picker has its undo step yet.
    bool pickerUndoPushed = false;

    SelectTool selectTool = SelectTool::none;
    std::optional<Flipbook::Selection> selection;

    struct Floating
    {
        Flipbook::Patch patch;
        juce::Rectangle<int> area;                    // where it is now, at what size
        Flipbook before;                              // the drawing before the lift or paste
        std::optional<Flipbook::Selection> lifted;    // what it was lifted from, to put back
        bool changed = false;                         // moved, scaled, or pasted
    };

    std::optional<Floating> floating;
    juce::Image floatingImage;

    // A selection being drawn: where it started, and the lasso's points,
    // all in canvas pixels.
    juce::Point<int> selectStart;
    std::vector<juce::Point<int>> lassoPoints;

    // A floating patch being dragged: where it was, and by which handle.
    juce::Rectangle<int> areaAtPress;
    juce::Point<float> canvasAtPress;
    int draggedHandle = 0;
    bool liftedThisPress = false;

    SelectionBar selectionBar;
    std::optional<juce::Point<int>> hoverPoint;

    juce::Image currentImage, onionBefore, onionAfter;
    std::map<int, juce::Image> frameThumbnails;
    int framesScroll = 0, framesScrollAtPress = 0;

    juce::Rectangle<int> panelBounds, railBounds, barBounds, canvasBounds, brushRowBounds, paletteBounds,
                         layersBounds, framesBounds, statusBounds;

    IconButton penButton { "", Icon::pencil }, eraserButton { "", Icon::eraser }, fillButton { "", Icon::fill };
    IconButton rectangleSelectButton { "", Icon::selectRectangle }, lassoButton { "", Icon::lasso };
    IconButton playButton { "", Icon::play };
    HoldForMenuButton onionButton { "", Icon::onionSkin };
    IconButton undoButton { "", Icon::undo }, redoButton { "", Icon::redo };
    IconButton fullScreenButton { "", Icon::fullScreen }, settingsButton { "", Icon::settings };
    IconButton thinnerButton { "", Icon::minus }, thickerButton { "", Icon::plus };
    IconButton addLayerButton { "", Icon::plus }, duplicateLayerButton { "", Icon::duplicate },
               deleteLayerButton { "", Icon::trash };
    juce::TextButton speedButton, placeButton { TRANS ("Place in Song") };
    std::function<juce::String (const juce::File&)> onPlaceInSong;
    std::function<bool (const juce::File&)> isPlacedInSong;
    bool canPlaceInSong() const  { return onPlaceInSong != nullptr && ! (isPlacedInSong && isPlacedInSong (file)); }
    IconButton duplicateFrameButton { "", Icon::duplicate }, deleteFrameButton { "", Icon::trash };

    // The phone's layout alone.
    IconButton addFrameButton { "", Icon::plus }, layersButton { "", Icon::layers };

    // Where the rail's line between the tools and undo goes.
    int railDividerY = 0;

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

    // What a finger's stroke took off the redo stack as it started, for when
    // the stroke turns out to have been the start of a pinch or a tap: an
    // undo by two fingers must leave the steps it undid there to redo.
    std::vector<Flipbook> redoBeforeEdit;

    // The view as the first finger found it, put back if they only tapped.
    float zoomBeforeTouch = 1.0f;
    juce::Point<float> panBeforeTouch;

    gestures::FingerTaps fingerTaps;

    // A finger on the canvas draws nothing until it is clear that it is not
    // the first of two.
    FirstFingerWait firstFinger;
    void beginCanvasPress (const juce::MouseEvent&);

    juce::Rectangle<int> boundsBeforeFullScreen;

    CallbackTimer saveLater;

    // What was just done, over the bar's right-hand end until its time is up.
    juce::String notice;
    CallbackTimer noticeOver;

    // A press held: the right-click a finger or an Apple Pencil has.
    PressHold pressHold;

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

    // Coming back from the song, where the clip may have been changed.
    void activeWindowStatusChanged() override;

    // Whether the window can go without losing anything: false, and the
    // user told, when the last save failed.
    bool closeQuietly();

private:
    std::unique_ptr<FlipbookEditor> editor;
    std::function<void()> onClose;
};

} // namespace carve::app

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

    FlipbookEditor (Flipbook bookToEdit, juce::File fileToSave, double secondsPerFrame)
        : book (std::move (bookToEdit)), file (std::move (fileToSave)),
          frameSeconds (juce::jlimit (1.0 / 60.0, 2.0, secondsPerFrame))
    {
        setWantsKeyboardFocus (true);

        // A pen held still on the paper is drawing a dot, not asking for a
        // menu, and the layer and frame lists time their own long press (see
        // startLongPress): the app-wide one would end the stroke and open
        // each menu a second time.
        optOutOfLongPress (*this);

        // The tools: one of three, by their icons alone.
        // Flat, the one in use lit in the accent: icons alone, no boxes.
        for (auto* button : { &penButton, &eraserButton, &fillButton, &playButton, &onionButton,
                              &undoButton, &redoButton, &fullScreenButton })
        {
            button->setFlat (true);
            button->setIconSize (18.0f);
            button->setColour (juce::TextButton::textColourOffId, juce::Colour (0xffb8b8c0));
            button->setColour (juce::TextButton::textColourOnId, accent);
            addAndMakeVisible (*button);
        }

        playButton.setColour (juce::TextButton::textColourOnId, juce::Colour (0xffe8e8ec));

        penButton.setTooltip (TRANS ("Pen"));
        eraserButton.setTooltip (TRANS ("Eraser"));
        fillButton.setTooltip (TRANS ("Fill"));
        penButton.onClick = [this] { setTool (Flipbook::Tool::pen); };
        eraserButton.onClick = [this] { setTool (Flipbook::Tool::eraser); };
        fillButton.onClick = [this] { setTool (Flipbook::Tool::fill); };

        playButton.setTooltip (TRANS ("Play (space)"));
        playButton.onClick = [this] { setPlaying (! playing); };

        onionButton.setTooltip (TRANS ("Onion skin: the frame before, faintly"));
        onionButton.setClickingTogglesState (true);
        onionButton.setToggleState (true, juce::dontSendNotification);
        onionButton.onClick = [this] { canvasChanged(); };

        // Undo and redo as buttons too: a finger has no keyboard.
        fullScreenButton.setTooltip (TRANS ("Full screen"));
        fullScreenButton.onClick = [this] { toggleFullScreen(); };

        undoButton.setTooltip (TRANS ("Undo"));
        redoButton.setTooltip (TRANS ("Redo"));
        undoButton.onClick = [this] { undo(); };
        redoButton.onClick = [this] { redo(); };
        updateUndoButtons();

        saveLater.callback = [this] { saveNow(); };

        setTool (Flipbook::Tool::pen);
        setSize (1000, 640);
    }

    ~FlipbookEditor() override
    {
        saveNow();
    }

    // Saves now if anything is unsaved. False when that failed: the drawing
    // is still here, still unsaved, and the bar says so.
    bool saveNow()
    {
        saveLater.stopTimer();

        if (! dirty)
            return true;

        saveFailed = ! book.save (file, frameSeconds);
        repaint (barBounds);

        if (saveFailed)
        {
            // Tried again shortly: a full disk may be cleared meanwhile.
            saveLater.startTimer (5000);
            return false;
        }

        dirty = false;

        if (onSaved)
            onSaved (file);

        return true;
    }

    const juce::File& getFile() const  { return file; }

    //==============================================================================
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1e1e22));

        // The panel down the left and the bar along the bottom.
        g.setColour (juce::Colour (0xff26262b));
        g.fillRect (panelBounds);
        g.fillRect (barBounds);

        paintBrushRow (g);
        paintPalette (g);
        paintLayers (g);
        paintCanvas (g);
        paintFrames (g);

        if (saveFailed)
        {
            g.setColour (juce::Colour (0xffe5383b));
            g.setFont (uiFont (fonts::small, juce::Font::bold));
            g.drawText (TRANS ("Not saved"), statusBounds, juce::Justification::centredRight);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds();
        barBounds = area.removeFromBottom (barHeight);
        panelBounds = area.removeFromLeft (panelWidth);

        // Canvas: 16:9 in what is left, as large as fits at zoom 1, then
        // zoomed and panned (see placeCanvas).
        viewBounds = area.reduced (16);
        placeCanvas();

        // The panel, top down.
        auto panel = panelBounds.reduced (10);
        auto tools = panel.removeFromTop (36);
        const int toolWidth = tools.getWidth() / 3;

        for (auto* button : { &penButton, &eraserButton, &fillButton })
            button->setBounds (tools.removeFromLeft (toolWidth).reduced (2));

        panel.removeFromTop (8);
        brushRowBounds = panel.removeFromTop (brushRowHeight * 2 + brushRowGap);
        panel.removeFromTop (10);
        paletteBounds = panel.removeFromTop (swatchSize * 4 + swatchGap * 3);
        panel.removeFromTop (14);
        layersBounds = panel;

        // The bar: play, the strip, the onion skin.
        auto bar = barBounds.reduced (8, 8);
        playButton.setBounds (bar.removeFromLeft (40).withSizeKeepingCentre (36, 36));
        onionButton.setBounds (bar.removeFromRight (40).withSizeKeepingCentre (36, 36));
        fullScreenButton.setBounds (bar.removeFromRight (40).withSizeKeepingCentre (36, 36));
        redoButton.setBounds (bar.removeFromRight (40).withSizeKeepingCentre (36, 36));
        undoButton.setBounds (bar.removeFromRight (40).withSizeKeepingCentre (36, 36));
        statusBounds = barBounds.withTrimmedRight (8).withHeight (16);
        bar.reduce (8, 0);
        framesBounds = bar;
        keepCurrentFrameInView();
    }

    //==============================================================================
    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto pos = e.getPosition();

        // A second finger on the canvas: the two of them zoom and pan, and
        // what the first one just drew was the start of that, not a line.
        if (e.source.isTouch() && viewBounds.contains (pos) && touches.size() == 1
             && touches.begin()->first != e.source.getIndex())
        {
            if (touchEdited)
                cancelEdit();

            touches[e.source.getIndex()] = e.position;
            startPinch();
            return;
        }

        dragKind = DragKind::none;

        if (viewBounds.contains (pos))
        {
            if (e.source.isTouch())
                touches[e.source.getIndex()] = e.position;

            if (zoomLabelBounds().contains (pos))
            {
                fitCanvas();
                return;
            }

            // The middle button drags the view about.
            if (e.mods.isMiddleButtonDown())
            {
                dragKind = DragKind::pan;
                panAtPress = pan;
                return;
            }

            if (canvasBounds.contains (pos) && ! e.mods.isPopupMenu())
            {
                beginStroke (toCanvas (pos));
                touchEdited = e.source.isTouch();
            }

            return;
        }

        if (brushRowBounds.contains (pos))      { clickBrushRow (pos); return; }
        if (paletteBounds.contains (pos))       { clickPalette (pos); return; }
        if (layersBounds.contains (pos))        { clickLayers (e); return; }
        if (framesBounds.contains (pos))        { clickFrames (e); return; }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragKind == DragKind::pinch)
        {
            if (touches.count (e.source.getIndex()) > 0)
            {
                touches[e.source.getIndex()] = e.position;
                updatePinch();
            }

            return;
        }

        if (dragKind == DragKind::pan)
        {
            pan = panAtPress + e.getOffsetFromDragStart().toFloat();
            placeCanvas();
            return;
        }

        if (dragKind == DragKind::stroke)
        {
            continueStroke (toCanvas (e.getPosition()));
        }
        else if (dragKind == DragKind::frames)
        {
            // The strip follows a finger (or a mouse) dragged along it.
            setFramesScroll (framesScrollAtPress - e.getDistanceFromDragStartX());
        }
        else if (dragKind == DragKind::layer)
        {
            // A layer dragged up or down the list takes the place it is over.
            if (const auto over = layerAt (e.getPosition()); over && *over != draggedLayer)
            {
                pushUndo();
                book.moveLayer (draggedLayer, *over);
                draggedLayer = currentLayer = *over;
                canvasChanged();
            }
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        touches.erase (e.source.getIndex());

        // The pinch goes on until both fingers are up, and the one left on
        // the glass does not start drawing.
        if (dragKind == DragKind::pinch)
        {
            if (touches.empty())
                dragKind = DragKind::none;

            return;
        }

        if (dragKind == DragKind::stroke)
            endStroke();

        dragKind = DragKind::none;
        touchEdited = false;
    }

    void mouseMagnify (const juce::MouseEvent& e, float scaleFactor) override
    {
        if (viewBounds.contains (e.getPosition()))
            zoomAround (e.position, zoom * scaleFactor);
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        // Over the canvas: ⌘ (or ctrl) and the wheel zoom about the pointer;
        // the wheel alone, or two fingers on a trackpad, pan.
        if (viewBounds.contains (e.getPosition()))
        {
            if (e.mods.isCommandDown() || e.mods.isCtrlDown())
            {
                zoomAround (e.position, zoom * std::pow (2.0f, wheel.deltaY * 2.0f));
            }
            else
            {
                pan += juce::Point<float> (wheel.deltaX, wheel.deltaY) * 400.0f;
                placeCanvas();
            }

            return;
        }

        // The strip scrolls sideways under the wheel, either way it is turned.
        if (framesBounds.contains (e.getPosition()))
        {
            const auto delta = std::abs (wheel.deltaX) > std::abs (wheel.deltaY) ? wheel.deltaX : wheel.deltaY;
            setFramesScroll (framesScroll - juce::roundToInt (delta * 200.0f));
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto hover = canvasBounds.contains (e.getPosition()) ? std::optional (toCanvas (e.getPosition()))
                                                                   : std::nullopt;
        if (hover != hoverPoint)
        {
            hoverPoint = hover;
            repaint (viewBounds);
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        hoverPoint.reset();
        repaint (viewBounds);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        const auto cmd = juce::ModifierKeys::commandModifier;

        if (key == juce::KeyPress ('z', cmd, 0))                                   { undo(); return true; }
        if (key == juce::KeyPress ('z', cmd | juce::ModifierKeys::shiftModifier, 0)
             || key == juce::KeyPress ('y', cmd, 0))                               { redo(); return true; }
        if (key == juce::KeyPress ('c', cmd, 0))                                   { copyFrame(); return true; }
        if (key == juce::KeyPress ('v', cmd, 0))                                   { pasteFrame(); return true; }
        if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) { deleteFrame(); return true; }
        if (key == juce::KeyPress::leftKey)                                        { selectFrame (currentFrame - 1); return true; }
        if (key == juce::KeyPress::rightKey)                                       { selectFrame (currentFrame + 1); return true; }
        if (key == juce::KeyPress::spaceKey)                                       { setPlaying (! playing); return true; }
        if (key == juce::KeyPress ('=', cmd, 0) || key == juce::KeyPress ('+', cmd, 0)
             || key == juce::KeyPress (';', cmd, 0))                               { zoomAround (viewBounds.getCentre().toFloat(), zoom * 2.0f); return true; }
        if (key == juce::KeyPress ('-', cmd, 0))                                   { zoomAround (viewBounds.getCentre().toFloat(), zoom * 0.5f); return true; }
        if (key == juce::KeyPress ('0', cmd, 0))                                   { fitCanvas(); return true; }
        if (key == juce::KeyPress ('f', cmd | juce::ModifierKeys::ctrlModifier, 0)) { toggleFullScreen(); return true; }

        return false;
    }

private:
    enum class DragKind { none, stroke, layer, frames, pan, pinch };

    static constexpr int panelWidth = 200, barHeight = 76;
    static constexpr int brushRowHeight = 24, brushRowGap = 6;
    static inline const juce::Colour accent { 0xffe0a24f };
    static constexpr int swatchSize = 30, swatchGap = 6;
    static constexpr int layerHeaderHeight = 26;

    // As tall as there is room for, so eight layers and the paper fit in
    // whatever height the window has: forty pixels while they fit.
    int layerRowHeight() const
    {
        const auto room = layersBounds.getHeight() - layerHeaderHeight - 4;
        return juce::jlimit (22, 40, room / (book.getNumLayers() + 1));
    }
    static constexpr int thumbWidth = 96, thumbHeight = 54, thumbGap = 6;

    //==============================================================================
    // Tools and brush

    void setTool (Flipbook::Tool tool)
    {
        brush.tool = tool;
        penButton.setToggleState (tool == Flipbook::Tool::pen, juce::dontSendNotification);
        eraserButton.setToggleState (tool == Flipbook::Tool::eraser, juce::dontSendNotification);
        fillButton.setToggleState (tool == Flipbook::Tool::fill, juce::dontSendNotification);
        repaint (panelBounds);
    }

    // Three sizes in one row, the five tones under them: a tone wants room
    // enough to show its dots.
    static constexpr int numBrushCells = 3 + Flipbook::numTones;

    juce::Rectangle<int> brushRowCell (int index) const
    {
        const bool size = index < 3;
        const int columns = size ? 3 : Flipbook::numTones;
        const int column = size ? index : index - 3;
        const int cell = brushRowBounds.getWidth() / columns;
        const int y = brushRowBounds.getY() + (size ? 0 : brushRowHeight + brushRowGap);
        return { brushRowBounds.getX() + column * cell, y, cell, brushRowHeight };
    }

    void paintBrushRow (juce::Graphics& g)
    {
        for (int i = 0; i < 3; ++i)
        {
            const auto cell = brushRowCell (i).reduced (2);
            const bool chosen = brush.size == Flipbook::brushSizes[(size_t) i];
            g.setColour (chosen ? juce::Colour (0xff3d3d45) : juce::Colours::transparentBlack);
            g.fillRoundedRectangle (cell.toFloat(), 4.0f);
            const auto d = 3.0f + 4.0f * (float) i;
            g.setColour (juce::Colour (0xffe8e8ec));
            g.fillEllipse (cell.toFloat().withSizeKeepingCentre (d, d));
        }

        for (int i = 0; i < Flipbook::numTones; ++i)
        {
            const auto cell = brushRowCell (3 + i).reduced (3);
            const auto tone = (Flipbook::Tone) i;
            const bool chosen = brush.tone == tone;

            // The tone itself, a canvas pixel to a point: the dots as big as
            // they are on the canvas at its fitted size, near enough.
            g.setColour (juce::Colour (0xff1a1a1e));
            g.fillRect (cell);
            g.setColour (juce::Colour (0xffe8e8ec));

            for (int y = 0; y < cell.getHeight(); ++y)
                for (int x = 0; x < cell.getWidth(); ++x)
                    if (Flipbook::toneCovers (tone, x, y))
                        g.fillRect (cell.getX() + x, cell.getY() + y, 1, 1);

            g.setColour (chosen ? juce::Colours::white : juce::Colour (0xff4a4a52));
            g.drawRect (cell.expanded (1), chosen ? 2 : 1);
        }
    }

    void clickBrushRow (juce::Point<int> pos)
    {
        for (int i = 0; i < numBrushCells; ++i)
        {
            if (! brushRowCell (i).contains (pos))
                continue;

            if (i < 3)
                brush.size = Flipbook::brushSizes[(size_t) i];
            else
                brush.tone = (Flipbook::Tone) (i - 3);

            repaint (panelBounds);
            return;
        }
    }

    juce::String getBrushRowTip (juce::Point<int> pos) const
    {
        static const char* names[] { NEEDS_TRANS ("Thin"), NEEDS_TRANS ("Medium"), NEEDS_TRANS ("Thick"),
                                     NEEDS_TRANS ("Solid"), NEEDS_TRANS ("Tone 10%"), NEEDS_TRANS ("Tone 25%"),
                                     NEEDS_TRANS ("Tone 50%"), NEEDS_TRANS ("Tone 75%") };
        static_assert (std::size (names) == numBrushCells);

        for (int i = 0; i < numBrushCells; ++i)
            if (brushRowCell (i).contains (pos))
                return TRANS (names[i]);

        return {};
    }

    //==============================================================================
    // Palette

    juce::Rectangle<int> swatchBounds (int index) const
    {
        const int column = index % 5, row = index / 5;
        const int x0 = paletteBounds.getX() + (paletteBounds.getWidth() - (5 * swatchSize + 4 * swatchGap)) / 2;
        return { x0 + column * (swatchSize + swatchGap), paletteBounds.getY() + row * (swatchSize + swatchGap),
                 swatchSize, swatchSize };
    }

    void paintPalette (juce::Graphics& g)
    {
        for (int i = 0; i < Flipbook::numColours; ++i)
        {
            const auto r = swatchBounds (i).toFloat();
            g.setColour (Flipbook::getColour ((std::uint8_t) (i + 1)));
            g.fillRoundedRectangle (r, 4.0f);

            const bool chosen = brush.colour == i + 1;
            g.setColour (chosen ? juce::Colours::white : juce::Colour (0x33ffffff));
            g.drawRoundedRectangle (r.reduced (chosen ? 1.0f : 0.5f), 4.0f, chosen ? 2.5f : 1.0f);
        }
    }

    void clickPalette (juce::Point<int> pos)
    {
        for (int i = 0; i < Flipbook::numColours; ++i)
        {
            if (swatchBounds (i).contains (pos))
            {
                brush.colour = (std::uint8_t) (i + 1);

                // Picking a colour is wanting to paint with it.
                if (brush.tool == Flipbook::Tool::eraser)
                    setTool (Flipbook::Tool::pen);

                repaint (panelBounds);
                return;
            }
        }
    }

    //==============================================================================
    // Layers: a header ("Layers 2 / 8 +"), the layers top first, the paper.

    juce::Rectangle<int> layerHeaderBounds() const  { return layersBounds.withHeight (layerHeaderHeight); }
    juce::Rectangle<int> addLayerBounds() const     { return layerHeaderBounds().removeFromRight (layerHeaderHeight); }

    juce::Rectangle<int> paperRowBounds() const
    {
        return layersBounds.withTrimmedTop (layerHeaderHeight + 4 + book.getNumLayers() * layerRowHeight())
                           .withHeight (layerRowHeight());
    }

    // The row of layer `index` (0 = the bottom one), drawn top first.
    juce::Rectangle<int> layerRowBounds (int index) const
    {
        const int fromTop = book.getNumLayers() - 1 - index;
        return { layersBounds.getX(), layersBounds.getY() + layerHeaderHeight + 4 + fromTop * layerRowHeight(),
                 layersBounds.getWidth(), layerRowHeight() - 2 };
    }

    juce::Rectangle<int> eyeBounds (int index) const
    {
        return layerRowBounds (index).removeFromLeft (28).withSizeKeepingCentre (20, 20);
    }

    std::optional<int> layerAt (juce::Point<int> pos) const
    {
        for (int i = 0; i < book.getNumLayers(); ++i)
            if (layerRowBounds (i).contains (pos))
                return i;

        return std::nullopt;
    }

    void paintLayers (juce::Graphics& g)
    {
        auto header = layerHeaderBounds();
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        g.setColour (juce::Colour (0xff9a9aa4));
        g.drawText (TRANS ("Layers"), header, juce::Justification::centredLeft);
        g.setFont (uiFont (fonts::small));
        g.drawText (juce::String (book.getNumLayers()) + " / " + juce::String (Flipbook::maxLayers),
                    header.withTrimmedRight (layerHeaderHeight + 6), juce::Justification::centredRight);

        g.setColour (book.canAddLayer() ? juce::Colour (0xffe8e8ec) : juce::Colour (0xff4a4a52));
        g.fillPath (icons::make (Icon::plus, addLayerBounds().toFloat().reduced (6.0f)));

        for (int i = 0; i < book.getNumLayers(); ++i)
        {
            const auto row = layerRowBounds (i);
            const auto& layer = book.getLayer (i);
            const bool selected = i == currentLayer;

            g.setColour (selected ? juce::Colour (0xff3d3d45) : juce::Colour (0xff2d2d33));
            g.fillRoundedRectangle (row.toFloat(), 4.0f);

            if (selected)
            {
                g.setColour (accent);
                g.drawRoundedRectangle (row.toFloat().reduced (0.75f), 4.0f, 1.5f);
            }

            g.setColour (layer.visible ? juce::Colour (0xffe8e8ec) : juce::Colour (0xff5e5e68));
            g.fillPath (icons::make (layer.visible ? Icon::eye : Icon::eyeClosed, eyeBounds (i).toFloat()));

            // The layer on this frame, small, over the paper.
            auto thumb = row.withTrimmedLeft (32).removeFromLeft (56).reduced (0, 4);
            g.setColour (book.getPaper() == Flipbook::clear ? juce::Colour (0xff3a3a42)
                                                            : Flipbook::getColour (book.getPaper()));
            g.fillRect (thumb);
            g.drawImage (getLayerThumbnail (i), thumb.toFloat(), juce::RectanglePlacement::stretchToFit);

            g.setColour (juce::Colour (0xffd8d8de));
            g.drawText (TRANS ("Layer") + " " + juce::String (i + 1),
                        row.withTrimmedLeft (96), juce::Justification::centredLeft);
        }

        // The paper: the colour under everything, or none.
        const auto paper = paperRowBounds();
        g.setColour (juce::Colour (0xff2d2d33));
        g.fillRoundedRectangle (paper.toFloat().withTrimmedBottom (2), 4.0f);
        auto swatch = paper.withTrimmedLeft (32).removeFromLeft (56).reduced (0, 6);
        paintPaper (g, swatch);
        g.setColour (juce::Colour (0xff4a4a52));
        g.drawRect (swatch);
        g.setColour (juce::Colour (0xffd8d8de));
        g.drawText (TRANS ("Paper"), paper.withTrimmedLeft (96), juce::Justification::centredLeft);
    }

    void paintPaper (juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (book.getPaper() == Flipbook::clear)
            g.fillCheckerBoard (area.toFloat(), 8.0f, 8.0f, juce::Colour (0xff5a5a62), juce::Colour (0xff46464e));
        else
            g.setColour (Flipbook::getColour (book.getPaper())), g.fillRect (area);
    }

    void clickLayers (const juce::MouseEvent& e)
    {
        const auto pos = e.getPosition();

        if (addLayerBounds().contains (pos))
        {
            if (book.canAddLayer())
            {
                pushUndo();
                book.insertLayer (currentLayer + 1);
                ++currentLayer;
                canvasChanged();
            }

            return;
        }

        if (paperRowBounds().contains (pos))
        {
            showPaperMenu();
            return;
        }

        const auto layer = layerAt (pos);

        if (! layer)
            return;

        if (eyeBounds (*layer).contains (pos))
        {
            pushUndo();
            book.setLayerVisible (*layer, ! book.getLayer (*layer).visible);
            canvasChanged();
            return;
        }

        currentLayer = *layer;
        repaint();

        if (e.mods.isPopupMenu())
        {
            showLayerMenu (*layer);
            return;
        }

        // A long press is the right-click a finger has; a drag moves it.
        draggedLayer = *layer;
        dragKind = DragKind::layer;
        startLongPress ([this, index = *layer] { showLayerMenu (index); });
    }

    void showLayerMenu (int layer)
    {
        dragKind = DragKind::none;

        juce::PopupMenu menu;
        menu.addItem (1, TRANS ("Duplicate Layer"), book.canAddLayer());
        menu.addItem (2, TRANS ("Delete Layer"));

        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                .withTargetScreenArea (localAreaToGlobal (layerRowBounds (layer))),
                            [safe = juce::Component::SafePointer (this), layer] (int result)
        {
            if (safe == nullptr || result == 0)
                return;

            safe->pushUndo();

            if (result == 1)
            {
                safe->book.duplicateLayer (layer);
                safe->currentLayer = layer + 1;
            }
            else
            {
                safe->book.removeLayer (layer);
                safe->currentLayer = juce::jlimit (0, safe->book.getNumLayers() - 1, layer - 1);
            }

            safe->canvasChanged();
        });
    }

    void showPaperMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (1, TRANS ("Paper in the Chosen Colour"));
        menu.addItem (2, TRANS ("No Paper (Transparent)"), true, book.getPaper() == Flipbook::clear);

        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                .withTargetScreenArea (localAreaToGlobal (paperRowBounds())),
                            [safe = juce::Component::SafePointer (this)] (int result)
        {
            if (safe == nullptr || result == 0)
                return;

            safe->pushUndo();
            safe->book.setPaper (result == 1 ? safe->brush.colour : Flipbook::clear);
            safe->canvasChanged();
        });
    }

    //==============================================================================
    // Canvas

    juce::Point<int> toCanvas (juce::Point<int> pos) const
    {
        const auto scale = canvasScale();
        return { (int) std::floor (((float) pos.x - canvasRect.getX()) / scale),
                 (int) std::floor (((float) pos.y - canvasRect.getY()) / scale) };
    }

    // Screen pixels per canvas pixel.
    float canvasScale() const  { return canvasRect.getWidth() / (float) Flipbook::width; }

    // Zoom 1 is the canvas as large as fits; pan moves its centre from the
    // view's. It may be pushed partly out of view, never all the way.
    void placeCanvas()
    {
        const auto fitted = juce::RectanglePlacement (juce::RectanglePlacement::centred)
                                .appliedTo (juce::Rectangle<float> ((float) Flipbook::width, (float) Flipbook::height),
                                            viewBounds.toFloat());
        const auto size = fitted.getWidth() * zoom;
        const auto w = size, h = size * (float) Flipbook::height / (float) Flipbook::width;
        const auto view = viewBounds.toFloat();
        constexpr float keep = 48.0f;

        pan.x = juce::jlimit (-(view.getWidth() + w) / 2.0f + keep, (view.getWidth() + w) / 2.0f - keep, pan.x);
        pan.y = juce::jlimit (-(view.getHeight() + h) / 2.0f + keep, (view.getHeight() + h) / 2.0f - keep, pan.y);

        canvasRect = juce::Rectangle<float> (w, h).withCentre (view.getCentre() + pan);
        canvasBounds = canvasRect.getSmallestIntegerContainer().getIntersection (viewBounds);
        repaint (viewBounds);
    }

    // To `newZoom`, the canvas pixel under `at` staying under it.
    void zoomAround (juce::Point<float> at, float newZoom)
    {
        newZoom = juce::jlimit (0.5f, 16.0f, newZoom);
        const auto canvasPoint = (at - canvasRect.getPosition()) / canvasScale();
        const auto oldZoom = zoom;
        zoom = newZoom;
        placeCanvas();

        const auto newScale = canvasScale();
        const auto topLeft = at - canvasPoint * newScale;
        pan += topLeft - canvasRect.getPosition();
        juce::ignoreUnused (oldZoom);
        placeCanvas();
    }

    void fitCanvas()
    {
        zoom = 1.0f;
        pan = {};
        placeCanvas();
    }

    // Two fingers: the canvas point between them stays between them, and
    // their spread is the zoom.
    void startPinch()
    {
        dragKind = DragKind::pinch;
        const auto a = touches.begin()->second, b = std::next (touches.begin())->second;
        pinchDistance = juce::jmax (1.0f, a.getDistanceFrom (b));
        pinchZoom = zoom;
        pinchCanvasPoint = ((a + b) / 2.0f - canvasRect.getPosition()) / canvasScale();
    }

    void updatePinch()
    {
        if (touches.size() < 2)
            return;

        const auto a = touches.begin()->second, b = std::next (touches.begin())->second;
        zoom = juce::jlimit (0.5f, 16.0f, pinchZoom * a.getDistanceFrom (b) / pinchDistance);
        placeCanvas();

        const auto topLeft = (a + b) / 2.0f - pinchCanvasPoint * canvasScale();
        pan += topLeft - canvasRect.getPosition();
        placeCanvas();
    }

    // What the first finger did before the second came down.
    void cancelEdit()
    {
        touchEdited = false;

        if (undoStack.empty())
            return;

        book = undoStack.back();
        undoStack.pop_back();
        canvasChanged();
    }

    // The zoom, in the view's corner, once it is not the fitted one; a tap
    // on it fits the canvas again.
    juce::Rectangle<int> zoomLabelBounds() const
    {
        if (zoom == 1.0f && pan == juce::Point<float>())
            return {};

        return viewBounds.withSizeKeepingCentre (viewBounds.getWidth() - 12, viewBounds.getHeight() - 12)
                         .removeFromTop (22).removeFromRight (64);
    }

    void toggleFullScreen()
    {
        auto* window = findParentComponentOfClass<juce::ResizableWindow>();

        if (window == nullptr)
            return;

        if (isTouchUi)
        {
            // No system full screen for a window of ours there: it is made
            // as large as the screen, and back.
            if (boundsBeforeFullScreen.isEmpty())
            {
                boundsBeforeFullScreen = window->getBounds();
                window->setBounds (usableScreenArea());
            }
            else
            {
                window->setBounds (boundsBeforeFullScreen);
                boundsBeforeFullScreen = {};
            }

            return;
        }

        window->setFullScreen (! window->isFullScreen());
    }

    void paintCanvas (juce::Graphics& g)
    {
        juce::Graphics::ScopedSaveState saved (g);
        g.reduceClipRegion (viewBounds);

        // What is under the paper, if there is none: what will show through.
        if (book.getPaper() == Flipbook::clear)
            g.fillCheckerBoard (canvasRect, 16.0f, 16.0f, juce::Colour (0xff4a4a52), juce::Colour (0xff3a3a42));

        g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality);

        if (! currentImage.isValid())
            currentImage = book.render (currentFrame);

        g.drawImage (currentImage, canvasRect);

        // The frame before, faintly over this one: where the drawing was.
        if (onionButton.getToggleState() && currentFrame > 0 && ! playing)
        {
            if (! onionImage.isValid())
                onionImage = renderOnion (currentFrame - 1);

            g.setOpacity (0.3f);
            g.drawImage (onionImage, canvasRect);
            g.setOpacity (1.0f);
        }

        // The brush's footprint under the pointer.
        if (hoverPoint && brush.tool != Flipbook::Tool::fill && ! playing)
        {
            const auto scale = canvasScale();
            const auto d = (float) brush.size * scale;
            const auto centre = canvasRect.getPosition()
                                + (hoverPoint->toFloat() + juce::Point<float> (0.5f, 0.5f)) * scale;
            g.setColour (juce::Colours::white.withAlpha (0.6f));
            g.drawEllipse (juce::Rectangle<float> (d, d).withCentre (centre), 1.0f);
        }

        g.setColour (juce::Colour (0xff3a3a42));
        g.drawRect (canvasRect.expanded (1.0f), 1.0f);

        if (const auto label = zoomLabelBounds(); ! label.isEmpty())
        {
            g.setColour (juce::Colours::black.withAlpha (0.6f));
            g.fillRoundedRectangle (label.toFloat(), 4.0f);
            g.setColour (juce::Colours::white.withAlpha (0.85f));
            g.setFont (uiFont (fonts::small));
            g.drawText (juce::String (juce::roundToInt (canvasScale() * 100.0f)) + " %", label,
                        juce::Justification::centred);
        }
    }

    // The layers of a frame without their paper, tinted, for the onion skin.
    juce::Image renderOnion (int frame) const
    {
        auto copy = book;
        copy.setPaper (Flipbook::clear);
        auto image = copy.render (frame);
        image.multiplyAllAlphas (1.0f);
        return image;
    }

    void beginStroke (juce::Point<int> at)
    {
        if (playing)
            setPlaying (false);

        pushUndo();

        if (brush.tool == Flipbook::Tool::fill)
        {
            book.fill (currentLayer, currentFrame, at, brush);
            canvasChanged();
            return;
        }

        dragKind = DragKind::stroke;
        lastPoint = at;
        book.drawLine (currentLayer, currentFrame, at, at, brush);
        canvasChanged();
    }

    void continueStroke (juce::Point<int> at)
    {
        if (at == lastPoint)
            return;

        book.drawLine (currentLayer, currentFrame, lastPoint, at, brush);
        lastPoint = at;
        canvasChanged();
    }

    void endStroke()
    {
        frameThumbnails.erase (currentFrame);
        repaint (framesBounds);
    }

    //==============================================================================
    // Frames: the strip of thumbnails, then a "+".

    juce::Rectangle<int> frameCellBounds (int index) const
    {
        return { framesBounds.getX() + index * (thumbWidth + thumbGap) - framesScroll,
                 framesBounds.getCentreY() - thumbHeight / 2, thumbWidth, thumbHeight };
    }

    std::optional<int> frameAt (juce::Point<int> pos) const
    {
        for (int i = 0; i < book.getNumFrames(); ++i)
            if (frameCellBounds (i).contains (pos))
                return i;

        return std::nullopt;
    }

    juce::Rectangle<int> addFrameBounds() const  { return frameCellBounds (book.getNumFrames()).withWidth (thumbHeight); }

    void setFramesScroll (int scroll)
    {
        const auto content = (book.getNumFrames() + 1) * (thumbWidth + thumbGap);
        framesScroll = juce::jlimit (0, juce::jmax (0, content - framesBounds.getWidth()), scroll);
        repaint (framesBounds);
    }

    void keepCurrentFrameInView()
    {
        const auto cell = frameCellBounds (currentFrame);

        if (cell.getX() < framesBounds.getX())
            setFramesScroll (framesScroll - (framesBounds.getX() - cell.getX()));
        else if (cell.getRight() > framesBounds.getRight() - thumbHeight)
            setFramesScroll (framesScroll + (cell.getRight() - framesBounds.getRight() + thumbHeight + thumbGap));
        else
            setFramesScroll (framesScroll);
    }

    void paintFrames (juce::Graphics& g)
    {
        juce::Graphics::ScopedSaveState clip (g);
        g.reduceClipRegion (framesBounds);
        g.setImageResamplingQuality (juce::Graphics::mediumResamplingQuality);

        for (int i = 0; i < book.getNumFrames(); ++i)
        {
            const auto cell = frameCellBounds (i);

            if (! cell.intersects (framesBounds))
                continue;

            paintPaper (g, cell);
            g.drawImage (getFrameThumbnail (i), cell.toFloat(), juce::RectanglePlacement::stretchToFit);

            const auto number = cell.withTrimmedTop (cell.getHeight() - 14).withWidth (26);
            g.setColour (juce::Colour (0x99000000));
            g.fillRect (number);
            g.setColour (juce::Colour (0xffd8d8de));
            g.setFont (uiFont (fonts::small));
            g.drawText (juce::String (i + 1), number, juce::Justification::centred);

            const bool current = i == currentFrame;
            g.setColour (current ? accent : juce::Colour (0xff4a4a52));
            g.drawRect (cell.expanded (current ? 2 : 1), current ? 2 : 1);
        }

        const auto add = addFrameBounds();
        g.setColour (juce::Colour (0xff2d2d33));
        g.fillRoundedRectangle (add.toFloat(), 4.0f);
        g.setColour (juce::Colour (0xffe8e8ec));
        g.fillPath (icons::make (Icon::plus, add.toFloat().withSizeKeepingCentre (20.0f, 20.0f)));
    }

    void clickFrames (const juce::MouseEvent& e)
    {
        const auto pos = e.getPosition();

        if (addFrameBounds().contains (pos))
        {
            // A new frame after the last, which is where a flipbook grows.
            pushUndo();
            book.insertFrame (book.getNumFrames());
            selectFrame (book.getNumFrames() - 1);
            canvasChanged();
            return;
        }

        // A drag anywhere along the strip scrolls it.
        dragKind = DragKind::frames;
        framesScrollAtPress = framesScroll;

        const auto frame = frameAt (pos);

        if (! frame)
            return;

        selectFrame (*frame);

        if (e.mods.isPopupMenu())
            showFrameMenu (*frame);
        else
            startLongPress ([this, index = *frame] { showFrameMenu (index); });
    }

    void showFrameMenu (int frame)
    {
        juce::PopupMenu menu;
        menu.addItem (1, TRANS ("Copy Frame"), true, false);
        menu.addItem (2, TRANS ("Paste Frame"), ! frameClipboard().empty());
        menu.addItem (3, TRANS ("Duplicate Frame"));
        menu.addItem (4, TRANS ("Insert Empty Frame Before"));
        menu.addSeparator();
        menu.addItem (5, TRANS ("Delete Frame"));

        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                .withTargetScreenArea (localAreaToGlobal (frameCellBounds (frame))),
                            [safe = juce::Component::SafePointer (this), frame] (int result)
        {
            if (safe == nullptr)
                return;

            safe->currentFrame = frame;

            switch (result)
            {
                case 1: safe->copyFrame(); break;
                case 2: safe->pasteFrame(); break;
                case 3:
                    safe->pushUndo();
                    safe->book.insertFrameCopy (frame + 1, frame);
                    safe->selectFrame (frame + 1);
                    safe->canvasChanged();
                    break;
                case 4:
                    safe->pushUndo();
                    safe->book.insertFrame (frame);
                    safe->selectFrame (frame);
                    safe->canvasChanged();
                    break;
                case 5: safe->deleteFrame(); break;
                default: break;
            }
        });
    }

    // Shared by every open editor, so a frame can be carried from one pad's
    // flipbook to another's.
    static std::vector<Flipbook::Cell>& frameClipboard()
    {
        static std::vector<Flipbook::Cell> clipboard;
        return clipboard;
    }

    void copyFrame()
    {
        frameClipboard() = book.copyFrame (currentFrame);
        repaint (framesBounds);
    }

    // Pasted over the current frame, as a picture pasted over a selection.
    void pasteFrame()
    {
        if (frameClipboard().empty())
            return;

        pushUndo();
        book.pasteFrame (currentFrame, frameClipboard());
        canvasChanged();
    }

    void deleteFrame()
    {
        pushUndo();
        book.removeFrame (currentFrame);
        selectFrame (juce::jmin (currentFrame, book.getNumFrames() - 1));
        canvasChanged();
    }

    void selectFrame (int frame)
    {
        frame = juce::jlimit (0, book.getNumFrames() - 1, frame);

        if (frame != currentFrame)
        {
            currentFrame = frame;
            currentImage = {};
            onionImage = {};
        }

        keepCurrentFrameInView();
        repaint();
    }

    //==============================================================================
    // Thumbnails, rendered once and kept until what they show changes.

    const juce::Image& getFrameThumbnail (int frame)
    {
        auto& thumb = frameThumbnails[frame];

        if (! thumb.isValid())
        {
            auto copy = book;
            copy.setPaper (Flipbook::clear);
            thumb = copy.render (frame).rescaled (thumbWidth * 2, thumbHeight * 2, juce::Graphics::mediumResamplingQuality);
        }

        return thumb;
    }

    juce::Image getLayerThumbnail (int layer) const
    {
        Flipbook single = book;
        single.setPaper (Flipbook::clear);

        for (int i = 0; i < single.getNumLayers(); ++i)
            single.setLayerVisible (i, i == layer);

        return single.render (currentFrame).rescaled (112, 63, juce::Graphics::mediumResamplingQuality);
    }

    //==============================================================================
    // Playback, always looping, at the pad's speed.

    void setPlaying (bool shouldPlay)
    {
        playing = shouldPlay;
        playButton.setIcon (playing ? Icon::pause : Icon::play);

        if (playing)
            startTimer (juce::jmax (1, juce::roundToInt (frameSeconds * 1000.0)));
        else
            stopTimer();

        repaint();
    }

    void timerCallback() override
    {
        selectFrame (currentFrame + 1 < book.getNumFrames() ? currentFrame + 1 : 0);
    }

    //==============================================================================
    // Undo: the whole flipbook before each change. Cheap -- a copy shares
    // every cell -- so a hundred steps cost only what was drawn over.

    void pushUndo()
    {
        undoStack.push_back (book);
        redoStack.clear();

        if (undoStack.size() > 100)
            undoStack.erase (undoStack.begin());

        updateUndoButtons();
    }

    void updateUndoButtons()
    {
        undoButton.setEnabled (! undoStack.empty());
        redoButton.setEnabled (! redoStack.empty());
    }

    void undo()
    {
        if (undoStack.empty())
            return;

        redoStack.push_back (book);
        book = undoStack.back();
        undoStack.pop_back();
        structureChanged();
    }

    void redo()
    {
        if (redoStack.empty())
            return;

        undoStack.push_back (book);
        book = redoStack.back();
        redoStack.pop_back();
        structureChanged();
    }

    // After an undo: frames and layers may have come or gone.
    void structureChanged()
    {
        updateUndoButtons();
        frameThumbnails.clear();
        currentLayer = juce::jlimit (0, book.getNumLayers() - 1, currentLayer);
        currentFrame = juce::jlimit (0, book.getNumFrames() - 1, currentFrame);
        canvasChanged();
    }

    // Something drawn or rearranged: redraw, and save shortly.
    void canvasChanged()
    {
        currentImage = {};
        onionImage = {};

        // A structural change can move any frame's picture; a stroke only
        // this one's, and that is dropped when the stroke ends.
        if (dragKind != DragKind::stroke)
            frameThumbnails.clear();

        currentLayer = juce::jlimit (0, book.getNumLayers() - 1, currentLayer);
        currentFrame = juce::jlimit (0, book.getNumFrames() - 1, currentFrame);
        dirty = true;
        saveLater.startTimer (600);
        keepCurrentFrameInView();
        repaint();
    }

    //==============================================================================
    // A long press: the right-click a finger has.

    void startLongPress (std::function<void()> action)
    {
        longPressAction = std::move (action);
        longPressStart = getMouseXYRelative();
        longPress.callback = [this]
        {
            longPress.stopTimer();

            if (juce::Desktop::getInstance().getMainMouseSource().isDragging()
                 && getMouseXYRelative().getDistanceFrom (longPressStart) < 8 && longPressAction)
                longPressAction();
        };
        longPress.startTimer (500);
    }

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
                    std::function<void()> onCloseCallback)
        : juce::DocumentWindow (title, juce::Colour (0xff1e1e22), juce::DocumentWindow::allButtons),
          editor (std::move (editorToShow)), onClose (std::move (onCloseCallback))
    {
        setContentNonOwned (editor.get(), true);
        useSystemTitleBar (*this);
        setResizable (true, false);
        setResizeLimits (720, 560, 4000, 3000);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        toFront (true);
        editor->grabKeyboardFocus();
    }

    FlipbookEditor& getEditor()  { return *editor; }

    void closeButtonPressed() override
    {
        if (editor->saveNow())
        {
            if (onClose)
                onClose();   // the owner destroys this window (deferred)

            return;
        }

        // Closing now would lose the drawing: say so, and let the user keep
        // it open (to try again, or free some space) or let it go.
        auto options = juce::MessageBoxOptions::makeOptionsOkCancel (
            juce::MessageBoxIconType::WarningIcon, TRANS ("The flipbook could not be saved"),
            TRANS ("Could not write") + " " + editor->getFile().getFullPathName()
                + "\n\n" + TRANS ("Close it anyway and lose what was drawn since the last save?"),
            TRANS ("Close Without Saving"), TRANS ("Keep Open"), this);

        juce::AlertWindow::showAsync (options, [safe = juce::Component::SafePointer (this)] (int result)
        {
            if (safe != nullptr && result == 1 && safe->onClose)
                safe->onClose();
        });
    }

    // Whether the window can go without losing anything: false, and the
    // user told, when the last save failed.
    bool closeQuietly()
    {
        return editor->saveNow();
    }

private:
    std::unique_ptr<FlipbookEditor> editor;
    std::function<void()> onClose;
};

} // namespace carve::app

#include "FlipbookEditor.h"
#include "TextFit.h"

namespace carve::app
{

namespace
{
    const juce::Colour panelColour { 0xff26262b };
    const juce::Colour railColour { 0xff212125 };

    juce::Colour onionColour (FlipbookEditor::OnionSide side)
    {
        return juce::Colour (side == FlipbookEditor::OnionSide::before ? 0xffe8201c : 0xff1464f0);
    }
}

FlipbookColourPicker::FlipbookColourPicker (juce::Colour current, juce::Colour originalColour)
    : original (originalColour)
{
    selector.setCurrentColour (current, juce::dontSendNotification);
    selector.setColour (juce::ColourSelector::backgroundColourId, panelColour);
    selector.addChangeListener (this);
    addAndMakeVisible (selector);

    resetButton.setButtonText (TRANS ("Original Colour"));
    resetButton.onClick = [this] { selector.setCurrentColour (original); };
    addAndMakeVisible (resetButton);

    setSize (240, 290);
}

FlipbookColourPicker::~FlipbookColourPicker()
{
    selector.removeChangeListener (this);
}

void FlipbookColourPicker::resized()
{
    auto area = getLocalBounds();
    resetButton.setBounds (area.removeFromBottom (28).reduced (8, 2));
    selector.setBounds (area);
}

void FlipbookColourPicker::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (onChange)
        onChange (selector.getCurrentColour().withAlpha (1.0f));
}

//==============================================================================
FlipbookSizePicker::FlipbookSizePicker (int currentSize)
    : current (currentSize)
{
    constexpr int rows = ((int) visual::Flipbook::brushSizes.size() + columns - 1) / columns;
    setSize (2 * margin + columns * cellSize, 2 * margin + rows * cellSize);
}

float FlipbookSizePicker::dotDiameter (int size, float room)
{
    // The thickest fills the room; the rest in proportion, and a pixel's a
    // dot that can still be seen.
    return juce::jmax (1.5f, (float) size * room / (float) visual::Flipbook::brushSizes.back());
}

juce::Rectangle<int> FlipbookSizePicker::cellBounds (int index) const
{
    return { margin + (index % columns) * cellSize, margin + (index / columns) * cellSize, cellSize, cellSize };
}

void FlipbookSizePicker::paint (juce::Graphics& g)
{
    g.setFont (uiFont (fonts::small));

    for (int i = 0; i < (int) visual::Flipbook::brushSizes.size(); ++i)
    {
        const auto size = visual::Flipbook::brushSizes[(size_t) i];
        const auto cell = cellBounds (i).reduced (2);
        const bool chosen = size == current;

        // As in the panel: what is chosen is in the accent, on a tint.
        g.setColour (chosen ? palette::accent().withAlpha (0.18f) : juce::Colours::transparentBlack);
        g.fillRoundedRectangle (cell.toFloat(), 4.0f);

        auto area = cell;
        const auto label = area.removeFromBottom (14);
        const auto d = dotDiameter (size, (float) area.getHeight() - 4.0f);
        g.setColour (chosen ? palette::accent() : juce::Colour (0xffe8e8ec));
        g.fillEllipse (area.toFloat().withSizeKeepingCentre (d, d));

        g.setColour (chosen ? palette::accent() : juce::Colour (0xff9a9aa4));
        g.drawText (juce::String (size), label, juce::Justification::centred);
    }
}

void FlipbookSizePicker::mouseDown (const juce::MouseEvent& e)
{
    for (int i = 0; i < (int) visual::Flipbook::brushSizes.size(); ++i)
    {
        if (! cellBounds (i).contains (e.getPosition()))
            continue;

        current = visual::Flipbook::brushSizes[(size_t) i];
        repaint();

        if (onChoose)
            onChoose (current);

        if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
            box->dismiss();

        return;
    }
}

//==============================================================================
void HoldForMenuButton::openMenu()
{
    menuOpened = true;
    setState (buttonNormal);

    if (onMenu)
        onMenu();
}

void HoldForMenuButton::mouseDown (const juce::MouseEvent& e)
{
    menuOpened = false;

    if (e.mods.isPopupMenu())
    {
        openMenu();
        return;
    }

    IconButton::mouseDown (e);
    hold.begin (e, [this] { openMenu(); });
}

void HoldForMenuButton::mouseDrag (const juce::MouseEvent& e)
{
    hold.dragged (e);

    if (! menuOpened)
        IconButton::mouseDrag (e);
}

void HoldForMenuButton::mouseUp (const juce::MouseEvent& e)
{
    hold.released (e);

    if (! menuOpened)
        IconButton::mouseUp (e);
}

void HoldForMenuButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    IconButton::paintButton (g, highlighted, down);

    const auto corner = getLocalBounds().toFloat().reduced (4.0f).getBottomRight();
    juce::Path mark;
    mark.addTriangle (corner, corner.translated (-5.0f, 0.0f), corner.translated (0.0f, -5.0f));
    g.setColour (findColour (getToggleState() ? textColourOnId : textColourOffId));
    g.fillPath (mark);
}

//==============================================================================
FlipbookEditor::FlipbookEditor (Flipbook bookToEdit, juce::File fileToSave)
    : book (std::move (bookToEdit)), file (std::move (fileToSave))
{
    setWantsKeyboardFocus (true);

    // A pen held still on the paper is drawing a dot, not asking for a
    // menu, and the layer and frame lists time their own long press (see
    // pressHold): the app-wide one would end the stroke and open
    // each menu a second time.
    optOutOfLongPress (*this);

    // Icons alone, no boxes: the one in use, and a switch that is on, in the
    // accent on a tint of it, as everything chosen in the panel is.
    const auto setUp = [this] (std::initializer_list<IconButton*> buttons, float iconSize)
    {
        for (auto* button : buttons)
        {
            button->setFlat (true);
            button->setFilledWhenOn (true);
            button->setIconSize (iconSize);
            button->setColour (juce::TextButton::textColourOffId, juce::Colour (0xffc8c8d0));
            setAccentColour (*button, juce::TextButton::textColourOnId, palette::accent);
            setAccentColour (*button, juce::TextButton::buttonOnColourId, [] { return palette::accent().withAlpha (0.18f); });

            // The editor keeps the keyboard: Return after a click must not
            // press the button again, least of all Delete.
            button->setWantsKeyboardFocus (false);
            button->setMouseClickGrabsKeyboardFocus (false);
            addAndMakeVisible (*button);
        }
    };

    setUp ({ &penButton, &eraserButton, &fillButton, &rectangleSelectButton, &lassoButton,
             &undoButton, &redoButton, &fullScreenButton, &settingsButton, &layersButton }, 21.0f);
    setUp ({ &playButton, &onionButton, &duplicateFrameButton, &deleteFrameButton, &addFrameButton }, 20.0f);
    setUp ({ &thinnerButton, &thickerButton, &addLayerButton, &duplicateLayerButton, &deleteLayerButton }, 16.0f);

    penButton.setTooltip (TRANS ("Pen"));
    eraserButton.setTooltip (TRANS ("Eraser"));
    fillButton.setTooltip (TRANS ("Fill"));
    penButton.onClick = [this] { setTool (Flipbook::Tool::pen); };
    eraserButton.onClick = [this] { setTool (Flipbook::Tool::eraser); };
    fillButton.onClick = [this] { setTool (Flipbook::Tool::fill); };
    rectangleSelectButton.setTooltip (TRANS ("Rectangle Select"));
    lassoButton.setTooltip (TRANS ("Lasso Select"));
    rectangleSelectButton.onClick = [this] { setSelectTool (SelectTool::rectangle); };
    lassoButton.onClick = [this] { setSelectTool (SelectTool::lasso); };

    thinnerButton.setTooltip (TRANS ("Thinner ([)"));
    thickerButton.setTooltip (TRANS ("Thicker (])"));
    thinnerButton.onClick = [this] { stepBrushSize (-1); };
    thickerButton.onClick = [this] { stepBrushSize (1); };

    addLayerButton.setTooltip (TRANS ("Add Layer"));
    duplicateLayerButton.setTooltip (TRANS ("Duplicate Layer"));
    deleteLayerButton.setTooltip (TRANS ("Delete Layer"));
    addLayerButton.onClick = [this] { addLayer(); };
    duplicateLayerButton.onClick = [this] { duplicateLayer (currentLayer); };
    deleteLayerButton.onClick = [this] { deleteLayer (currentLayer); };
    updateLayerButtons();

    duplicateFrameButton.setTooltip (TRANS ("Duplicate Frame"));
    deleteFrameButton.setTooltip (TRANS ("Delete Frame"));
    duplicateFrameButton.onClick = [this] { duplicateFrame (currentFrame); };
    deleteFrameButton.onClick = [this] { deleteFrame(); };
    addFrameButton.setTooltip (TRANS ("Add Frame"));
    addFrameButton.onClick = [this] { addFrame (currentFrame + 1); };
    layersButton.setTooltip (TRANS ("Layers"));
    layersButton.onClick = [this] { toggleSheet (Sheet::layers); };

    // Over the canvas, hidden until a selection tool has something for it.
    addChildComponent (selectionBar);
    selectionBar.copyButton.onClick = [this] { copySelection(); };
    selectionBar.cutButton.onClick = [this] { cutSelection(); };
    selectionBar.pasteButton.onClick = [this] { pasteSelection(); };
    selectionBar.deleteButton.onClick = [this] { deleteSelection(); };
    selectionBar.doneButton.onClick = [this] { commitFloating(); };
    selectionBar.cancelButton.onClick = [this] { cancelFloating(); };

    playButton.setTooltip (TRANS ("Play (space)"));
    playButton.onClick = [this] { setPlaying (! playing); };

    onionButton.setTooltip (TRANS ("Onion skin: the frames beside this one, faintly. Right-click or hold to choose which"));
    onionButton.setClickingTogglesState (true);
    onionButton.setToggleState (view.onion.shown, juce::dontSendNotification);
    onionButton.onClick = [this]
    {
        auto onion = view.onion;
        onion.shown = onionButton.getToggleState();
        setOnion (onion);
    };
    onionButton.onMenu = [this] { showOnionMenu(); };

    speedButton.setTooltip (TRANS ("Speed"));
    speedButton.setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    speedButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xffc8c8d0));
    speedButton.setWantsKeyboardFocus (false);
    speedButton.setMouseClickGrabsKeyboardFocus (false);
    speedButton.onClick = [this] { showSpeedMenu(); };
    firstFinger.play = [this] (FirstFingerWait::Step step, const juce::MouseEvent& e)
    {
        if (step == FirstFingerWait::Step::press)
            beginCanvasPress (e);
        else
            mouseDrag (e);
    };

    addAndMakeVisible (speedButton);
    updateSpeed();

    // In words, and always there: what is drawn is in no song until this.
    placeButton.setWantsKeyboardFocus (false);
    placeButton.setMouseClickGrabsKeyboardFocus (false);
    placeButton.onClick = [this] { placeInSong(); };
    addChildComponent (placeButton);

    // Undo and redo as buttons too: a finger has no keyboard.
    fullScreenButton.setTooltip (TRANS ("Full screen"));
    fullScreenButton.onClick = [this] { toggleFullScreen(); };

    settingsButton.setTooltip (TRANS ("Settings"));
    settingsButton.onClick = [this] { showSettingsMenu(); };

    undoButton.setTooltip (TRANS ("Undo"));
    redoButton.setTooltip (TRANS ("Redo"));
    undoButton.onClick = [this] { undo(); };
    redoButton.onClick = [this] { redo(); };
    updateUndoButtons();

    saveLater.callback = [this] { saveNow(); };
    noticeOver.callback = [this]
    {
        noticeOver.stopTimer();
        notice.clear();
        repaint (barBounds);
    };

    setTool (Flipbook::Tool::pen);
    setSize (1000, 640);
}

FlipbookEditor::~FlipbookEditor()
{
    saveNow();
}

void FlipbookEditor::setView (const View& newView)
{
    view = newView;
    onionButton.setToggleState (view.onion.shown, juce::dontSendNotification);
    resized();
    frameThumbnails.clear();
    repaint();
}

juce::String FlipbookEditor::backdropName (Backdrop backdrop)
{
    switch (backdrop)
    {
        case Backdrop::checker: break;
        case Backdrop::black:   return "black";
        case Backdrop::white:   return "white";
        case Backdrop::grey10:  return "grey10";
        case Backdrop::grey50:  return "grey50";
    }

    return "checker";
}

FlipbookEditor::Backdrop FlipbookEditor::backdropFromName (const juce::String& name)
{
    for (auto backdrop : { Backdrop::black, Backdrop::white, Backdrop::grey10, Backdrop::grey50 })
        if (name == backdropName (backdrop))
            return backdrop;

    return Backdrop::checker;
}

bool FlipbookEditor::saveNow()
{
    saveLater.stopTimer();

    if (! dirty)
        return true;

    saveFailed = ! bookAsSeen().save (file, getFrameSeconds());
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

void FlipbookEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff1e1e22));

    // The panel down the side and the bar along the bottom.
    g.setColour (panelColour);
    g.fillRect (panelBounds);
    g.fillRect (barBounds);
    g.setColour (railColour);
    g.fillRect (railBounds);
    g.setColour (juce::Colour (0xff3a3a42));

    if (! compact)
        g.fillRect (railBounds.withSizeKeepingCentre (railWidth - 20, 1).withY (railDividerY));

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
    else if (notice.isNotEmpty())
    {
        g.setColour (juce::Colour (0xffc8c8d0));
        g.setFont (uiFont (fonts::small));
        g.drawText (notice, statusBounds, juce::Justification::centredRight);
    }
}

void FlipbookEditor::resized()
{
    compact = getWidth() < compactBelow;

    // What each layout has no place for.
    const bool showsLayers = ! compact || sheet == Sheet::layers, showsBrush = ! compact || sheet == Sheet::brush,
               showsFrames = ! compact || sheet != Sheet::layers;

    for (auto* button : { &addLayerButton, &duplicateLayerButton, &deleteLayerButton })
        button->setVisible (showsLayers);

    for (auto* button : { &thinnerButton, &thickerButton })
        button->setVisible (showsBrush);

    for (juce::Component* button : std::initializer_list<juce::Component*> { &playButton, &speedButton, &onionButton, &duplicateFrameButton })
        button->setVisible (showsFrames);

    deleteFrameButton.setVisible (! compact);   // in the frame's menu
    settingsButton.setVisible (! compact);      // it is for the panel's side
    addFrameButton.setVisible (compact && showsFrames);
    layersButton.setVisible (compact);
    layersButton.setToggleState (sheet == Sheet::layers, juce::dontSendNotification);

    if (compact)
        return layOutCompact();

    sizeButtonBounds = {};
    auto area = getLocalBounds();
    barBounds = area.removeFromBottom (barHeight);
    panelBounds = view.panelOnRight ? area.removeFromRight (panelWidth) : area.removeFromLeft (panelWidth);

    // Canvas: its own shape in what is left, as large as fits at zoom 1, then
    // zoomed and panned (see placeCanvas).
    viewBounds = area.reduced (16);
    placeCanvas();

    // The rail, at the window's edge whichever side the panel is on: the
    // tools and undo from the top, the window's own buttons at the foot.
    auto column = panelBounds;
    railBounds = view.panelOnRight ? column.removeFromRight (railWidth) : column.removeFromLeft (railWidth);

    {
        constexpr int margin = 6, dividerSpace = 12, numButtons = 9;
        auto rail = railBounds.reduced (4, margin);

        // Closer together in a window too short for them all.
        const auto step = juce::jmin (isTouchUi ? 46 : 42, (rail.getHeight() - dividerSpace) / numButtons);

        for (auto* button : { &penButton, &eraserButton, &fillButton, &rectangleSelectButton, &lassoButton })
            button->setBounds (rail.removeFromTop (step).reduced (0, 1));

        railDividerY = rail.removeFromTop (dividerSpace).getCentreY();
        undoButton.setBounds (rail.removeFromTop (step).reduced (0, 1));
        redoButton.setBounds (rail.removeFromTop (step).reduced (0, 1));
        settingsButton.setBounds (rail.removeFromBottom (step).reduced (0, 1));
        fullScreenButton.setBounds (rail.removeFromBottom (step).reduced (0, 1));
    }

    // The column, top down.
    column.reduce (10, 10);
    brushRowBounds = column.removeFromTop (sizeRowHeight() + brushRowGap + brushRowHeight());
    auto sizeRow = brushRowBounds.withHeight (sizeRowHeight());
    thinnerButton.setBounds (sizeRow.removeFromLeft (sizeRowHeight()));
    thickerButton.setBounds (sizeRow.removeFromRight (sizeRowHeight()));
    column.removeFromTop (10);
    paletteBounds = column.removeFromTop (swatchSize * 4 + swatchGap * 3);
    column.removeFromTop (14);
    layersBounds = column;

    auto layerHeader = layerHeaderBounds();
    for (auto* button : { &addLayerButton, &deleteLayerButton, &duplicateLayerButton })
        button->setBounds (layerHeader.removeFromRight (layerHeaderHeight()));

    // The bar: play, the strip, what is done to its frames.
    auto bar = barBounds.reduced (8, 8);
    playButton.setBounds (bar.removeFromLeft (40).withSizeKeepingCentre (38, 38));

    if (placeButton.isVisible())
    {
        const auto height = isTouchUi ? 38 : 28;
        const auto width = textFit::widthFor (placeButton, 96, height);
        placeButton.setBounds (bar.removeFromRight (width).withSizeKeepingCentre (width, height));
        bar.removeFromRight (8);
    }

    for (juce::Button* button : std::initializer_list<juce::Button*> { &deleteFrameButton, &duplicateFrameButton, &onionButton })
        button->setBounds (bar.removeFromRight (40).withSizeKeepingCentre (38, 38));

    speedButton.setBounds (bar.removeFromRight (64).withSizeKeepingCentre (60, isTouchUi ? 38 : 28));

    statusBounds = barBounds.withTrimmedRight (8).withHeight (16);
    bar.reduce (8, 0);
    framesBounds = bar;
    keepCurrentFrameInView();
    updateSelectionBar();
}

void FlipbookEditor::mouseDown (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();

    pressHold.cancel();

    // A second finger on the canvas: the two of them zoom and pan, and
    // what the first one just drew was the start of that, not a line.
    if (e.source.isTouch() && viewBounds.contains (pos) && touches.size() == 1
         && touches.begin()->first != e.source.getIndex())
    {
        firstFinger.drop();

        if (touchEdited)
            cancelEdit();

        abandonSelectionDrag();

        touches[e.source.getIndex()] = e.position;
        fingerTaps.fingerDown (e.source.getIndex(), e.eventTime.toMilliseconds(), e.position.x, e.position.y);
        startPinch();
        return;
    }

    // A third: it may be tapping with the other two (see fingersTapped), and
    // draws nothing. The pinch is of two fingers, whichever two lead.
    if (e.source.isTouch() && viewBounds.contains (pos) && dragKind == DragKind::pinch)
    {
        touches[e.source.getIndex()] = e.position;
        fingerTaps.fingerDown (e.source.getIndex(), e.eventTime.toMilliseconds(), e.position.x, e.position.y);
        startPinch();
        return;
    }

    dragKind = DragKind::none;

    if (viewBounds.contains (pos))
    {
        if (e.source.isTouch())
        {
            if (touches.empty())
            {
                zoomBeforeTouch = zoom;
                panBeforeTouch = pan;
            }

            touches[e.source.getIndex()] = e.position;
            fingerTaps.fingerDown (e.source.getIndex(), e.eventTime.toMilliseconds(), e.position.x, e.position.y);
        }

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

        if (e.source.isTouch() && ! e.mods.isPopupMenu())
            firstFinger.hold (e);
        else
            beginCanvasPress (e);

        return;
    }

    if (sizeButtonBounds.contains (pos))    { toggleSheet (Sheet::brush); return; }
    if (brushRowBounds.contains (pos))      { clickBrushRow (pos); return; }
    if (paletteBounds.contains (pos))       { clickPalette (e); return; }
    if (layersBounds.contains (pos))        { clickLayers (e); return; }
    if (framesBounds.contains (pos))        { clickFrames (e); return; }
}

void FlipbookEditor::beginCanvasPress (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        return;

    // A selection may start off the canvas's edge, so the whole view takes
    // it; a stroke has to start on the canvas.
    if (selectTool != SelectTool::none)
    {
        beginSelectionDrag (e);
    }
    else if (canvasBounds.contains (e.getPosition()))
    {
        if (e.source.isTouch())
            redoBeforeEdit = redoStack;

        beginStroke (toCanvas (e.getPosition()));
        touchEdited = e.source.isTouch();
    }
}

void FlipbookEditor::mouseDrag (const juce::MouseEvent& e)
{
    pressHold.dragged (e);

    if (e.source.isTouch())
        fingerTaps.fingerMoved (e.source.getIndex(), e.position.x, e.position.y);

    if (firstFinger.isHolding() && e.source.isTouch())
    {
        firstFinger.add (FirstFingerWait::Step::move, e);
        return;
    }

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
    else if (dragKind == DragKind::select || dragKind == DragKind::moveSelection
              || dragKind == DragKind::scaleSelection)
    {
        continueSelectionDrag (e);
    }
    else if (dragKind == DragKind::frames)
    {
        // The strip follows a finger dragged along it (or a mouse, from
        // between the frames).
        setFramesScroll (framesScrollAtPress - e.getDistanceFromDragStartX());
    }
    else if (dragKind == DragKind::frame)
    {
        // A finger or a pen trembles as it holds: not yet a drag, which
        // would move the frame and leave the hold without its menu.
        if (frameDragged || e.source.getType() == juce::MouseInputSource::InputSourceType::mouse
             || PressHold::hasMoved (e))
            dragFrame (e.getPosition());
    }
    else if (dragKind == DragKind::colours)
    {
        setPaletteScroll (paletteScrollAtPress - e.getDistanceFromDragStartX());
    }
    else if (dragKind == DragKind::colour)
    {
        if (const auto swatch = swatchAt (e.getPosition()); swatch && brush.colour != *swatch + 1)
        {
            brush.colour = (Flipbook::Index) (*swatch + 1);
            repaint (panelBounds);
        }
    }
    else if (dragKind == DragKind::layer)
    {
        // A layer dragged up or down the list takes the place it is over.
        if (const auto over = layerAt (e.getPosition()); over && *over != draggedLayer)
        {
            if (! std::exchange (dragUndoPushed, true))
                pushUndo();

            book.moveLayer (draggedLayer, *over);
            draggedLayer = currentLayer = *over;
            canvasChanged();
        }
    }
}

void FlipbookEditor::mouseUp (const juce::MouseEvent& e)
{
    pressHold.released (e);

    // A tap, over before the wait is: drawn now, and ended below.
    if (e.source.isTouch())
        firstFinger.release();

    touches.erase (e.source.getIndex());

    const auto tapped = e.source.isTouch() ? fingerTaps.fingerUp (e.source.getIndex(), e.eventTime.toMilliseconds())
                                           : 0;

    // The pinch goes on until both fingers are up, and the one left on
    // the glass does not start drawing. Of three, the two left go on with it.
    if (dragKind == DragKind::pinch)
    {
        if (touches.empty())
        {
            dragKind = DragKind::none;

            if (tapped > 0)
                fingersTapped (tapped);
        }
        else if (touches.size() >= 2)
        {
            startPinch();
        }

        return;
    }

    if (dragKind == DragKind::stroke)
        endStroke();

    if (dragKind == DragKind::select || dragKind == DragKind::moveSelection || dragKind == DragKind::scaleSelection)
        endSelectionDrag (e);

    if (dragKind == DragKind::colours && ! PressHold::hasMoved (e))
        if (const auto swatch = swatchAt (e.getMouseDownPosition()))
            chooseColour (*swatch);

    // The current frame tapped: chosen already, so it is for its menu.
    const auto tappedAgain = std::exchange (currentFrameTapped, false) && dragKind == DragKind::frames && ! PressHold::hasMoved (e);

    // A frame held and let go where it was: the hold was for the menu.
    const auto heldFrame = dragKind == DragKind::frame && frameLiftedByHold && ! dragUndoPushed;

    dragKind = DragKind::none;
    touchEdited = false;
    redoBeforeEdit.clear();
    frameLiftedByHold = false;
    repaint (framesBounds);

    if (heldFrame)
        showFrameMenu (draggedFrame);
    else if (tappedAgain)
        showFrameMenu (currentFrame);
}

void FlipbookEditor::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (paletteBounds.contains (e.getPosition()))
        if (const auto swatch = swatchAt (e.getPosition()))
            showColourPicker ((Flipbook::Index) (*swatch + 1));
}

void FlipbookEditor::mouseMagnify (const juce::MouseEvent& e, float scaleFactor)
{
    if (viewBounds.contains (e.getPosition()))
        zoomAround (e.position, zoom * scaleFactor);
}

void FlipbookEditor::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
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

void FlipbookEditor::mouseMove (const juce::MouseEvent& e)
{
    // With a selection tool: what a press would do, in the pointer's shape.
    auto shape = juce::MouseCursor::NormalCursor;

    if (selectTool != SelectTool::none && viewBounds.contains (e.getPosition()))
    {
        static constexpr juce::MouseCursor::StandardCursorType handleCursors[]
        {
            juce::MouseCursor::TopLeftCornerResizeCursor, juce::MouseCursor::TopEdgeResizeCursor,
            juce::MouseCursor::TopRightCornerResizeCursor, juce::MouseCursor::RightEdgeResizeCursor,
            juce::MouseCursor::BottomRightCornerResizeCursor, juce::MouseCursor::BottomEdgeResizeCursor,
            juce::MouseCursor::BottomLeftCornerResizeCursor, juce::MouseCursor::LeftEdgeResizeCursor,
        };

        if (const auto handle = handleAt (e.getPosition()))
            shape = handleCursors[*handle];
        else if (const auto frame = selectionFrame(); frame && toScreen (*frame).contains (e.position))
            shape = juce::MouseCursor::DraggingHandCursor;
        else
            shape = juce::MouseCursor::CrosshairCursor;
    }

    setMouseCursor (shape);

    const auto hover = canvasBounds.contains (e.getPosition()) ? std::optional (toCanvas (e.getPosition()))
                                                               : std::nullopt;
    if (hover != hoverPoint)
    {
        hoverPoint = hover;
        repaint (viewBounds);
    }
}

void FlipbookEditor::mouseExit (const juce::MouseEvent&)
{
    hoverPoint.reset();
    repaint (viewBounds);
}

void FlipbookEditor::layOutCompact()
{
    constexpr int target = touchTarget::minimum;
    auto area = getLocalBounds();
    railBounds = {};

    // Along the top, what is not for drawing. The window's name and its way
    // out are above this already.
    barBounds = area.removeFromTop (target + 4);
    auto bar = barBounds.reduced (4, 2);
    undoButton.setBounds (bar.removeFromLeft (target));
    redoButton.setBounds (bar.removeFromLeft (target));

    if (placeButton.isVisible())
    {
        const auto width = textFit::widthFor (placeButton, 88, target - 6);
        placeButton.setBounds (bar.removeFromRight (width).reduced (0, 3));
        bar.removeFromRight (4);
    }

    fullScreenButton.setBounds (bar.removeFromRight (target));
    statusBounds = bar.reduced (4, 0);

    // The rest from the bottom up, the tools nearest the thumb.
    auto tools = area.removeFromBottom (target + 8).reduced (2, 4);
    constexpr int numCells = 7;
    int cell = 0;
    const auto nextCell = [&cell, tools]
    {
        const auto left = tools.getWidth() * cell / numCells, right = tools.getWidth() * (cell + 1) / numCells;
        ++cell;
        return juce::Rectangle<int> (tools.getX() + left, tools.getY(), right - left, tools.getHeight()).reduced (1, 0);
    };

    for (auto* button : { &penButton, &eraserButton, &fillButton, &rectangleSelectButton, &lassoButton })
        button->setBounds (nextCell());

    sizeButtonBounds = nextCell();
    layersButton.setBounds (nextCell());

    constexpr int margin = 10;
    brushRowBounds = paletteBounds = layersBounds = framesBounds = {};

    if (sheet == Sheet::layers)
    {
        // In place of the colours and the frames. As tall as the layers ask,
        // while the drawing still goes right across; with more of them than
        // that leaves room for, some of the drawing's height as well.
        const auto rows = book.getNumLayers() + 1;
        const auto heightFor = [rows, this] (int row) { return 2 * margin + layerHeaderHeight() + 4 + rows * row; };
        const auto beside = area.getHeight() - area.getWidth() * book.getHeight() / book.getWidth();
        const auto most = juce::jmax (beside, juce::jmin (heightFor (smallestCompactRow), area.getHeight() - 110));
        layersBounds = area.removeFromBottom (juce::jmin (heightFor (target), most)).reduced (margin);

        auto header = layerHeaderBounds();
        for (auto* button : { &addLayerButton, &deleteLayerButton, &duplicateLayerButton })
            button->setBounds (header.removeFromRight (target));
    }
    else
    {
        if (sheet == Sheet::brush)
        {
            brushRowBounds = area.removeFromBottom (2 * margin + sizeRowHeight() + brushRowGap + brushRowHeight()).reduced (margin);
            auto sizeRow = brushRowBounds.withHeight (sizeRowHeight());
            thinnerButton.setBounds (sizeRow.removeFromLeft (sizeRowHeight()));
            thickerButton.setBounds (sizeRow.removeFromRight (sizeRowHeight()));
        }

        paletteBounds = area.removeFromBottom (paletteScrolls() ? target + 4 : 84).reduced (6, 4);
        setPaletteScroll (paletteScroll);

        auto play = area.removeFromBottom (target + 4).reduced (4, 2);
        playButton.setBounds (play.removeFromLeft (target));
        speedButton.setBounds (play.removeFromLeft (70).reduced (3));

        for (juce::Button* button : std::initializer_list<juce::Button*> { &addFrameButton, &duplicateFrameButton, &onionButton })
            button->setBounds (play.removeFromRight (target + 4).reduced (2, 0));

        framesBounds = area.removeFromBottom (thumbHeight + 12).reduced (6, 0);
    }

    // All that is left: the drawing right across it, and what is over and
    // under the drawing for two fingers to start in.
    viewBounds = area;
    panelBounds = getLocalBounds().withTop (area.getBottom());
    placeCanvas();
    keepCurrentFrameInView();
    updateSelectionBar();
    repaint();
}

void FlipbookEditor::toggleSheet (Sheet wanted)
{
    sheet = sheet == wanted ? Sheet::none : wanted;
    resized();
    repaint();
}

bool FlipbookEditor::keyPressed (const juce::KeyPress& key)
{
    const auto cmd = juce::ModifierKeys::commandModifier;

    // With a selection, copy, cut and delete are of it; without, of the
    // frame. A paste is of whichever was copied last.
    if (key == juce::KeyPress ('z', cmd, 0))                                   { undo(); return true; }
    if (key == juce::KeyPress ('z', cmd | juce::ModifierKeys::shiftModifier, 0)
         || key == juce::KeyPress ('y', cmd, 0))                               { redo(); return true; }
    if (key == juce::KeyPress ('c', cmd, 0))                                   { hasSelection() ? copySelection() : copyFrame(); return true; }
    if (key == juce::KeyPress ('x', cmd, 0))                                   { cutSelection(); return true; }
    if (key == juce::KeyPress ('v', cmd, 0))                                   { selectionClipboard() ? pasteSelection() : pasteFrame(); return true; }
    if (key == juce::KeyPress ('a', cmd, 0))                                   { selectAll(); return true; }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) { hasSelection() ? deleteSelection() : deleteFrame(); return true; }
    if (key == juce::KeyPress::returnKey && floating)                         { commitFloating(); return true; }
    if (key == juce::KeyPress::escapeKey && hasSelection())                   { floating ? cancelFloating() : deselect(); return true; }
    if (key == juce::KeyPress::leftKey)                                        { selectFrame (currentFrame - 1); return true; }
    if (key == juce::KeyPress::rightKey)                                       { selectFrame (currentFrame + 1); return true; }
    if (key == juce::KeyPress::spaceKey)                                       { setPlaying (! playing); return true; }
    if (key == juce::KeyPress ('[') || key == juce::KeyPress (']'))           { stepBrushSize (key.getKeyCode() == ']' ? 1 : -1); return true; }
    if (key == juce::KeyPress ('=', cmd, 0) || key == juce::KeyPress ('+', cmd, 0)
         || key == juce::KeyPress (';', cmd, 0))                               { zoomAround (viewBounds.getCentre().toFloat(), zoom * 2.0f); return true; }
    if (key == juce::KeyPress ('-', cmd, 0))                                   { zoomAround (viewBounds.getCentre().toFloat(), zoom * 0.5f); return true; }
    if (key == juce::KeyPress ('0', cmd, 0))                                   { fitCanvas(); return true; }
    if (key == juce::KeyPress ('f', cmd | juce::ModifierKeys::ctrlModifier, 0)) { toggleFullScreen(); return true; }

    return false;
}

int FlipbookEditor::layerRowHeight() const
{
    const auto room = layersBounds.getHeight() - layerHeaderHeight() - 4;
    return juce::jlimit (22, compact ? touchTarget::minimum : 40, room / (book.getNumLayers() + 1));
}

void FlipbookEditor::setTool (Flipbook::Tool tool)
{
    // Painting puts any selection away: a selection that stayed would look
    // as though it kept the paint inside it, which it does not.
    commitFloating();
    selection.reset();
    selectTool = SelectTool::none;
    toolSizes.switchTool (brush, tool);
    updateToolButtons();
}

void FlipbookEditor::setSelectTool (SelectTool tool)
{
    commitFloating();
    selectTool = tool;
    updateToolButtons();
}

void FlipbookEditor::updateToolButtons()
{
    const auto painting = selectTool == SelectTool::none;
    penButton.setToggleState (painting && brush.tool == Flipbook::Tool::pen, juce::dontSendNotification);
    eraserButton.setToggleState (painting && brush.tool == Flipbook::Tool::eraser, juce::dontSendNotification);
    fillButton.setToggleState (painting && brush.tool == Flipbook::Tool::fill, juce::dontSendNotification);
    rectangleSelectButton.setToggleState (selectTool == SelectTool::rectangle, juce::dontSendNotification);
    lassoButton.setToggleState (selectTool == SelectTool::lasso, juce::dontSendNotification);
    updateSizeButtons();
    updateSelectionBar();
    repaint();
}

juce::Rectangle<int> FlipbookEditor::brushRowCell (int index) const
{
    if (index == 0)
        return brushRowBounds.withHeight (sizeRowHeight()).reduced (sizeRowHeight() + 2, 0);

    const int cell = brushRowBounds.getWidth() / Flipbook::numTones;
    return { brushRowBounds.getX() + (index - 1) * cell, brushRowBounds.getY() + sizeRowHeight() + brushRowGap,
             cell, brushRowHeight() };
}

void FlipbookEditor::paintBrushSize (juce::Graphics& g, juce::Rectangle<int> cell)
{
    // Among the phone's tools a tint says which is in use: there it is for
    // the size's own sheet being up.
    if (! compact || cell != sizeButtonBounds || sheet == Sheet::brush)
    {
        g.setColour (palette::accent().withAlpha (0.18f));
        g.fillRoundedRectangle (cell.toFloat(), 4.0f);
    }

    // As one of the phone's tools: the dot over its number.
    if (compact && cell == sizeButtonBounds)
    {
        const auto number = cell.removeFromBottom (18);
        const auto across = FlipbookSizePicker::dotDiameter (brush.size, (float) cell.getHeight() - 4.0f);
        g.setColour (palette::accent());
        g.fillEllipse (cell.toFloat().withSizeKeepingCentre (across, across));
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        g.drawText (juce::String (brush.size), number, juce::Justification::centred);
        return;
    }

    const auto chevron = cell.removeFromRight (20).toFloat().withSizeKeepingCentre (8.0f, 4.0f);
    juce::Path down;
    down.addTriangle (chevron.getTopLeft(), chevron.getTopRight(), chevron.getBottomLeft().withX (chevron.getCentreX()));
    g.setColour (juce::Colour (0xff9a9aa4));
    g.fillPath (down);

    const auto d = FlipbookSizePicker::dotDiameter (brush.size, (float) cell.getHeight() - 4.0f);
    const auto dot = cell.removeFromLeft (cell.getHeight() + 8);
    g.setColour (palette::accent());
    g.fillEllipse (dot.toFloat().withSizeKeepingCentre (d, d));

    g.setFont (uiFont (fonts::small, juce::Font::bold));
    g.drawText (juce::String (brush.size), cell, juce::Justification::centredLeft);
}

void FlipbookEditor::paintBrushRow (juce::Graphics& g)
{
    // Whatever is chosen in the panel is in the accent -- the tool's icon
    // and the size's dot on a tint, a ring round a tone or a colour,
    // the layer's outline -- so one rule reads for all of them.
    //
    // The size: its dot, the thickest filling the row, and its diameter, on
    // the tint of what is chosen -- a size is always chosen -- with a mark
    // that there are more under it.
    if (! sizeButtonBounds.isEmpty())
        paintBrushSize (g, sizeButtonBounds);

    if (brushRowBounds.isEmpty())
        return;

    paintBrushSize (g, brushRowCell (0).reduced (2));

    for (int i = 0; i < Flipbook::numTones; ++i)
    {
        const auto cell = brushRowCell (1 + i).reduced (3);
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

        // The chosen one ringed in the accent a pixel clear of the cell, so
        // the ring shows on the solid (white) tone as well as on the dots.
        if (chosen)
        {
            g.setColour (palette::accent());
            g.drawRect (cell.expanded (3), 2);
        }
        else
        {
            g.setColour (juce::Colour (0xff4a4a52));
            g.drawRect (cell.expanded (1), 1);
        }
    }
}

void FlipbookEditor::clickBrushRow (juce::Point<int> pos)
{
    for (int i = 0; i < numBrushCells; ++i)
    {
        if (! brushRowCell (i).contains (pos))
            continue;

        if (i == 0)
            showSizePicker();
        else
            brush.tone = (Flipbook::Tone) (i - 1);

        repaint (panelBounds);
        return;
    }
}

juce::String FlipbookEditor::getBrushRowTip (juce::Point<int> pos) const
{
    static const char* names[] { NEEDS_TRANS ("Brush size ([ and ])"),
                                 NEEDS_TRANS ("Solid"), NEEDS_TRANS ("Tone 10%"), NEEDS_TRANS ("Tone 25%"),
                                 NEEDS_TRANS ("Tone 50%"), NEEDS_TRANS ("Tone 75%") };
    static_assert (std::size (names) == numBrushCells);

    for (int i = 0; i < numBrushCells; ++i)
        if (brushRowCell (i).contains (pos))
            return TRANS (names[i]);

    return {};
}

void FlipbookEditor::showSizePicker()
{
    auto picker = std::make_unique<FlipbookSizePicker> (brush.size);
    picker->onChoose = [safe = juce::Component::SafePointer (this)] (int size)
    {
        if (safe != nullptr)
            safe->setBrushSize (size);
    };

    dragKind = DragKind::none;
    juce::CallOutBox::launchAsynchronously (std::move (picker), brushRowCell (0), this);
}

void FlipbookEditor::setBrushSize (int size)
{
    brush.size = size;
    updateSizeButtons();
    repaint (panelBounds);
    repaint (viewBounds);   // the footprint under the pointer
}

void FlipbookEditor::stepBrushSize (int steps)
{
    setBrushSize (FlipbookToolSizes::step (brush.size, steps));
}

void FlipbookEditor::updateSizeButtons()
{
    thinnerButton.setEnabled (brush.size > Flipbook::brushSizes.front());
    thickerButton.setEnabled (brush.size < Flipbook::brushSizes.back());
}

juce::Rectangle<int> FlipbookEditor::swatchBounds (int index) const
{
    const auto count = book.getNumColours();

    if (count > Flipbook::numDefaultColours)
    {
        // As large as lets them all into the same place, a pixel apart: with
        // a GIF's 256 they are small, but none is out of sight.
        int columns = 1;
        int side = 0;

        for (int c = 5; c <= 32; ++c)
        {
            const auto rows = (count + c - 1) / c;

            if (const auto s = juce::jmin (paletteBounds.getWidth() / c, paletteBounds.getHeight() / rows); s > side)
            {
                side = s;
                columns = c;
            }
        }

        const auto size = juce::jmin (swatchSize + swatchGap, side);
        const auto x0 = paletteBounds.getX() + (paletteBounds.getWidth() - columns * size) / 2;
        return { x0 + (index % columns) * size, paletteBounds.getY() + (index / columns) * size, size, size };
    }

    if (compact)
    {
        const auto gap = 4;

        if (paletteScrolls())
            return { paletteBounds.getX() + index * (40 + gap) - paletteScroll, paletteBounds.getY(), 40, paletteBounds.getHeight() };

        constexpr int across = Flipbook::numDefaultColours / 2;
        const auto w = (paletteBounds.getWidth() + gap) / across, rowHeight = (paletteBounds.getHeight() + gap) / 2;
        return { paletteBounds.getX() + (index % across) * w, paletteBounds.getY() + (index / across) * rowHeight, w - gap, rowHeight - gap };
    }

    const int column = index % 5, row = index / 5;
    const int x0 = paletteBounds.getX() + (paletteBounds.getWidth() - (5 * swatchSize + 4 * swatchGap)) / 2;
    return { x0 + column * (swatchSize + swatchGap), paletteBounds.getY() + row * (swatchSize + swatchGap),
             swatchSize, swatchSize };
}

bool FlipbookEditor::paletteScrolls() const
{
    // Ten across would be too narrow to hit, and a second row is height a
    // screen this small has not got. A GIF's many are fitted in as ever.
    return compact && getWidth() < 360 && book.getNumColours() <= Flipbook::numDefaultColours;
}

void FlipbookEditor::setPaletteScroll (int scroll)
{
    const auto content = swatchBounds (book.getNumColours() - 1).getRight() - swatchBounds (0).getX();
    paletteScroll = paletteScrolls() ? juce::jlimit (0, juce::jmax (0, content - paletteBounds.getWidth()), scroll) : 0;
    repaint (paletteBounds);
}

void FlipbookEditor::paintPalette (juce::Graphics& g)
{
    if (paletteBounds.isEmpty())
        return;

    // The ring round a chosen one is a little outside it.
    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (paletteBounds.expanded (4));

    if (book.getNumColours() > Flipbook::numDefaultColours)
    {
        for (int i = 0; i < book.getNumColours(); ++i)
        {
            g.setColour (book.getColour ((Flipbook::Index) (i + 1)));
            g.fillRect (swatchBounds (i).withTrimmedRight (1).withTrimmedBottom (1));
        }

        // Around the others' edges too: a ring inside so small a swatch
        // would leave none of its colour.
        const auto chosen = swatchBounds (brush.colour - 1).withTrimmedRight (1).withTrimmedBottom (1);
        g.setColour (juce::Colours::black);
        g.drawRect (chosen.expanded (3), 1);
        g.setColour (juce::Colours::white);
        g.drawRect (chosen.expanded (2), 2);
        return;
    }

    for (int i = 0; i < Flipbook::numDefaultColours; ++i)
    {
        const auto r = swatchBounds (i).toFloat();
        g.setColour (book.getColour ((Flipbook::Index) (i + 1)));
        g.fillRoundedRectangle (r, 4.0f);

        g.setColour (juce::Colour (0x33ffffff));
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);

        // Ringed outside the swatch, with the panel showing between: inside
        // it, a white ring vanished on the white swatch.
        if (brush.colour == i + 1)
        {
            g.setColour (palette::accent());
            g.drawRoundedRectangle (r.expanded (2.0f), 6.0f, 2.0f);
        }
    }
}

std::optional<int> FlipbookEditor::swatchAt (juce::Point<int> pos) const
{
    for (int i = 0; i < book.getNumColours(); ++i)
        if (swatchBounds (i).contains (pos))
            return i;

    return std::nullopt;
}

void FlipbookEditor::clickPalette (const juce::MouseEvent& e)
{
    const auto swatch = swatchAt (e.getPosition());

    if (! swatch)
        return;

    if (paletteScrolls())
    {
        // Chosen as it is let go: this may be the start of a scroll.
        dragKind = DragKind::colours;
        paletteScrollAtPress = paletteScroll;
        pressHold.begin (e, [this, index = *swatch]
        {
            chooseColour (index);
            showColourPicker (brush.colour);
        });
        return;
    }

    chooseColour (*swatch);

    // Swatches too small for a finger are slid over until the ring is on the
    // right one (see mouseDrag).
    if (book.getNumColours() > Flipbook::numDefaultColours)
        dragKind = DragKind::colour;

    // A double-click changes the colour (see mouseDoubleClick); held, the
    // same, for a finger.
    pressHold.begin (e, [this]
    {
        dragKind = DragKind::none;
        showColourPicker (brush.colour);   // slid onto, it may be another than was pressed
    });
}

void FlipbookEditor::chooseColour (int swatch)
{
    brush.colour = (Flipbook::Index) (swatch + 1);

    // Picking a colour is wanting to paint with it -- unless selecting.
    if (brush.tool == Flipbook::Tool::eraser && selectTool == SelectTool::none)
        setTool (Flipbook::Tool::pen);

    repaint (panelBounds);
}

void FlipbookEditor::showColourPicker (Flipbook::Index index)
{
    const bool paper = index == Flipbook::clear;
    const auto target = paper ? paperRowBounds().withTrimmedLeft (eyeWidth() + 4).removeFromLeft (56) : swatchBounds (index - 1);

    // A GIF's palette has no other colours to go back to than those it came
    // with, and which those were is not kept: the one it is now.
    const auto original = paper                                                  ? juce::Colours::white
                        : book.getNumColours() > Flipbook::numDefaultColours     ? book.getColour (index)
                                                                                 : Flipbook::getDefaultColour (index);
    auto picker = std::make_unique<FlipbookColourPicker> (paper ? book.getPaperColour() : book.getColour (index), original);
    pickerUndoPushed = false;

    picker->onChange = [safe = juce::Component::SafePointer (this), index, paper] (juce::Colour colour)
    {
        if (safe == nullptr)
            return;

        if (! std::exchange (safe->pickerUndoPushed, true))
            safe->pushUndo();

        // Colouring the paper is wanting it, as picking a colour is
        // wanting to paint with it.
        if (paper)
            safe->book.setPaperColour (colour), safe->book.setHasPaper (true);
        else
            safe->book.setColour (index, colour);

        safe->canvasChanged();
    };

    dragKind = DragKind::none;
    juce::CallOutBox::launchAsynchronously (std::move (picker), target, this);
}

juce::Rectangle<int> FlipbookEditor::paperRowBounds() const
{
    return layersBounds.withTrimmedTop (layerHeaderHeight() + 4 + book.getNumLayers() * layerRowHeight())
                       .withHeight (layerRowHeight());
}

juce::Rectangle<int> FlipbookEditor::layerRowBounds (int index) const
{
    const int fromTop = book.getNumLayers() - 1 - index;
    return { layersBounds.getX(), layersBounds.getY() + layerHeaderHeight() + 4 + fromTop * layerRowHeight(),
             layersBounds.getWidth(), layerRowHeight() - 2 };
}

juce::Rectangle<int> FlipbookEditor::eyeBounds (int index) const
{
    return layerRowBounds (index).removeFromLeft (eyeWidth()).withSizeKeepingCentre (20, 20);
}

juce::Rectangle<int> FlipbookEditor::paperEyeBounds() const
{
    return paperRowBounds().removeFromLeft (eyeWidth()).withSizeKeepingCentre (20, 20);
}

juce::Rectangle<int> FlipbookEditor::backdropButtonBounds (int index) const
{
    const int size = compact ? 26 : 14, gap = compact ? 6 : 3;
    const auto row = paperRowBounds().withTrimmedBottom (2);
    const auto x0 = row.getRight() - 4 - numBackdrops * size - (numBackdrops - 1) * gap;
    return { x0 + index * (size + gap), row.getCentreY() - size / 2, size, size };
}

std::optional<int> FlipbookEditor::backdropButtonAt (juce::Point<int> pos) const
{
    if (book.hasPaper())
        return std::nullopt;

    // A little more than each button, so a finger finds it; the gaps split.
    for (int i = 0; i < numBackdrops; ++i)
        if (backdropButtonBounds (i).expanded (1, 6).contains (pos))
            return i;

    return std::nullopt;
}

const char* FlipbookEditor::backdropLabel (Backdrop backdrop)
{
    switch (backdrop)
    {
        case Backdrop::checker: break;
        case Backdrop::black:   return NEEDS_TRANS ("Black");
        case Backdrop::white:   return NEEDS_TRANS ("White");
        case Backdrop::grey10:  return NEEDS_TRANS ("Grey 10%");
        case Backdrop::grey50:  return NEEDS_TRANS ("Grey 50%");
    }

    return NEEDS_TRANS ("Checkerboard");
}

void FlipbookEditor::chooseBackdrop (Backdrop backdrop)
{
    auto changed = view;
    changed.backdrop = backdrop;
    setView (changed);

    if (onViewChanged)
        onViewChanged (changed);
}

juce::String FlipbookEditor::getTooltip()
{
    if (const auto pos = getMouseXYRelative(); brushRowBounds.contains (pos))
        return getBrushRowTip (pos);

    if (const auto button = backdropButtonAt (getMouseXYRelative()))
        return TRANS ("Where There Is No Paper") + ": " + TRANS (backdropLabel ((Backdrop) *button));

    return {};
}

std::optional<int> FlipbookEditor::layerAt (juce::Point<int> pos) const
{
    for (int i = 0; i < book.getNumLayers(); ++i)
        if (layerRowBounds (i).contains (pos))
            return i;

    return std::nullopt;
}

void FlipbookEditor::paintLayers (juce::Graphics& g)
{
    if (layersBounds.isEmpty())
        return;

    auto header = layerHeaderBounds();
    g.setFont (uiFont (fonts::small, juce::Font::bold));
    g.setColour (juce::Colour (0xff9a9aa4));
    g.drawText (TRANS ("Layers"), header, juce::Justification::centredLeft);
    g.setFont (uiFont (fonts::small));
    g.drawText (juce::String (book.getNumLayers()) + " / " + juce::String (Flipbook::maxLayers),
                header.withRight (duplicateLayerButton.getX() - 4), juce::Justification::centredRight);

    for (int i = 0; i < book.getNumLayers(); ++i)
    {
        const auto row = layerRowBounds (i);
        const auto& layer = book.getLayer (i);
        const bool selected = i == currentLayer;

        g.setColour (selected ? juce::Colour (0xff3d3d45) : juce::Colour (0xff2d2d33));
        g.fillRoundedRectangle (row.toFloat(), 4.0f);

        if (selected)
        {
            g.setColour (palette::accent());
            g.drawRoundedRectangle (row.toFloat().reduced (0.75f), 4.0f, 1.5f);
        }

        g.setColour (layer.visible ? juce::Colour (0xffe8e8ec) : juce::Colour (0xff5e5e68));
        g.fillPath (icons::make (layer.visible ? Icon::eye : Icon::eyeClosed, eyeBounds (i).toFloat()));

        // The layer on this frame, small, over the paper.
        auto thumb = row.withTrimmedLeft (eyeWidth() + 4).removeFromLeft (56).withSizeKeepingCentre (56, juce::jmin (32, row.getHeight() - 8));

        // In its own shape: upright, or where many layers make the rows low.
        if (compact || book.getShape() == Flipbook::Shape::portrait)
            thumb = inCanvasShape (thumb);

        paintPaper (g, thumb.toFloat(), 4.0f);
        g.drawImage (getLayerThumbnail (i), thumb.toFloat(), juce::RectanglePlacement::stretchToFit);

        g.setColour (juce::Colour (0xffd8d8de));
        g.drawText (TRANS ("Layer") + " " + juce::String (i + 1),
                    row.withTrimmedLeft (eyeWidth() + 68), juce::Justification::centredLeft);
    }

    // The paper: the colour under everything, its eye putting it down or
    // taking it away, like a layer's, and a tap on the row colouring it.
    // While there is none, the row offers what shows through instead.
    const auto paper = paperRowBounds();
    g.setColour (juce::Colour (0xff2d2d33));
    g.fillRoundedRectangle (paper.toFloat().withTrimmedBottom (2), 4.0f);

    g.setColour (book.hasPaper() ? juce::Colour (0xffe8e8ec) : juce::Colour (0xff5e5e68));
    g.fillPath (icons::make (book.hasPaper() ? Icon::eye : Icon::eyeClosed, paperEyeBounds().toFloat()));

    if (book.hasPaper())
    {
        auto swatch = paper.withTrimmedLeft (eyeWidth() + 4).removeFromLeft (56).reduced (0, 6);
        g.setColour (book.getPaperColour());
        g.fillRect (swatch);
        g.setColour (juce::Colour (0xff4a4a52));
        g.drawRect (swatch);
        g.setColour (juce::Colour (0xffd8d8de));
        g.drawText (TRANS ("Paper"), paper.withTrimmedLeft (eyeWidth() + 68), juce::Justification::centredLeft);
        return;
    }

    g.setColour (juce::Colour (0xff8a8a94));
    g.drawText (TRANS ("Paper"), paper.withTrimmedLeft (eyeWidth() + 4).withRight (backdropButtonBounds (0).getX() - 4),
                juce::Justification::centredLeft, true);

    for (int i = 0; i < numBackdrops; ++i)
    {
        const auto button = backdropButtonBounds (i);
        const auto backdrop = (Backdrop) i;

        // Each painted as it would be, the checks small enough to show.
        paintBackdrop (g, button.toFloat(), 3.5f, backdrop);

        if (view.backdrop == backdrop)
        {
            g.setColour (palette::accent());
            g.drawRect (button.expanded (2), 2);
        }
        else
        {
            g.setColour (juce::Colour (0xff4a4a52));
            g.drawRect (button.expanded (1), 1);
        }
    }
}

void FlipbookEditor::paintPaper (juce::Graphics& g, juce::Rectangle<float> area, float checkSize) const
{
    if (book.hasPaper())
    {
        g.setColour (book.getPaperColour());
        g.fillRect (area);
    }
    else
    {
        paintBackdrop (g, area, checkSize, view.backdrop);
    }
}

void FlipbookEditor::paintBackdrop (juce::Graphics& g, juce::Rectangle<float> area, float checkSize, Backdrop backdrop)
{
    switch (backdrop)
    {
        case Backdrop::checker:
            // Faint: only enough to tell nothing from a grey drawn on purpose,
            // not so much that the checks are what is seen.
            g.fillCheckerBoard (area, checkSize, checkSize, juce::Colour (0xff45454b), juce::Colour (0xff3e3e44));
            return;
        case Backdrop::black:   g.setColour (juce::Colours::black); break;
        case Backdrop::white:   g.setColour (juce::Colours::white); break;
        case Backdrop::grey10:  g.setColour (juce::Colour (0xffe6e6e6)); break;
        case Backdrop::grey50:  g.setColour (juce::Colour (0xff808080)); break;
    }

    g.fillRect (area);
}

void FlipbookEditor::clickLayers (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();

    // A floating patch belongs to the layer it floats over: put down before
    // another is chosen or this one changes.
    commitFloating();

    if (paperRowBounds().contains (pos))
    {
        if (paperEyeBounds().expanded (compact ? 12 : 4).contains (pos))
        {
            pushUndo();
            book.setHasPaper (! book.hasPaper());
            canvasChanged();
        }
        else if (const auto button = backdropButtonAt (pos))
        {
            chooseBackdrop ((Backdrop) *button);
        }
        else
        {
            showColourPicker (Flipbook::clear);
        }

        return;
    }

    const auto layer = layerAt (pos);

    if (! layer)
        return;

    if (eyeBounds (*layer).expanded (compact ? 12 : 0).contains (pos))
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
    dragUndoPushed = false;
    dragKind = DragKind::layer;
    pressHold.begin (e, [this, index = *layer] { showLayerMenu (index); });
}

void FlipbookEditor::showLayerMenu (int layer)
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

        if (result == 1)
            safe->duplicateLayer (layer);
        else
            safe->deleteLayer (layer);
    });
}

void FlipbookEditor::addLayer()
{
    if (! book.canAddLayer())
        return;

    pushUndo();
    book.insertLayer (currentLayer + 1);
    ++currentLayer;
    canvasChanged();
}

void FlipbookEditor::duplicateLayer (int layer)
{
    if (! book.canAddLayer())
        return;

    pushUndo();
    book.duplicateLayer (layer);
    currentLayer = layer + 1;
    canvasChanged();
}

void FlipbookEditor::deleteLayer (int layer)
{
    pushUndo();
    book.removeLayer (layer);
    currentLayer = juce::jlimit (0, book.getNumLayers() - 1, layer - 1);
    canvasChanged();
}

void FlipbookEditor::updateLayerButtons()
{
    addLayerButton.setEnabled (book.canAddLayer());
    duplicateLayerButton.setEnabled (book.canAddLayer());
}

void FlipbookEditor::showSettingsMenu()
{
    juce::PopupMenu menu;

    menu.addItem (1, TRANS ("Panel on the Left"), true, ! view.panelOnRight);
    menu.addItem (2, TRANS ("Panel on the Right"), true, view.panelOnRight);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (settingsButton),
                        [safe = juce::Component::SafePointer (this)] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        auto changed = safe->view;
        changed.panelOnRight = result == 2;
        safe->setView (changed);

        if (safe->onViewChanged)
            safe->onViewChanged (changed);
    });
}

void FlipbookEditor::setOnion (const Onion& onion)
{
    view.onion = onion;
    onionButton.setToggleState (onion.shown, juce::dontSendNotification);
    repaint (viewBounds);

    if (onViewChanged)
        onViewChanged (view);
}

void FlipbookEditor::showOnionMenu()
{
    const auto& onion = view.onion;
    const bool both = onion.before && onion.after;

    juce::PopupMenu menu;
    menu.addItem (1, TRANS ("Frame Before (Red)"), true, onion.before && ! both);
    menu.addItem (2, TRANS ("Frame After (Blue)"), true, onion.after && ! both);
    menu.addItem (3, TRANS ("Both"), true, both);
    menu.addSeparator();
    menu.addItem (4, TRANS ("Loop: First and Last Side by Side"), true, onion.loops);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (onionButton),
                        [safe = juce::Component::SafePointer (this)] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        auto chosen = safe->view.onion;

        if (result == 4)
        {
            chosen.loops = ! chosen.loops;
        }
        else
        {
            chosen.before = result != 2;
            chosen.after = result != 1;
        }

        chosen.shown = true;   // chosen to be seen
        safe->setOnion (chosen);
    });
}

void FlipbookEditor::setPlaceInSong (std::function<juce::String (const juce::File&)> place,
                                     std::function<bool (const juce::File&)> isInSong)
{
    onPlaceInSong = std::move (place);
    isPlacedInSong = std::move (isInSong);
    updatePlaceButton();
}

void FlipbookEditor::updatePlaceButton()
{
    if (const bool shown = canPlaceInSong(); shown != placeButton.isVisible())
    {
        placeButton.setVisible (shown);
        resized();   // the frames take the room, or give it back
        repaint (barBounds);
    }
}

void FlipbookEditor::placeInSong()
{
    // The song shows the file, so what is on the canvas has to be in it; a
    // save that fails says so in the bar.
    if (! canPlaceInSong() || ! saveNow())
        return;

    notice = onPlaceInSong (file);
    updatePlaceButton();
    noticeOver.startTimer (4000);
    updateSpeed();
    repaint (barBounds);
}

//==============================================================================
double FlipbookEditor::getFrameSeconds() const
{
    if (const auto clip = getClipFrameSeconds ? getClipFrameSeconds() : std::nullopt)
        return juce::jlimit (1.0 / Flipbook::maxFrameRate, 2.0, *clip);

    return 1.0 / book.getFrameRate().value_or (Flipbook::defaultFrameRate);
}

void FlipbookEditor::setFrameRate (int framesPerSecond)
{
    if ((getClipFrameSeconds && getClipFrameSeconds()) || book.getFrameRate() == framesPerSecond)
        return;

    pushUndo();
    book.setFrameRate (framesPerSecond);
    updateSpeed();
    canvasChanged();
}

void FlipbookEditor::updateSpeed()
{
    const bool clips = getClipFrameSeconds && getClipFrameSeconds();
    speedButton.setButtonText (clips ? juce::String ("Clip")
                                     : juce::String (book.getFrameRate().value_or (Flipbook::defaultFrameRate)) + " fps");

    if (const auto interval = juce::jmax (1, juce::roundToInt (getFrameSeconds() * 1000.0));
        playing && getTimerInterval() != interval)
        startTimer (interval);
}

void FlipbookEditor::showSpeedMenu()
{
    updateSpeed();

    const bool clips = getClipFrameSeconds && getClipFrameSeconds();
    const auto current = book.getFrameRate().value_or (Flipbook::defaultFrameRate);
    juce::PopupMenu menu;

    // Said in the menu rather than a tooltip, which a finger never sees.
    if (clips)
    {
        menu.addItem (-1, TRANS ("The clip's Speed decides how fast it plays"), false);
        menu.addSeparator();
    }

    for (const auto rate : Flipbook::frameRates)
        menu.addItem (rate, juce::String (rate) + " fps", ! clips, ! clips && rate == current);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (speedButton),
                        [safe = juce::Component::SafePointer (this)] (int result)
    {
        if (safe != nullptr && result > 0)
            safe->setFrameRate (result);
    });
}

juce::Point<int> FlipbookEditor::toCanvas (juce::Point<int> pos) const
{
    const auto scale = canvasScale();
    return { (int) std::floor (((float) pos.x - canvasRect.getX()) / scale),
             (int) std::floor (((float) pos.y - canvasRect.getY()) / scale) };
}

void FlipbookEditor::placeCanvas()
{
    const auto fitted = juce::RectanglePlacement (juce::RectanglePlacement::centred)
                            .appliedTo (juce::Rectangle<float> ((float) book.getWidth(), (float) book.getHeight()),
                                        viewBounds.toFloat());
    const auto size = fitted.getWidth() * zoom;
    const auto w = size, h = size * (float) book.getHeight() / (float) book.getWidth();
    const auto area = viewBounds.toFloat();
    constexpr float keep = 48.0f;

    pan.x = juce::jlimit (-(area.getWidth() + w) / 2.0f + keep, (area.getWidth() + w) / 2.0f - keep, pan.x);
    pan.y = juce::jlimit (-(area.getHeight() + h) / 2.0f + keep, (area.getHeight() + h) / 2.0f - keep, pan.y);

    canvasRect = juce::Rectangle<float> (w, h).withCentre (area.getCentre() + pan);
    canvasBounds = canvasRect.getSmallestIntegerContainer().getIntersection (viewBounds);
    repaint (viewBounds);
}

void FlipbookEditor::zoomAround (juce::Point<float> at, float newZoom)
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

void FlipbookEditor::fitCanvas()
{
    zoom = 1.0f;
    pan = {};
    placeCanvas();
}

void FlipbookEditor::startPinch()
{
    dragKind = DragKind::pinch;
    const auto a = touches.begin()->second, b = std::next (touches.begin())->second;
    pinchDistance = juce::jmax (1.0f, a.getDistanceFrom (b));
    pinchZoom = zoom;
    pinchCanvasPoint = ((a + b) / 2.0f - canvasRect.getPosition()) / canvasScale();
}

void FlipbookEditor::updatePinch()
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

void FlipbookEditor::cancelEdit()
{
    touchEdited = false;

    if (undoStack.empty())
        return;

    book = undoStack.back();
    undoStack.pop_back();
    redoStack = std::exchange (redoBeforeEdit, {});
    canvasChanged();
}

void FlipbookEditor::fingersTapped (int fingers)
{
    if (fingers != 2 && fingers != 3)
        return;

    // Fingers are never quite still: the little a tap zoomed or moved the
    // canvas was not meant.
    zoom = zoomBeforeTouch;
    pan = panBeforeTouch;
    placeCanvas();

    if (fingers == 2)
        undo();
    else
        redo();
}

juce::Rectangle<int> FlipbookEditor::zoomLabelBounds() const
{
    if (zoom == 1.0f && pan == juce::Point<float>())
        return {};

    return viewBounds.withSizeKeepingCentre (viewBounds.getWidth() - 12, viewBounds.getHeight() - 12)
                     .removeFromTop (22).removeFromRight (64);
}

void FlipbookEditor::toggleFullScreen()
{
    auto* window = findParentComponentOfClass<juce::DocumentWindow>();

    if (window == nullptr)
        return;

    // No system full screen for a window of ours on a touch screen.
    if (auto* host = windowHost())
    {
        host->setCoversScreen (*window, ! host->coversScreen (*window));
        return;
    }

    if (isTouchUi)
    {
        // Made as large as the screen, and back.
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

void FlipbookEditor::paintCanvas (juce::Graphics& g)
{
    juce::Graphics::ScopedSaveState saved (g);
    g.reduceClipRegion (viewBounds);

    // What is under the paper, if there is none: what will show through.
    if (! book.hasPaper())
        paintBackdrop (g, canvasRect, 16.0f, view.backdrop);

    g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality);

    if (! currentImage.isValid())
        currentImage = book.render (currentFrame);

    g.drawImage (currentImage, canvasRect);

    paintOnion (g);
    paintSelection (g);

    // The brush's footprint under the pointer.
    if (hoverPoint && brush.tool != Flipbook::Tool::fill && selectTool == SelectTool::none && ! playing)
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

std::optional<int> FlipbookEditor::getOnionFrame (OnionSide side) const
{
    const auto& onion = view.onion;
    const auto numFrames = book.getNumFrames();

    if (! onion.shown || playing || ! (side == OnionSide::before ? onion.before : onion.after))
        return std::nullopt;

    const auto frame = currentFrame + (side == OnionSide::before ? -1 : 1);

    if (frame >= 0 && frame < numFrames)
        return frame;

    // A flipbook of one frame has none beside it to go round to.
    return onion.loops && numFrames > 1 ? std::optional ((frame + numFrames) % numFrames) : std::nullopt;
}

void FlipbookEditor::paintOnion (juce::Graphics& g)
{
    // This frame without its paper, for both: rendered once, as every move of
    // a stroke comes through here.
    juce::Image now;

    // The one before on top: it is what is being drawn on from.
    for (const auto side : { OnionSide::after, OnionSide::before })
    {
        const auto frame = getOnionFrame (side);

        if (! frame)
            continue;

        auto& image = side == OnionSide::before ? onionBefore : onionAfter;

        if (! image.isValid())
        {
            if (! now.isValid())
                now = book.hasPaper() ? withoutPaper (currentFrame) : currentImage;

            image = renderOnion (*frame, now, side);
        }

        g.setOpacity (0.4f);
        g.drawImage (image, canvasRect);
        g.setOpacity (1.0f);
    }
}

juce::Image FlipbookEditor::withoutPaper (int frame) const
{
    auto copy = book;
    copy.setHasPaper (false);
    return copy.render (frame);
}

juce::Image FlipbookEditor::renderOnion (int frame, const juce::Image& now, OnionSide side) const
{
    auto image = withoutPaper (frame);

    // Black becomes the colour itself and white a pale one, so the drawing
    // can still be read in it.
    const auto tint = onionColour (side);
    const juce::Image::BitmapData from (now, juce::Image::BitmapData::readOnly);
    juce::Image::BitmapData to (image, juce::Image::BitmapData::readWrite);

    for (int y = 0; y < to.height; ++y)
    {
        const auto* seen = reinterpret_cast<const juce::PixelARGB*> (from.getLinePointer (y));
        auto* line = reinterpret_cast<juce::PixelARGB*> (to.getLinePointer (y));

        for (int x = 0; x < to.width; ++x)
        {
            auto& p = line[x];

            if (p.getAlpha() == 0)
                continue;

            if (p.getNativeARGB() == seen[x].getNativeARGB())
            {
                p = juce::PixelARGB (0, 0, 0, 0);
                continue;
            }

            const auto lightness = (p.getRed() * 77 + p.getGreen() * 150 + p.getBlue() * 29) >> 8;
            const auto shade = [lightness] (int channel) { return (juce::uint8) (channel + (255 - channel) * lightness * 6 / 2550); };
            p = juce::PixelARGB (255, shade (tint.getRed()), shade (tint.getGreen()), shade (tint.getBlue()));
        }
    }

    return image;
}

void FlipbookEditor::beginStroke (juce::Point<int> at)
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

void FlipbookEditor::continueStroke (juce::Point<int> at)
{
    if (at == lastPoint)
        return;

    book.drawLine (currentLayer, currentFrame, lastPoint, at, brush);
    lastPoint = at;
    canvasChanged();
}

void FlipbookEditor::endStroke()
{
    frameThumbnails.erase (currentFrame);
    repaint (framesBounds);
}

juce::Point<float> FlipbookEditor::toCanvasPoint (juce::Point<float> pos) const
{
    return (pos - canvasRect.getPosition()) / canvasScale();
}

juce::Rectangle<float> FlipbookEditor::toScreen (juce::Rectangle<int> canvasArea) const
{
    const auto scale = canvasScale();
    return { canvasRect.getX() + (float) canvasArea.getX() * scale, canvasRect.getY() + (float) canvasArea.getY() * scale,
             (float) canvasArea.getWidth() * scale, (float) canvasArea.getHeight() * scale };
}

std::optional<juce::Rectangle<int>> FlipbookEditor::selectionFrame() const
{
    if (floating)
        return floating->area;

    if (selection)
        return selection->area;

    return std::nullopt;
}

juce::Rectangle<float> FlipbookEditor::handleBounds (int index) const
{
    const auto frame = selectionFrame();

    if (! frame)
        return {};

    const auto r = toScreen (*frame);
    const juce::Point<float> centres[numHandles]
    {
        r.getTopLeft(), { r.getCentreX(), r.getY() }, r.getTopRight(), { r.getRight(), r.getCentreY() },
        r.getBottomRight(), { r.getCentreX(), r.getBottom() }, r.getBottomLeft(), { r.getX(), r.getCentreY() },
    };

    const auto size = isTouchUi ? 14.0f : 8.0f;
    return juce::Rectangle<float> (size, size).withCentre (centres[index]);
}

std::optional<int> FlipbookEditor::handleAt (juce::Point<int> pos) const
{
    if (! selectionFrame())
        return std::nullopt;

    // The corners first, so a small selection is still scaled by them; a
    // finger's reach is wider than the handle it sees.
    const auto reach = isTouchUi ? 22.0f : 6.0f;

    for (const auto index : { 0, 2, 4, 6, 1, 3, 5, 7 })
        if (handleBounds (index).expanded (reach - 4.0f).contains (pos.toFloat()))
            return index;

    return std::nullopt;
}

void FlipbookEditor::beginSelectionDrag (const juce::MouseEvent& e)
{
    if (playing)
        setPlaying (false);

    const auto pos = e.getPosition();
    liftedThisPress = false;
    canvasAtPress = toCanvasPoint (e.position);

    // A handle scales, and the inside moves: either lifts the selection off
    // the layer first, if it is not floating yet.
    const auto handle = handleAt (pos);
    const auto frame = selectionFrame();

    if (handle || (frame && toScreen (*frame).contains (e.position)))
    {
        if (! floating)
        {
            liftSelection();
            liftedThisPress = true;
        }

        if (! floating)
            return;

        dragKind = handle ? DragKind::scaleSelection : DragKind::moveSelection;
        draggedHandle = handle.value_or (0);
        areaAtPress = floating->area;
        return;
    }

    // Anywhere else: what floated is put down, and a new selection begun.
    commitFloating();
    selection.reset();
    dragKind = DragKind::select;
    selectStart = toCanvas (pos);
    lassoPoints = { selectStart };
    updateSelectionBar();
    repaint (viewBounds);
}

void FlipbookEditor::continueSelectionDrag (const juce::MouseEvent& e)
{
    if (dragKind == DragKind::select)
    {
        const auto at = toCanvas (e.getPosition());

        if (selectTool == SelectTool::rectangle)
            selection = Flipbook::Selection::rectangle (juce::Rectangle<int>::leftTopRightBottom (
                juce::jmin (at.x, selectStart.x), juce::jmin (at.y, selectStart.y),
                juce::jmax (at.x, selectStart.x) + 1, juce::jmax (at.y, selectStart.y) + 1), book.getShape());
        else if (at != lassoPoints.back())
            lassoPoints.push_back (at);

        repaint (viewBounds);
        return;
    }

    if (! floating)
        return;

    const auto c = toCanvasPoint (e.position);

    if (dragKind == DragKind::moveSelection)
    {
        const auto delta = (c - canvasAtPress).roundToInt();
        floating->area = areaAtPress + delta;
    }
    else
    {
        // Each handle moves its own edges, to the pixel boundary nearest the
        // pointer, and never past the opposite edge.
        const auto h = draggedHandle;
        const bool moveLeft = h == 0 || h == 6 || h == 7, moveRight = h == 2 || h == 3 || h == 4;
        const bool moveTop = h == 0 || h == 1 || h == 2, moveBottom = h == 4 || h == 5 || h == 6;

        auto l = areaAtPress.getX(), t = areaAtPress.getY(), r = areaAtPress.getRight(), b = areaAtPress.getBottom();
        const auto x = juce::roundToInt (c.x), y = juce::roundToInt (c.y);

        if (moveLeft)    l = juce::jmin (x, r - 1);
        if (moveRight)   r = juce::jmax (x, l + 1);
        if (moveTop)     t = juce::jmin (y, b - 1);
        if (moveBottom)  b = juce::jmax (y, t + 1);

        // Shift on a corner keeps the shape: the larger of the two scales,
        // for both.
        if (e.mods.isShiftDown() && h % 2 == 0)
        {
            const auto w0 = (float) areaAtPress.getWidth(), h0 = (float) areaAtPress.getHeight();
            const auto scale = juce::jmax ((float) (r - l) / w0, (float) (b - t) / h0);
            const auto w = juce::jmax (1, juce::roundToInt (w0 * scale)), hh = juce::jmax (1, juce::roundToInt (h0 * scale));

            if (moveLeft) l = r - w; else r = l + w;
            if (moveTop)  t = b - hh; else b = t + hh;
        }

        floating->area = juce::Rectangle<int>::leftTopRightBottom (l, t, r, b);
    }

    floating->changed = floating->changed || floating->area != areaAtPress;
    dirty = true;
    saveLater.startTimer (600);
    repaint (viewBounds);
}

void FlipbookEditor::endSelectionDrag (const juce::MouseEvent& e)
{
    if (dragKind == DragKind::select)
    {
        // A click without a drag selects nothing: it is how a selection is
        // let go.
        if (selectTool == SelectTool::lasso)
            selection = Flipbook::Selection::lasso (lassoPoints, book.getShape());
        else if (! e.mouseWasDraggedSinceMouseDown())
            selection.reset();

        if (selection && selection->isEmpty())
            selection.reset();

        lassoPoints.clear();
    }
    else if (liftedThisPress && floating && ! floating->changed)
    {
        // Pressed inside and let go without moving: put back, no step.
        cancelFloating();
    }

    updateSelectionBar();
    repaint (viewBounds);
}

void FlipbookEditor::abandonSelectionDrag()
{
    if (dragKind == DragKind::select)
    {
        selection.reset();
        lassoPoints.clear();
    }
    else if (dragKind == DragKind::moveSelection || dragKind == DragKind::scaleSelection)
    {
        if (liftedThisPress)
            cancelFloating();
        else if (floating)
            floating->area = areaAtPress;
    }

    updateSelectionBar();
    repaint (viewBounds);
}

void FlipbookEditor::liftSelection()
{
    if (! selection || floating)
        return;

    Floating lifted;
    lifted.patch = book.copySelection (currentLayer, currentFrame, *selection);
    lifted.area = selection->area;
    lifted.before = book;
    lifted.lifted = selection;

    book.clearSelection (currentLayer, currentFrame, *selection);
    selection.reset();
    floating = std::move (lifted);
    canvasChanged();
}

void FlipbookEditor::commitFloating()
{
    if (! floating)
        return;

    auto put = std::move (*floating);
    floating.reset();

    // Lifted and set down where it was: as if it never moved.
    if (! put.changed)
    {
        book = std::move (put.before);
        selection = std::move (put.lifted);
        canvasChanged();
        return;
    }

    book.pastePatch (currentLayer, currentFrame, put.patch, put.area);
    pushUndoState (std::move (put.before));
    canvasChanged();
}

void FlipbookEditor::cancelFloating()
{
    if (! floating)
        return;

    book = std::move (floating->before);
    selection = std::move (floating->lifted);
    floating.reset();
    canvasChanged();
}

std::optional<FlipbookEditor::SelectionClip>& FlipbookEditor::selectionClipboard()
{
    static std::optional<SelectionClip> clipboard;
    return clipboard;
}

void FlipbookEditor::copySelection()
{
    // What floats is copied as it is now, scaled or not.
    if (floating)
    {
        selectionClipboard() = SelectionClip { floating->patch, floating->area, { file, book.getPalette(), book.getShape() } };
    }
    else if (selection)
    {
        auto patch = book.copySelection (currentLayer, currentFrame, *selection);
        const auto area = patch.area;
        selectionClipboard() = SelectionClip { std::move (patch), area, { file, book.getPalette(), book.getShape() } };
    }

    updateSelectionBar();
}

void FlipbookEditor::cutSelection()
{
    if (! hasSelection())
        return;

    copySelection();
    deleteSelection();
}

void FlipbookEditor::deleteSelection()
{
    if (floating)
    {
        // The hole it was lifted from stays: one step from before the lift.
        // A paste dropped changes nothing.
        auto dropped = std::move (*floating);
        floating.reset();

        if (dropped.lifted)
            pushUndoState (std::move (dropped.before));

        canvasChanged();
        return;
    }

    if (! selection)
        return;

    pushUndo();
    book.clearSelection (currentLayer, currentFrame, *selection);
    canvasChanged();
}

void FlipbookEditor::pasteSelection()
{
    if (! selectionClipboard())
        return;

    commitFloating();

    if (playing)
        setPlaying (false);

    // Pasted where it was copied from, floating, to be moved and put down.
    if (selectTool == SelectTool::none)
        setSelectTool (SelectTool::rectangle);

    Floating pasted;
    pasted.patch = selectionClipboard()->patch;
    pasted.area = selectionClipboard()->area;

    if (selectionClipboard()->source.shape != book.getShape())
        pasted.area = pasted.area.withCentre (book.getCanvas().getCentre());

    if (const auto indices = coloursFrom (selectionClipboard()->source); ! indices.empty())
        for (auto& p : pasted.patch.pixels)
            p = p < indices.size() ? indices[p] : Flipbook::clear;

    pasted.before = book;
    pasted.changed = true;

    selection.reset();
    floating = std::move (pasted);
    canvasChanged();
}

void FlipbookEditor::selectAll()
{
    commitFloating();

    if (selectTool == SelectTool::none)
        setSelectTool (SelectTool::rectangle);

    selection = Flipbook::Selection::rectangle (book.getCanvas(), book.getShape());
    updateSelectionBar();
    repaint (viewBounds);
}

void FlipbookEditor::deselect()
{
    commitFloating();
    selection.reset();
    updateSelectionBar();
    repaint (viewBounds);
}

const juce::Image& FlipbookEditor::getFloatingImage()
{
    if (! floatingImage.isValid() && floating && ! floating->patch.isEmpty())
    {
        const auto& patch = floating->patch;
        floatingImage = juce::Image (juce::Image::ARGB, patch.area.getWidth(), patch.area.getHeight(), true);
        juce::Image::BitmapData data (floatingImage, juce::Image::BitmapData::writeOnly);
        size_t i = 0;

        for (int y = 0; y < patch.area.getHeight(); ++y)
            for (int x = 0; x < patch.area.getWidth(); ++x, ++i)
                if (const auto p = patch.pixels[i]; p != Flipbook::clear)
                    data.setPixelColour (x, y, book.getColour (p));
    }

    return floatingImage;
}

FlipbookEditor::Flipbook FlipbookEditor::bookAsSeen() const
{
    auto seen = book;

    if (floating && floating->changed)
        seen.pastePatch (currentLayer, currentFrame, floating->patch, floating->area);
    else if (floating)
        seen = floating->before;

    return seen;
}

void FlipbookEditor::paintSelection (juce::Graphics& g)
{
    const auto toScreenSpace = juce::AffineTransform::scale (canvasScale())
                                   .translated (canvasRect.getX(), canvasRect.getY());

    // What floats, its pixels as big as the canvas's: nearest, never smoothed.
    if (floating)
    {
        g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality);
        g.drawImage (getFloatingImage(), toScreen (floating->area));
    }

    juce::Path outline;

    if (floating)
        outline.addRectangle (floating->area.toFloat());
    else if (selection)
        outline = selection->getOutline();

    // The lasso as it is drawn, through the pixels' centres.
    if (dragKind == DragKind::select && selectTool == SelectTool::lasso && lassoPoints.size() > 1)
    {
        outline.startNewSubPath (lassoPoints.front().toFloat() + juce::Point<float> (0.5f, 0.5f));

        for (size_t i = 1; i < lassoPoints.size(); ++i)
            outline.lineTo (lassoPoints[i].toFloat() + juce::Point<float> (0.5f, 0.5f));
    }

    if (outline.isEmpty())
        return;

    // Marching ants, standing still: white under black dashes, seen on any
    // colour. A floating patch's in the accent.
    outline.applyTransform (toScreenSpace);
    g.setColour (juce::Colours::white.withAlpha (0.9f));
    g.strokePath (outline, juce::PathStrokeType (1.0f));

    // Dashed a piece at a time: PathStrokeType::createDashedStroke runs a
    // dash on from one sub-path to the start of the next, which drew lines
    // straight across the selection.
    juce::Path dashes, piece;
    const float dashLengths[] { 4.0f, 4.0f };

    const auto dashPiece = [&]
    {
        if (piece.isEmpty())
            return;

        juce::Path dashed;
        juce::PathStrokeType (1.0f).createDashedStroke (dashed, piece, dashLengths, 2);
        dashes.addPath (dashed);
        piece.clear();
    };

    for (juce::Path::Iterator it (outline); it.next();)
    {
        if (it.elementType == juce::Path::Iterator::startNewSubPath)
        {
            dashPiece();
            piece.startNewSubPath (it.x1, it.y1);
        }
        else if (it.elementType == juce::Path::Iterator::lineTo)
        {
            piece.lineTo (it.x1, it.y1);
        }
        else if (it.elementType == juce::Path::Iterator::closePath)
        {
            piece.closeSubPath();
        }
    }

    dashPiece();
    g.setColour (floating ? palette::accent() : juce::Colours::black);
    g.fillPath (dashes);

    if (dragKind == DragKind::select || playing)
        return;

    for (int i = 0; i < numHandles; ++i)
    {
        const auto handle = handleBounds (i);
        g.setColour (juce::Colours::white);
        g.fillRect (handle);
        g.setColour (floating ? palette::accent() : juce::Colour (0xff1a1a1e));
        g.drawRect (handle, 1.0f);
    }
}

FlipbookEditor::SelectionBar::SelectionBar()
{
    copyButton.setTooltip (TRANS ("Copy"));
    cutButton.setTooltip (TRANS ("Cut"));
    pasteButton.setTooltip (TRANS ("Paste"));
    deleteButton.setTooltip (TRANS ("Delete"));

    for (auto* button : { &copyButton, &cutButton, &pasteButton, &deleteButton })
    {
        button->setFlat (true);
        button->setIconSize (18.0f);
        button->setColour (juce::TextButton::textColourOffId, juce::Colour (0xffe8e8ec));
    }

    setAccentColour (doneButton, juce::TextButton::buttonColourId, palette::accent);
    setAccentColour (doneButton, juce::TextButton::textColourOffId, palette::onAccent);

    for (auto* button : { &copyButton, &cutButton, &pasteButton, &deleteButton, &doneButton, &cancelButton })
    {
        // The editor keeps the keyboard: Cmd+Z after a tap still undoes.
        button->setWantsKeyboardFocus (false);
        button->setMouseClickGrabsKeyboardFocus (false);
        addChildComponent (*button);
    }
}

void FlipbookEditor::SelectionBar::layOut (int height, bool withWords)
{
    doneButton.setButtonText (withWords ? TRANS ("Done") : juce::String());
    cancelButton.setButtonText (withWords ? TRANS ("Cancel") : juce::String());
    constexpr int margin = 4, gap = 4, padding = 12;
    int x = margin;

    for (auto* button : { &copyButton, &cutButton, &pasteButton, &deleteButton, &doneButton, &cancelButton })
    {
        if (! button->isVisible())
            continue;

        // A gap before Done: putting down is not one of the edits.
        if (button == &doneButton)
            x += 2 * gap;

        const auto width = button->getButtonText().isEmpty() ? height
                                                             : button->getWidthForText (height - 2 * margin, padding);
        button->setBounds (x, margin, width, height - 2 * margin);
        x += width + gap;
    }

    setSize (x - gap + margin, height);
}

void FlipbookEditor::SelectionBar::paint (juce::Graphics& g)
{
    g.setColour (panelColour.withAlpha (0.94f));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
    g.setColour (juce::Colour (0xff4a4a52));
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 6.0f, 1.0f);
}

void FlipbookEditor::updateSelectionBar()
{
    const auto clip = selectionClipboard().has_value();
    const auto show = selectTool != SelectTool::none && ! playing && (hasSelection() || clip);

    selectionBar.copyButton.setVisible (true);
    selectionBar.cutButton.setVisible (true);
    selectionBar.pasteButton.setVisible (true);
    selectionBar.deleteButton.setVisible (true);
    selectionBar.copyButton.setEnabled (hasSelection());
    selectionBar.cutButton.setEnabled (hasSelection());
    selectionBar.deleteButton.setEnabled (hasSelection());
    selectionBar.pasteButton.setEnabled (clip);
    selectionBar.doneButton.setVisible (floating.has_value());
    selectionBar.cancelButton.setVisible (floating.has_value());

    selectionBar.layOut (isTouchUi || compact ? 44 : 32, ! compact);
    selectionBar.setTopLeftPosition (viewBounds.getCentreX() - selectionBar.getWidth() / 2, viewBounds.getY() + 6);
    selectionBar.setVisible (show);
}

bool FlipbookEditor::framesOverflow() const
{
    // The phone's "+" is a button with the others, out of the strip.
    return book.getNumFrames() * (thumbWidth() + thumbGap) + (compact ? -thumbGap : thumbHeight) > framesBounds.getWidth();
}

juce::Rectangle<int> FlipbookEditor::frameListBounds() const
{
    return framesOverflow() && ! compact ? framesBounds.withTrimmedRight (thumbHeight + thumbGap) : framesBounds;
}

juce::Rectangle<int> FlipbookEditor::addFrameBounds() const
{
    if (compact)
        return {};

    // After the last frame while they all fit; once they do not, pinned at
    // the strip's right end, the frames scrolling under its left, so adding
    // a frame never needs a scroll to find the button first.
    if (framesOverflow())
        return { framesBounds.getRight() - thumbHeight, framesBounds.getCentreY() - thumbHeight / 2,
                 thumbHeight, thumbHeight };

    return frameCellBounds (book.getNumFrames()).withWidth (thumbHeight);
}

juce::Rectangle<int> FlipbookEditor::inCanvasShape (juce::Rectangle<int> area) const
{
    return juce::RectanglePlacement (juce::RectanglePlacement::centred).appliedTo (book.getCanvas(), area);
}

juce::Rectangle<int> FlipbookEditor::frameCellBounds (int index) const
{
    return { framesBounds.getX() + index * (thumbWidth() + thumbGap) - framesScroll,
             framesBounds.getCentreY() - thumbHeight / 2, thumbWidth(), thumbHeight };
}

int FlipbookEditor::frameSlotAt (int x) const
{
    const auto step = thumbWidth() + thumbGap;
    return juce::jlimit (0, book.getNumFrames() - 1, (x - framesBounds.getX() + framesScroll) / step);
}

void FlipbookEditor::liftFrame (int frame)
{
    dragKind = DragKind::frame;
    draggedFrame = frame;
    dragUndoPushed = frameDragged = false;
    repaint (framesBounds);
}

void FlipbookEditor::dragFrame (juce::Point<int> pos)
{
    frameDragged = true;
    repaint (framesBounds);

    // Held near either end, the strip scrolls on, a little each move, to
    // bring frames out of sight under the pointer.
    const auto list = frameListBounds();
    constexpr int edge = 24, step = 12;

    if (pos.x < list.getX() + edge)
        setFramesScroll (framesScroll - step);
    else if (pos.x > list.getRight() - edge)
        setFramesScroll (framesScroll + step);

    const auto slot = frameSlotAt (juce::jlimit (list.getX(), list.getRight() - 1, pos.x));

    if (slot == draggedFrame)
        return;

    if (! std::exchange (dragUndoPushed, true))
        pushUndo();

    book.moveFrame (draggedFrame, slot);
    draggedFrame = currentFrame = slot;
    canvasChanged();
}

std::optional<int> FlipbookEditor::frameAt (juce::Point<int> pos) const
{
    if (! frameListBounds().contains (pos))
        return std::nullopt;

    for (int i = 0; i < book.getNumFrames(); ++i)
        if (frameCellBounds (i).contains (pos))
            return i;

    return std::nullopt;
}

void FlipbookEditor::setFramesScroll (int scroll)
{
    // The frames alone: the "+" no longer scrolls with them once they
    // overflow, and while they fit there is nothing to scroll.
    const auto content = book.getNumFrames() * (thumbWidth() + thumbGap) - thumbGap;
    framesScroll = framesOverflow() ? juce::jlimit (0, juce::jmax (0, content - frameListBounds().getWidth()), scroll)
                                    : 0;
    repaint (framesBounds);
}

void FlipbookEditor::keepCurrentFrameInView()
{
    const auto cell = frameCellBounds (currentFrame);
    const auto list = frameListBounds();

    if (cell.getX() < list.getX())
        setFramesScroll (framesScroll - (list.getX() - cell.getX()));
    else if (cell.getRight() + 2 > list.getRight())
        setFramesScroll (framesScroll + (cell.getRight() + 2 - list.getRight()));
    else
        setFramesScroll (framesScroll);
}

void FlipbookEditor::paintFrames (juce::Graphics& g)
{
    if (framesBounds.isEmpty())
        return;

    const auto list = frameListBounds();

    {
    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (list);
    g.setImageResamplingQuality (juce::Graphics::mediumResamplingQuality);

    for (int i = 0; i < book.getNumFrames(); ++i)
    {
        const bool lifted = dragKind == DragKind::frame && i == draggedFrame && (frameDragged || frameLiftedByHold);

        // The frame being moved sits up off the strip, a shadow under it.
        const auto cell = frameCellBounds (i).translated (0, lifted ? -4 : 0);

        if (! cell.intersects (list))
            continue;

        if (lifted)
        {
            g.setColour (juce::Colours::black.withAlpha (0.45f));
            g.fillRect (cell.translated (2, 6));
        }

        g.setColour (juce::Colour (0xff1e1e22));
        g.fillRect (cell);
        const auto picture = inCanvasShape (cell).toFloat();
        paintPaper (g, picture);
        g.drawImage (getFrameThumbnail (i), picture, juce::RectanglePlacement::stretchToFit);

        const auto number = cell.withTrimmedTop (cell.getHeight() - 14).withWidth (26);
        g.setColour (juce::Colour (0x99000000));
        g.fillRect (number);
        g.setColour (juce::Colour (0xffd8d8de));
        g.setFont (uiFont (fonts::small));
        g.drawText (juce::String (i + 1), number, juce::Justification::centred);

        const bool current = i == currentFrame;
        g.setColour (current ? palette::accent() : juce::Colour (0xff4a4a52));
        g.drawRect (cell.expanded (current ? 2 : 1), current ? 2 : 1);
    }
    }

    // Frames scrolled out of sight on either side fade into the bar, so a
    // cut-off thumbnail reads as "more this way" rather than as broken.
    if (framesOverflow())
    {
        const auto bar = panelColour;   // the bar, as paint() fills it
        const auto fadeWidth = 18.0f;
        const auto l = list.toFloat();

        if (framesScroll > 0)
        {
            g.setGradientFill ({ bar, l.getX(), 0.0f, bar.withAlpha (0.0f), l.getX() + fadeWidth, 0.0f, false });
            g.fillRect (l.withWidth (fadeWidth));
        }

        const auto content = book.getNumFrames() * (thumbWidth() + thumbGap) - thumbGap;

        if (framesScroll < content - list.getWidth())
        {
            g.setGradientFill ({ bar.withAlpha (0.0f), l.getRight() - fadeWidth, 0.0f, bar, l.getRight(), 0.0f, false });
            g.fillRect (l.withLeft (l.getRight() - fadeWidth));
        }
    }

    if (compact)
        return;

    const auto add = addFrameBounds();
    g.setColour (juce::Colour (0xff2d2d33));
    g.fillRoundedRectangle (add.toFloat(), 4.0f);
    g.setColour (juce::Colour (0xffe8e8ec));
    g.fillPath (icons::make (Icon::plus, add.toFloat().withSizeKeepingCentre (20.0f, 20.0f)));
}

void FlipbookEditor::clickFrames (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();

    if (addFrameBounds().contains (pos))
    {
        // A new frame after the last, which is where a flipbook grows.
        addFrame (book.getNumFrames());
        return;
    }

    // A drag along the strip scrolls it: anywhere for a finger, between
    // the frames for a mouse.
    dragKind = DragKind::frames;
    framesScrollAtPress = framesScroll;

    const auto frame = frameAt (pos);

    if (! frame)
        return;

    currentFrameTapped = compact && *frame == currentFrame;
    selectFrame (*frame);

    if (e.mods.isPopupMenu())
    {
        showFrameMenu (*frame);
    }
    else if (e.source.isTouch() || compact)
    {
        // A finger held on a frame picks it up, to be dragged to its new
        // place, or let go where it is for the menu (see mouseUp).
        pressHold.begin (e, [this, index = *frame]
        {
            liftFrame (index);
            frameLiftedByHold = true;
        });
    }
    else
    {
        // A mouse drags a frame straight away, and holds for the menu.
        liftFrame (*frame);
        pressHold.begin (e, [this, index = *frame] { showFrameMenu (index); });
    }
}

void FlipbookEditor::showFrameMenu (int frame)
{
    // Put down, if it was picked up: the menu is what the hold was for.
    dragKind = DragKind::none;
    frameLiftedByHold = false;
    repaint (framesBounds);

    juce::PopupMenu menu;
    menu.addItem (1, TRANS ("Copy Frame"), true, false);
    menu.addItem (2, TRANS ("Paste Frame"), ! frameClipboard().cells.empty());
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
            case 3: safe->duplicateFrame (frame); break;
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

FlipbookEditor::FrameClip& FlipbookEditor::frameClipboard()
{
    static FrameClip clipboard;
    return clipboard;
}

std::vector<FlipbookEditor::Flipbook::Index> FlipbookEditor::coloursFrom (const ClipSource& source) const
{
    return source.file == file ? std::vector<Flipbook::Index>() : book.matchPalette (source.palette);
}

void FlipbookEditor::copyFrame()
{
    // Copied last, so it is what Cmd+V pastes.
    selectionClipboard().reset();

    frameClipboard() = { book.copyFrame (currentFrame), { file, book.getPalette(), book.getShape() } };
    repaint (framesBounds);
}

void FlipbookEditor::pasteFrame()
{
    if (frameClipboard().cells.empty())
        return;

    auto cells = frameClipboard().cells;

    if (const auto indices = coloursFrom (frameClipboard().source); ! indices.empty())
        for (auto& cell : cells)
            cell = Flipbook::recoloured (cell, indices);

    for (auto& cell : cells)
        cell = Flipbook::refitted (cell, frameClipboard().source.shape, book.getShape());

    pushUndo();
    book.pasteFrame (currentFrame, cells);
    canvasChanged();
}

void FlipbookEditor::addFrame (int index)
{
    pushUndo();
    book.insertFrame (index);
    selectFrame (index);
    canvasChanged();
}

void FlipbookEditor::duplicateFrame (int frame)
{
    pushUndo();
    book.insertFrameCopy (frame + 1, frame);
    selectFrame (frame + 1);
    canvasChanged();
}

void FlipbookEditor::deleteFrame()
{
    pushUndo();
    book.removeFrame (currentFrame);
    selectFrame (juce::jmin (currentFrame, book.getNumFrames() - 1));
    canvasChanged();
}

void FlipbookEditor::selectFrame (int frame)
{
    frame = juce::jlimit (0, book.getNumFrames() - 1, frame);

    if (frame != currentFrame)
    {
        // Put down on the frame it floats over; the selection itself stays,
        // to copy the same part of the next frame.
        commitFloating();
        currentFrame = frame;
        currentImage = {};
        onionBefore = onionAfter = {};
    }

    keepCurrentFrameInView();
    repaint();
}

const juce::Image& FlipbookEditor::getFrameThumbnail (int frame)
{
    auto& thumb = frameThumbnails[frame];

    if (! thumb.isValid())
    {
        auto copy = book;
        copy.setHasPaper (false);
        const auto size = inCanvasShape ({ thumbWidth(), thumbHeight });
        thumb = copy.render (frame).rescaled (size.getWidth() * 2, size.getHeight() * 2, juce::Graphics::mediumResamplingQuality);
    }

    return thumb;
}

juce::Image FlipbookEditor::getLayerThumbnail (int layer) const
{
    Flipbook single = book;
    single.setHasPaper (false);

    for (int i = 0; i < single.getNumLayers(); ++i)
        single.setLayerVisible (i, i == layer);

    return single.render (currentFrame).rescaled (book.getWidth() * 7 / 40, book.getHeight() * 7 / 40, juce::Graphics::mediumResamplingQuality);
}

void FlipbookEditor::setPlaying (bool shouldPlay)
{
    if (shouldPlay)
        commitFloating();

    playing = shouldPlay;
    playButton.setIcon (playing ? Icon::pause : Icon::play);

    if (playing)
        updateSpeed();
    else
        stopTimer();

    updateSelectionBar();
    repaint();
}

void FlipbookEditor::timerCallback()
{
    updateSpeed();
    selectFrame (currentFrame + 1 < book.getNumFrames() ? currentFrame + 1 : 0);
}

void FlipbookEditor::pushUndo()
{
    commitFloating();
    pushUndoState (book);
}

void FlipbookEditor::pushUndoState (Flipbook state)
{
    undoStack.push_back (std::move (state));
    redoStack.clear();

    if (undoStack.size() > 100)
        undoStack.erase (undoStack.begin());

    updateUndoButtons();
}

void FlipbookEditor::updateUndoButtons()
{
    // A floating patch can always be undone: that puts it back.
    undoButton.setEnabled (! undoStack.empty() || floating.has_value());
    redoButton.setEnabled (! redoStack.empty());
}

void FlipbookEditor::undo()
{
    // While a patch floats, undoing is putting it back.
    if (floating)
    {
        cancelFloating();
        return;
    }

    if (undoStack.empty())
        return;

    redoStack.push_back (book);
    book = undoStack.back();
    undoStack.pop_back();
    structureChanged();
}

void FlipbookEditor::redo()
{
    commitFloating();

    if (redoStack.empty())
        return;

    undoStack.push_back (book);
    book = redoStack.back();
    redoStack.pop_back();
    structureChanged();
}

void FlipbookEditor::structureChanged()
{
    updateSpeed();   // a step of the undo as much as a frame is
    updateUndoButtons();
    frameThumbnails.clear();
    currentLayer = juce::jlimit (0, book.getNumLayers() - 1, currentLayer);
    currentFrame = juce::jlimit (0, book.getNumFrames() - 1, currentFrame);
    canvasChanged();
}

void FlipbookEditor::canvasChanged()
{
    currentImage = {};
    onionBefore = onionAfter = {};
    floatingImage = {};
    updateSelectionBar();
    updateUndoButtons();
    updateLayerButtons();

    // A structural change can move any frame's picture; a stroke only
    // this one's, and that is dropped when the stroke ends.
    if (dragKind != DragKind::stroke)
        frameThumbnails.clear();

    currentLayer = juce::jlimit (0, book.getNumLayers() - 1, currentLayer);
    currentFrame = juce::jlimit (0, book.getNumFrames() - 1, currentFrame);
    dirty = true;
    saveLater.startTimer (600);

    // As tall as there are layers.
    if (compact && sheet == Sheet::layers)
        resized();

    keepCurrentFrameInView();
    repaint();
}

FlipbookWindow::FlipbookWindow (const juce::String& title, std::unique_ptr<FlipbookEditor> editorToShow,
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

void FlipbookWindow::closeButtonPressed()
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

void FlipbookWindow::activeWindowStatusChanged()
{
    juce::DocumentWindow::activeWindowStatusChanged();
    editor->updateSpeed();
}

bool FlipbookWindow::closeQuietly()
{
    return editor->saveNow();
}

} // namespace carve::app

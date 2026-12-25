// The playlist: the song's arrangement drawn as one row per Generator, with
// its clips laid along a shared timeline. This file holds what the component
// is made of and asked about -- setting it up, row geometry, bars and
// snapping, the model queries the rest share, the selection -- and the mouse
// and keyboard that route into the rest. The rest is split by what it does:
//
//   PlaylistPaint.cpp       drawing the grid, the clips, the ruler and the labels
//   PlaylistDrags.cpp       what a press starts, a drag moves and a release ends
//   PlaylistEditing.cpp     painting, erasing, duplicating, splitting clips
//   PlaylistClipboard.cpp   copy, cut and paste
//   PlaylistRack.cpp        the rack (Pattern mode)
//   PlaylistTempoLane.cpp   tempo and time signature markers
//   PlaylistAutomation.cpp  the automation lanes under expanded rows
//   PlaylistFileDrop.cpp    audio files and pictures dropped onto the grid

#include "PlaylistComponent.h"

#include "PhoneLayout.h"
#include "KeyNames.h"
#include "Shortcuts.h"
#include "base/PerfProbe.h"
#include "TimelineView.h"
#include "TouchUi.h"
#include "model/VisualSampler.h"

#include <algorithm>
#include <cmath>

namespace carve::app
{

namespace
{
    // JUCE has no eraser cursor, so draw one: a red cross with a dark halo so
    // it stays readable over both the grid and a bright clip. Drawn at 2x so it
    // stays sharp on a retina display.
    juce::MouseCursor makeEraseCursor()
    {
        juce::Image image (juce::Image::ARGB, 32, 32, true);
        {
            juce::Graphics g (image);
            juce::Path cross;
            cross.startNewSubPath (8.0f, 8.0f);
            cross.lineTo (24.0f, 24.0f);
            cross.startNewSubPath (24.0f, 8.0f);
            cross.lineTo (8.0f, 24.0f);

            g.setColour (juce::Colours::black.withAlpha (0.75f));
            g.strokePath (cross, juce::PathStrokeType (7.0f, juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded));
            g.setColour (juce::Colour (0xffff6b6b));
            g.strokePath (cross, juce::PathStrokeType (3.5f, juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded));
        }
        return { image, 8, 8, 2.0f };   // hotspot is in scaled, not pixel, coordinates
    }
} // namespace

PlaylistComponent::PlaylistComponent (juce::UndoManager& um)
    : undoManager (um), eraseCursor (makeEraseCursor())
{
    song.state.addListener (this);

    // Two fingers spread or closed sideways zoom the timeline about the point
    // between them. The rack fits its loop to the width and has no zoom.
    twoFingerScroll.setEditor (*this);
    twoFingerScroll.startsDrawing = [this] (const juce::MouseEvent& e) { return startsDrawing (e); };
    twoFingerScroll.onTap = [this] (int fingers)
    {
        closeVolumePopup();   // whose level may be what goes

        if (const auto& wanted = fingers == 2 ? onUndo : onRedo)
            wanted();
    };
    twoFingerScroll.onPinch = [this] (const TwoFingerScroll::Pinch& pinch)
    {
        if (! rackMode && pinch.scaleX != 1.0)
            setPixelsPerBeat (pixelsPerBeat * pinch.scaleX, getLocalPoint (nullptr, pinch.centre).toFloat().x);
    };

    if (isTouchUi)
    {
        clipBar = std::make_unique<ClipActionBar>();
        clipBar->onOpen = [this] { openSelectedClip(); };
        clipBar->onLengthBegin = [this] { beginLengthGesture(); };
        clipBar->onLengthDrag = [this] (float pixels) { dragLengthBy (pixels); };
        clipBar->onLengthEnd = [this] { endLengthGesture(); };
        clipBar->onDuplicate = [this] { duplicateSelection(); };
        clipBar->onDuplicateDragBegin = [this] { beginDuplicateDrag(); };
        clipBar->onDuplicateDrag = [this] (float pixels) { dragDuplicateBy (pixels); };
        clipBar->onDuplicateDragEnd = [this] { endDuplicateDrag(); };
        clipBar->onCopy = [this]
        {
            copySelection();
            tellFinger (TRANS ("Copied. Hold an empty place to paste there"));
        };
        clipBar->onDelete = [this] { deleteSelection(); };
        clipBar->onDone = [this] { clearSelection(); };
        addChildComponent (*clipBar);

        rackBar = std::make_unique<PatternActionBar>();
        rackBar->onOpen = [this] { openRackBarPattern(); };
        rackBar->onDone = [this]
        {
            rackBarGeneratorId = {};
            updateRackBar();
        };
        addChildComponent (*rackBar);
    }

    paintToolButton.setTooltip (isTouchUi ? TRANS ("Keep drawing: drag to lay the Pattern along the way")
                                          : TRANS ("Paint (<paintTool>): drag to lay the selected pattern into empty bars"));
    selectToolButton.setTooltip (TRANS ("Select (<selectTool>): click and drag clips, or rubber-band empty space"));
    // Plain ASCII: a char* literal with anything else in it trips a jassert in
    // juce::String.
    zoomOutButton.setTooltip (keynames::forPlatform (TRANS ("Zoom out (<zoomOut> key, or cmd-scroll)")));
    zoomInButton.setTooltip (keynames::forPlatform (TRANS ("Zoom in (<zoomIn> key, or cmd-scroll)")));
    addTrackButton.setTooltip (TRANS ("Add a Generator: a row for an instrument (or for audio, or video)"));

    for (auto* b : { &paintToolButton, &selectToolButton, &zoomOutButton, &zoomInButton,
                     &addTrackButton })
    {
        setAccentColour (*b, juce::TextButton::buttonOnColourId, palette::strongAccent);
        setAccentColour (*b, juce::TextButton::textColourOnId, palette::onStrongAccent);
        // Buttons never take focus themselves: the component owns ⌘D and the
        // tool shortcuts, and clicking one must not steal the keyboard from
        // the grid.
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }

    // A finger selects without a tool for it, so there the pencil is a switch
    // of its own (setDrawsAlongDrags).
    selectToolButton.setVisible (! isTouchUi);

    if (! isTouchUi)
    {
        paintToolButton.setConnectedEdges (juce::Button::ConnectedOnRight);
        selectToolButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    }

    zoomOutButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    zoomInButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    latchedKeys.addTo (*this);
    latchedKeys.onChanged = [this] (juce::ModifierKeys mods)
    {
        setTouchModifiers (mods);

        // One of the two at a time: a drag cannot do both.
        if (mods.isAltDown())
            setDrawsAlongDrags (false);
    };

    paintToolButton.onClick = [this]
    {
        if (isTouchUi)
            setDrawsAlongDrags (! drawsAlong);
        else
            setTool (Tool::paint);
    };
    selectToolButton.onClick = [this] { setTool (Tool::select); };
    zoomOutButton.onClick = [this] { zoomBy (1.0 / 1.5); };
    zoomInButton.onClick = [this] { zoomBy (1.5); };
    addTrackButton.onClick = [this]
    {
        if (onAddGenerator)
            onAddGenerator (addTrackButton.getScreenBounds());
    };

    addAndMakeVisible (rowMeters);
    setWantsKeyboardFocus (true);

    if (isTouchUi)
        setDrawsAlongDrags (false);
    else
        setTool (tool);

    updateSize();
}

PlaylistComponent::~PlaylistComponent()
{
    song.state.removeListener (this);
}

void PlaylistComponent::setSong (model::Song newSong)
{
    song.state.removeListener (this);
    song = std::move (newSong);
    song.state.addListener (this);

    drag = {};
    twoFingerScroll.contentChanged();
    getProperties().remove (noLongPressProperty);   // left by a drag on a knob
    volumePopup.reset();   // with no undo step to end: the history is another song's
    lengthGesture.reset();
    fileDropTarget.reset();

    // UI state keyed by generator id, so a different song's ids mean nothing
    // to it -- start it afresh the way the selection is.
    expandedGenerators.clear();
    laneParamChoices.clear();

    // Keyed by path, so it would still be correct across songs -- but nothing
    // shrinks it otherwise, and a new song rarely wants the old one's files.
    peakCache.clear();

    clearSelection();
    refresh();

    // A fresh song is also the first moment the host has both its callbacks
    // wired up and something to describe, so state the shortcuts now.
    updateShortcutHelp();
}

void PlaylistComponent::setSelection (const juce::String& generatorId, const juce::String& patternId)
{
    selectedGeneratorId = generatorId;
    selectedPatternId = patternId;
    layOutMeters();   // the selected row's cell is lighter
    repaint();
}

void PlaylistComponent::setDrawsAlongDrags (bool shouldDraw)
{
    drawsAlong = shouldDraw;

    if (drawsAlong)
    {
        latchedKeys.release();
        setTouchModifiers ({});
    }

    if (isTouchUi)
        paintToolButton.setToggleState (drawsAlong, juce::dontSendNotification);

    updateShortcutHelp();
}

void PlaylistComponent::setTool (Tool newTool)
{
    // The keys of a keyboard beside a touch screen work its switch. An iPad's
    // mouse always has the paint tool, and Shift for the other.
    if (isTouchUi)
    {
        setDrawsAlongDrags (newTool == Tool::paint);
        return;
    }

    tool = newTool;
    paintToolButton.setToggleState (tool == Tool::paint, juce::dontSendNotification);
    selectToolButton.setToggleState (tool == Tool::select, juce::dontSendNotification);
    setMouseCursor (cursorFor (lastMousePosition, juce::ModifierKeys::getCurrentModifiers()));
    updateShortcutHelp();   // the drag a tool offers is half of what the bar lists
    repaint();
}

void PlaylistComponent::setPlayheadBeats (double beats)
{
    if (std::abs (beats - playheadBeats) > 1.0e-3)
    {
        // Only the column the playhead leaves and the one it reaches: this
        // arrives thirty times a second while playing, and repainting every
        // clip each time is what made editing during playback lag on the
        // iPad. The strip covers the line and the ruler's marker.
        auto column = [this] (double beat)
        {
            return juce::Rectangle<int> ((int) std::floor (beatToX (beat)) - 6, 0, 13, getHeight());
        };

        const auto before = column (playheadBeats);
        playheadBeats = beats;
        const auto after = column (playheadBeats);
        if (take.startBeat)
            repaint (before.getUnion (after));   // the take grows between them
        else
        {
            repaint (before);
            repaint (after);
        }
    }
}

void PlaylistComponent::followPlayhead (bool active)
{
    if (auto* viewport = getViewport())
        followPlayheadIn (*viewport, playheadFollower, active, (int) beatToX (playheadBeats), labelColumnWidth());
}

void PlaylistComponent::setRack (bool shouldShowRack, std::map<juce::String, juce::String> currentPatterns,
                                 double loopBeats)
{
    const bool switching = shouldShowRack != rackMode;
    const auto loop = juce::jmax (1.0, loopBeats);

    if (! switching && rackPatterns == currentPatterns && std::abs (loop - rackLoopBeats) < 1.0e-9)
        return;

    const bool loopChanged = std::abs (loop - rackLoopBeats) > 1.0e-9;

    if (switching)
    {
        closeVolumePopup();   // the rows move

        if (shouldShowRack)
            songPixelsPerBeat = pixelsPerBeat;
        else
            pixelsPerBeat = songPixelsPerBeat;
    }

    rackMode = shouldShowRack;
    rackPatterns = std::move (currentPatterns);
    rackLoopBeats = loop;

    if (rackMode && (switching || loopChanged))
        fitRackToView();

    if (switching)
    {
        // Whatever was half done on the other view is abandoned with it.
        drag = {};
        fileDropTarget.reset();
        clearSelection();
        rackBarGeneratorId = {};

        paintToolButton.setVisible (! rackMode);
        selectToolButton.setVisible (! rackMode && ! isTouchUi);
        latchedKeys.setVisible (! rackMode);
    }

    updateSize();

    // The loop starts at beat zero; a view left scrolled into bar 40 of the
    // song would open on nothing.
    if (switching)
        if (auto* viewport = getViewport())
            viewport->setViewPosition (0, viewport->getViewPositionY());

    updateShortcutHelp();
    repaint();
}

void PlaylistComponent::fitRackToView()
{
    auto available = 800.0;

    if (auto* viewport = getViewport())
        available = (double) viewport->getMaximumVisibleWidth();

    available -= labelColumnWidth() + 16;
    pixelsPerBeat = juce::jlimit (minPixelsPerBeat, maxRackPixelsPerBeat, available / juce::jmax (1.0, rackLoopBeats));
}

void PlaylistComponent::refresh()
{
    carve::perf::Scope perfProbe ("playlist.refresh");
    pruneSelection();
    selectionChanged();   // an undo or a reload can have taken clips out from under us
    updateSize();
    repaint();

    // The fader follows an undo, or the mixer; and goes with its track.
    if (volumePopup != nullptr)
    {
        if (const auto generator = song.findGenerator (volumePopup->getGeneratorId()))
            volumePopup->setVolumeDb (generator->getVolumeDb());
        else
            volumePopup.reset();
    }
}

double PlaylistComponent::getContentLengthBeats() const
{
    // The rack is as long as the loop it shows, and no longer: past it there
    // is nothing that plays.
    if (rackMode)
        return rackLoopBeats;

    // Always a few bars past the last placement, so there is empty grid to
    // paint or drop into without scrolling to the very end first.
    const auto length = std::max (32.0, song.getLengthBeats() + 16.0);
    return std::ceil (length / 16.0) * 16.0;
}

void PlaylistComponent::updateSize()
{
    auto width = labelColumnWidth() + juce::roundToInt (getContentLengthBeats() * pixelsPerBeat);
    auto height = contentHeight();

    if (auto* viewport = getViewport())
    {
        if (isTouchUi)
        {
            // On a touch screen the clip bar goes under the selection, and it
            // can only be seen inside this component: with a row or two the
            // song ends just under them, so the bar had no room below and fell
            // back over the clips it acts on. Reaching down to the viewport's
            // bottom gives it that room.
            //
            // Both measured from the viewport's own size, not from what it
            // shows now: when it has just shrunk -- the iPad turned, the
            // status bar found -- it is still showing a scroll bar for this
            // component's old height, and a width taken beside that bar left
            // a strip of nothing down the right once the bar went.
            const auto bar = viewport->getScrollBarThickness();
            const auto across = viewport->getWidth() - (height > viewport->getHeight() ? bar : 0);
            width = juce::jmax (width, across);
            height = juce::jmax (height, viewport->getHeight() - (width > across ? bar : 0));
        }
        else
        {
            // Zoomed far enough out the song is narrower than the viewport;
            // stay at least as wide as it so the header band still spans the
            // window.
            width = juce::jmax (width, viewport->getMaximumVisibleWidth());
        }
    }

    setSize (width, height);

    // Zero and one row share the same minimum height, so adding the first
    // generator need not trigger resized(). Its button still has to move.
    layOutToolStrip();
}

//==============================================================================
// Row geometry
//
// Rows are stacked, so a row's top is the sum of every row above it: an
// expanded row pushes everything below it down by its lane. O(rows) per call,
// which for the handful of generators a song holds is cheaper than keeping a
// cache correct across every model edit.

int PlaylistComponent::contentHeight() const
{
    // Row heights vary now: an expanded row is its clip band plus its lane.
    int rowsHeight = 0;
    for (int row = 0; row < song.getNumGenerators(); ++row)
        rowsHeight += rowTotalHeight (row);

    // addRowHeight is the band under the last row that holds "+ Generator".
    return headerHeight() + juce::jmax (rowHeight(), rowsHeight) + addRowHeight;
}

int PlaylistComponent::rowTotalHeight (int row) const
{
    return rowHeight() + (isRowExpanded (row) ? automationLaneHeight : 0);
}

float PlaylistComponent::rowY (int row) const
{
    int y = headerHeight();
    for (int r = 0; r < row; ++r)
        y += rowTotalHeight (r);
    return (float) y;
}

int PlaylistComponent::rowAt (float y) const
{
    if (y < (float) headerHeight())
        return -1;

    const int numRows = song.getNumGenerators();
    float bottom = (float) headerHeight();

    for (int row = 0; row < numRows; ++row)
    {
        bottom += (float) rowTotalHeight (row);
        if (y < bottom)
            return row;
    }

    // Below the last row, like the old fixed-height division used to say.
    return numRows;
}

int PlaylistComponent::clipRowAt (float y) const
{
    const int row = rowAt (y);
    if (row < 0 || row >= song.getNumGenerators())
        return row;

    return y < rowY (row) + (float) rowHeight() ? row : -1;
}

int PlaylistComponent::laneRowAt (float y) const
{
    const int row = rowAt (y);
    if (row < 0 || row >= song.getNumGenerators() || ! isRowExpanded (row))
        return -1;

    return y >= rowY (row) + (float) rowHeight() ? row : -1;
}

juce::Viewport* PlaylistComponent::getViewport() const
{
    return findParentComponentOfClass<juce::Viewport>();
}

void PlaylistComponent::setPixelsPerBeat (double newPixelsPerBeat, float anchorX)
{
    newPixelsPerBeat = juce::jlimit (minPixelsPerBeat, rackMode ? maxRackPixelsPerBeat : maxPixelsPerBeat,
                                     newPixelsPerBeat);
    if (std::abs (newPixelsPerBeat - pixelsPerBeat) < 1.0e-6)
        return;

    zoomAroundAnchor (*this, anchorX,
                      [this] (float x) { return xToBeat (x); },
                      [this] (double beat) { return beatToX (beat); },
                      [this, newPixelsPerBeat]
                      {
                          pixelsPerBeat = newPixelsPerBeat;
                          updateSize();
                      });

    updateHover (lastMousePosition);
    repaint();
}

void PlaylistComponent::zoomBy (double factor)
{
    // No pointer to zoom about, so hold the middle of the visible span still.
    auto anchorX = (float) (visibleOrigin().x + getWidth() / 2);
    if (auto* viewport = getViewport())
        anchorX = (float) (viewport->getViewPositionX() + viewport->getViewWidth() / 2);

    setPixelsPerBeat (pixelsPerBeat * factor, anchorX);
}

void PlaylistComponent::setCompact (bool shouldBeCompact)
{
    if (compact == shouldBeCompact)
        return;

    closeVolumePopup();
    compact = shouldBeCompact;
    zoomOutButton.setVisible (! compact);
    zoomInButton.setVisible (! compact);

    // A shorter word there: with its own the button runs out over the first
    // bar, and a plus alone did not say what it was for.
    addTrackButton.setButtonText (compact ? TRANS ("Add") : TRANS ("Generator"));
    addTrackButton.setTitle (TRANS ("Generator"));
    updateSize();
    layOutToolStrip();
    repaint();
}

void PlaylistComponent::resized()
{
    layOutToolStrip();
}

void PlaylistComponent::moved()
{
    // The viewport scrolls us by moving us, so the pinned header band has to be
    // repositioned and redrawn at its new place in our coordinates.
    layOutToolStrip();
    repaint();
}

void PlaylistComponent::layOutToolStrip()
{
    const auto origin = visibleOrigin();
    const auto y = origin.y + toolStrip::verticalPadding;
    const auto h = toolStrip::buttonHeight;
    const auto margin = compact ? PhoneLayout::margin : 6;
    auto toolsLeft = origin.x + toolbarInset + margin;

    if (toolbarLead != nullptr)
    {
        toolbarLead->setTopLeftPosition (toolsLeft, y);
        toolsLeft = toolbarLead->getRight() + PhoneLayout::gap;
    }

    paintToolButton.setBounds (toolsLeft, y, iconToolWidth, h);
    selectToolButton.setBounds (paintToolButton.getRight(), y, iconToolWidth, h);

    // The rack has no tools to pick, so zoom takes their place.
    auto toolsRight = isTouchUi ? paintToolButton.getRight() : selectToolButton.getRight();

    if (latchedKeys.isVisible())
    {
        latchedKeys.erase.setBounds (toolsRight + PhoneLayout::gap, y, iconToolWidth, h);
        toolsRight = latchedKeys.erase.getRight();
    }

    zoomOutButton.setBounds (rackMode ? toolsLeft : toolsRight + 12, y, toolStrip::zoomWidth, h);
    zoomInButton.setBounds (zoomOutButton.getRight(), y, toolStrip::zoomWidth, h);

    // "+ Generator" sits under the last row rather than in the toolbar: the row
    // labels down the left *are* the generator list, and the way to add to a
    // list is a button at the end of it. It scrolls up and down with the rows
    // it belongs to, and sideways it stays pinned to the label band the same
    // way the labels themselves do.
    // As wide as the label band, or as its word needs ("ジェネレーター" is
    // wider): the band under the last row has nothing else in it to cover.
    const auto addHeight = addRowHeight - 12;
    addTrackButton.setBounds ((int) labelBandLeft() + margin,
                              (int) rowY (song.getNumGenerators()) + 6,
                              juce::jmax (labelColumnWidth() - 2 * margin, addTrackButton.getWidthForText (addHeight, 8)), addHeight);

    layOutMeters();
    updateClipBar();
}

void PlaylistComponent::layOutMeters()
{
    // Down the pinned labels' right edge, against the clips, from under the header to the last
    // row's end or the bottom of what is on screen.
    const auto top = visibleOrigin().y + headerHeight();
    auto bottom = (int) rowY (song.getNumGenerators());

    if (auto* viewport = getViewport())
        bottom = juce::jmin (bottom, visibleOrigin().y + viewport->getMaximumVisibleHeight());

    std::vector<RowMeters::Row> rows;

    for (int row = 0; row < song.getNumGenerators(); ++row)
    {
        const auto generator = song.getGenerator (row);
        rows.push_back ({ generator.getId(), (int) rowY (row) - top, rowHeight(), rowTotalHeight (row) - rowHeight(),
                          labelCellColour (generator), generator.makesSound() });
    }

    rowMeters.setBounds ((int) labelBandRight() - RowMeters::width, top, RowMeters::width, juce::jmax (0, bottom - top));
    rowMeters.setRows (std::move (rows), labelGroundColour());
}

//==============================================================================
// The touch build's clip bar

juce::Rectangle<float> PlaylistComponent::selectionBounds() const
{
    juce::Rectangle<float> bounds;

    for (const auto& state : selectedClips)
    {
        const auto generatorId = state[model::ids::generatorId].toString();

        for (int row = 0; row < song.getNumGenerators(); ++row)
        {
            if (song.getGenerator (row).getId() != generatorId)
                continue;

            if (const auto clip = boundsForClip (row, state))
                bounds = bounds.isEmpty() ? *clip : bounds.getUnion (*clip);

            break;
        }
    }

    return bounds;
}

void PlaylistComponent::updateClipBar()
{
    updateRackBar();

    if (clipBar == nullptr)
        return;

    const auto selection = rackMode ? juce::Rectangle<float>() : selectionBounds();

    if (selection.isEmpty())
    {
        clipBar->setVisible (false);
        return;
    }

    // One clip of a kind that has an editor: a pattern, or a picture a
    // flipbook draws.
    clipBar->setCanOpen (selectedClips.size() == 1
                         && (selectedClips.front().hasType (model::ids::CLIP)
                             || selectedClips.front().hasType (model::ids::VISUALCLIP)));

    placeActionBar (*clipBar, selection, ClipActionBar::preferredWidth, ClipActionBar::preferredHeight);
}

void PlaylistComponent::placeActionBar (juce::Component& bar, juce::Rectangle<float> target, int width, int height)
{
    // Under the target, or over it when there is no room below; always
    // inside what is on screen below the header, so a selection scrolled
    // away still has its bar at the nearest edge.
    auto view = juce::Rectangle<int> (visibleOrigin().x, visibleOrigin().y, getWidth(), getHeight());

    if (auto* viewport = getViewport())
        view.setSize (viewport->getViewWidth(), viewport->getViewHeight());

    view = view.withTrimmedTop (headerHeight()).reduced (4);

    // Beside the rows' names, but for a bar that a small phone has no room
    // for there.
    view = view.withTrimmedLeft (juce::jmin (labelColumnWidth(), juce::jmax (0, view.getWidth() - width)));

    const auto area = target.toNearestInt();
    constexpr int gap = 6;

    auto x = area.getX();
    auto y = area.getBottom() + gap;

    if (y + height > view.getBottom())
        y = area.getY() - gap - height;

    x = juce::jlimit (view.getX(), juce::jmax (view.getX(), view.getRight() - width), x);
    y = juce::jlimit (view.getY(), juce::jmax (view.getY(), view.getBottom() - height), y);

    bar.setBounds (x, y, width, height);
    bar.setVisible (true);
    bar.toFront (false);
}

void PlaylistComponent::updateRackBar()
{
    if (rackBar == nullptr)
        return;

    // Only while the row is still there and still has a pattern to open: an
    // undo or a delete can take either away from under it.
    int row = -1;

    if (rackMode && rackBarGeneratorId.isNotEmpty())
        for (int r = 0; r < song.getNumGenerators(); ++r)
            if (auto generator = song.getGenerator (r); generator.getId() == rackBarGeneratorId)
            {
                if (generator.playsPatterns() && rackPatternFor (generator))
                    row = r;

                break;
            }

    if (row < 0)
    {
        rackBar->setVisible (false);
        return;
    }

    // From the visible head of the band, as its pill is, so the bar stays in
    // reach when the start of the loop is scrolled under the labels.
    const auto band = rackBandBounds (row);
    placeActionBar (*rackBar, band.withLeft (juce::jmax (band.getX(), labelBandRight())),
                    PatternActionBar::preferredWidth, PatternActionBar::preferredHeight);
}

void PlaylistComponent::openRackBarPattern()
{
    if (auto generator = song.findGenerator (rackBarGeneratorId))
        if (auto pattern = rackPatternFor (*generator); pattern && onEditPattern)
            onEditPattern (generator->getId(), pattern->getId());
}

void PlaylistComponent::openSelectedClip()
{
    if (selectedClips.size() != 1)
        return;

    const auto state = selectedClips.front();

    if (state.hasType (model::ids::CLIP))
    {
        const model::PlaylistClip clip (state);

        if (onEditPattern)
            onEditPattern (clip.getGeneratorId(), clip.getPatternId());
    }
    else if (state.hasType (model::ids::VISUALCLIP))
    {
        if (onEditVisualClip)
            onEditVisualClip (model::VisualClip (state));
    }
}

//==============================================================================
// Bars
//
// Every bar line in the component comes from here, so a song that changes time
// signature part way through draws, snaps and numbers its bars the same way in
// the ruler, the grid and every gesture.

double PlaylistComponent::snapToBar (double beat) const
{
    if (beat <= 0.0)
        return 0.0;

    return song.beatOfBar (song.toBarsAndBeats (beat).bar);
}

double PlaylistComponent::fineStep() const
{
    // About a dozen pixels between lines at the finest: closer than that and
    // the grid is aimed at by luck rather than by eye.
    for (const auto step : { 0.25, 0.5 })
        if (step * pixelsPerBeat >= 12.0)
            return step;

    return 1.0;
}

double PlaylistComponent::snapFine (double beat) const
{
    const auto step = fineStep();
    return std::max (0.0, std::floor (beat / step + 1.0e-9) * step);
}

double PlaylistComponent::nearestFine (double beat) const
{
    const auto step = fineStep();
    return std::max (0.0, std::round (beat / step) * step);
}

double PlaylistComponent::nearestFree (double beat, const juce::ModifierKeys& mods) const
{
    return selection::isSnapOverrideModifier (mods) ? std::max (0.0, beat) : nearestFine (beat);
}

std::pair<double, double> PlaylistComponent::flipbookRange (const model::Generator& generator,
                                                            double anchorBeat, double beat, bool dragged) const
{
    const auto anchor = snapFine (anchorBeat);
    double lo = anchor, hi = anchor + barLengthAt (anchor);

    if (dragged)
    {
        const auto at = snapFine (beat);
        lo = std::min (anchor, at);
        hi = std::max (anchor, at) + fineStep();
    }

    // Up to the clips either side of where it started, not over them.
    for (const auto& placement : placementsFor (generator))
    {
        if (placement.start >= anchor + beatTolerance)
            hi = std::min (hi, placement.start);
        else if (placement.getEnd() <= anchor + beatTolerance)
            lo = std::max (lo, placement.getEnd());
    }

    return { lo, hi };
}

std::optional<double> PlaylistComponent::paintLengthForRow (const model::Generator& generator) const
{
    if (generator.isVisual())
        return barLengthAt (hoverStartBeats);

    if (auto pattern = patternForRow (generator); pattern && pattern->getLengthBeats() > 0.0)
        return pattern->getLengthBeats();

    return std::nullopt;
}

double PlaylistComponent::snapForRow (const model::Generator& generator, double beat) const
{
    return generator.isVisual() ? snapFine (beat) : snapToBar (beat);
}

double PlaylistComponent::nextBarAfter (double beat) const
{
    // beatOfBar of the following bar is always past this beat, wherever in its
    // bar the beat sits, so there is no special case for a beat on a bar line.
    return song.beatOfBar ((beat <= 0.0 ? 0 : song.toBarsAndBeats (beat).bar) + 1);
}

double PlaylistComponent::nearestBar (double beat, const juce::ValueTree& ignore) const
{
    if (beat <= 0.0)
        return 0.0;

    // The bar grid restarts at every change, so the last one at or before the
    // beat is the only one that decides where the bar lines around it fall.
    model::TimeSignature signature;
    double from = 0.0;

    for (const auto& change : song.getTimeSigChanges())
    {
        if (change.state == ignore)
            continue;

        if (change.getStartBeat() > beat)
            break;

        from = change.getStartBeat();
        signature = change.getSignature();
    }

    const auto beatsPerBar = std::max (0.25, signature.getBeatsPerBar());
    const auto before = from + std::floor ((beat - from) / beatsPerBar + beatTolerance) * beatsPerBar;
    const auto after = before + beatsPerBar;

    return beat - before < after - beat ? before : after;
}

double PlaylistComponent::barLengthAt (double beat) const
{
    const auto start = snapToBar (beat);
    return std::max (0.25, nextBarAfter (start) - start);
}

void PlaylistComponent::forEachBar (double untilBeat,
                                    const std::function<void (int, double, double)>& fn) const
{
    const auto changes = song.getTimeSigChanges();
    model::TimeSignature signature;
    size_t next = 0;
    double beat = 0.0;

    // A change is only picked up on the bar line at or after it starts: the
    // lane snaps every one it writes to a bar line, and rounding a hand-written
    // one up is better than drawing a bar the model would not agree exists.
    for (int bar = 0; beat <= untilBeat; ++bar)
    {
        while (next < changes.size() && changes[next].getStartBeat() <= beat + beatTolerance)
            signature = changes[next++].getSignature();

        const auto length = std::max (0.25, signature.getBeatsPerBar());
        fn (bar, beat, length);
        beat += length;
    }
}

double PlaylistComponent::shortestBar() const
{
    // 4/4 until the first change, so a song whose changes are all longer bars
    // still thins its lines against the four beats it opens with.
    auto shortest = model::TimeSignature().getBeatsPerBar();

    for (const auto& change : song.getTimeSigChanges())
        shortest = std::min (shortest, change.getSignature().getBeatsPerBar());

    return std::max (0.25, shortest);
}

//==============================================================================
// Model queries

std::optional<model::Pattern> PlaylistComponent::patternForRow (const model::Generator& generator) const
{
    // An audio row plays files, never patterns. It starts with no patterns at
    // all, but it is one click away from having one -- the slot grid will
    // happily make one for whichever generator is selected, and a drop selects
    // the audio generator it just filled. Without this the paint tool would
    // then lay clips on the row that sit there playing nothing, because
    // the sync only ever looks at its audio placements.
    if (! generator.playsPatterns())
        return std::nullopt;

    // the row's current pattern: the selected one for the selected generator,
    // its first pattern otherwise
    auto pattern = generator.getId() == selectedGeneratorId
                       ? generator.findPattern (selectedPatternId)
                       : std::nullopt;
    if (! pattern && generator.getNumPatterns() > 0)
        pattern = generator.getPattern (0);
    return pattern;
}

std::optional<PlaylistComponent::Placement> PlaylistComponent::placementFor (const juce::ValueTree& state) const
{
    if (! model::PlaylistItem::isPlacement (state))
        return std::nullopt;

    // An audio clip's length is in seconds, so how much of the grid it covers
    // depends on the tempo it plays through; the item works that out. Only a
    // pattern clip can come to nothing here (a pattern of no length): the
    // other kinds are clamped to a minimum length of their own.
    const model::PlaylistItem item (state);

    if (const auto length = item.getLengthBeats (song); length && *length > 0.0)
        return Placement { state, item.getStart(), *length };

    return std::nullopt;
}

std::vector<PlaylistComponent::Placement> PlaylistComponent::placementsFor (const model::Generator& generator) const
{
    // Both node types name their generator the same way, which is the whole
    // reason a row can be walked without caring which kind it holds.
    const auto generatorId = generator.getId();
    std::vector<Placement> result;

    for (const auto& child : song.getPlaylist().state)
        if (child[model::ids::generatorId].toString() == generatorId)
            if (auto placement = placementFor (child))
                result.push_back (*placement);

    return result;
}

std::optional<PlaylistComponent::Placement> PlaylistComponent::placementAt (const model::Generator& generator,
                                                                           double beat) const
{
    const auto placements = placementsFor (generator);

    // iterate in reverse so the most recently added clip wins on overlap
    for (auto i = placements.rbegin(); i != placements.rend(); ++i)
        if (beat >= i->start && beat < i->getEnd())
            return *i;

    return std::nullopt;
}

juce::Rectangle<float> PlaylistComponent::slotBounds (int row, double startBeats,
                                                      double lengthBeats) const
{
    return { beatToX (startBeats), rowY (row) + 2.0f,
             (float) (lengthBeats * pixelsPerBeat) - 1.0f, (float) rowHeight() - 4.0f };
}

std::optional<juce::Rectangle<float>> PlaylistComponent::boundsForClip (int row,
                                                                       const juce::ValueTree& state) const
{
    if (auto placement = placementFor (state))
        return slotBounds (row, placement->start, placement->length);
    return std::nullopt;
}

float PlaylistComponent::menuButtonWidthFor (float clipWidth, bool forFinger)
{
    // As long as what is left beside it is enough to grab the clip by. Its
    // name is cut to a letter or two by then, which is when swapping by the
    // menu, where the names are in full, is most use.
    if (clipWidth < 30.0f)
        return 0.0f;

    // As narrow as a mouse's it was a sliver under a finger.
    return forFinger ? juce::jlimit (menuButtonWidth, (float) touchTarget::minimum, clipWidth * 0.5f)
                   : menuButtonWidth;
}

juce::Rectangle<float> PlaylistComponent::patternMenuBounds (juce::Rectangle<float> clipRect) const
{
    const auto width = menuButtonWidthFor (clipRect.getWidth(), isForFinger());

    if (width <= 0.0f)
        return {};

    const auto height = isForFinger() ? menuButtonFingerHeight : clipRect.getHeight() * 0.5f;
    return { clipRect.getRight() - menuButtonInset - width, clipRect.getY() + 1.0f, width, height };
}

juce::Rectangle<float> PlaylistComponent::trimHandleBounds (juce::Rectangle<float> clipRect) const
{
    // Below this the grip would be most of the clip, and there would be no way
    // left to grab it to move it.
    if (clipRect.getWidth() < 24.0f)
        return {};

    return clipRect.removeFromRight (trimHandleWidth);
}

bool PlaylistComponent::isSilenced (const model::Generator& generator) const
{
    if (generator.isReference())
        return false;

    const bool pictures = generator.isVisual();

    // A group's mute and solo stand for its members' (see CoreSong.cpp); pictures
    // have no group and only answer to each other's solo (see VisualRenderer).
    auto groupOf = [this] (const model::Generator& g) { return song.findGroup (g.getGroupId()); };
    auto muted = [&] (const model::Generator& g)
    {
        const auto group = groupOf (g);
        return g.isMuted() || (group && group->isMuted());
    };
    auto soloed = [&] (const model::Generator& g)
    {
        const auto group = groupOf (g);
        return g.isSoloed() || (group && group->isSoloed());
    };

    if (muted (generator))
        return true;

    if (soloed (generator))
        return false;

    for (const auto& other : song.getGenerators())
        if (! other.isReference() && other.isVisual() == pictures && soloed (other))
            return true;

    return false;
}

bool PlaylistComponent::clipControlsRespond (const juce::ValueTree& clipState) const
{
    // Asked at the pointer, so with a mouse the clip is the one under it --
    // the hovered one, whose controls are showing. A finger hovers nothing:
    // only a selected clip's are showing.
    return ! isTouchUi || isSelected (clipState);
}

bool PlaylistComponent::showsClipControls (const juce::ValueTree& clipState, bool selected) const
{
    if (selected)
        return true;

    return ! isTouchUi && mouseIsOver && hoverClip.isValid() && hoverClip == clipState;
}

bool PlaylistComponent::isRangeFree (const model::Generator& generator, double startBeats,
                                     double lengthBeats, bool ignoreSelectedClips,
                                     const juce::ValueTree& alsoIgnore) const
{
    for (const auto& placement : placementsFor (generator))
    {
        if (ignoreSelectedClips && isSelected (placement.state))
            continue;
        if (alsoIgnore.isValid() && placement.state == alsoIgnore)
            continue;

        if (startBeats < placement.getEnd() - beatTolerance
                && placement.start < startBeats + lengthBeats - beatTolerance)
            return false;
    }
    return true;
}

//==============================================================================
// Selection (UI state only)

bool PlaylistComponent::isSelected (const juce::ValueTree& clip) const
{
    return std::find (selectedClips.begin(), selectedClips.end(), clip) != selectedClips.end();
}

void PlaylistComponent::selectClip (const juce::ValueTree& clip, bool extend)
{
    if (! extend)
    {
        if (isSelected (clip))
            return;   // keep a multi-selection intact when re-clicking part of it
        selectedClips.clear();
    }
    else if (isSelected (clip))
    {
        std::erase (selectedClips, clip);
        selectionChanged();
        return;
    }

    selectedClips.push_back (clip);
    selectionChanged();
}

void PlaylistComponent::addToSelection (const juce::ValueTree& clip)
{
    if (isSelected (clip))
        return;

    selectedClips.push_back (clip);
    selectionChanged();
}

void PlaylistComponent::clearSelection()
{
    if (selectedClips.empty())
        return;
    selectedClips.clear();
    selectionChanged();
}

bool PlaylistComponent::selectFirstClipOf (const juce::String& generatorId)
{
    std::optional<model::PlaylistItem> first;

    for (const auto& item : song.getPlaylist().getItems())
        if (item.getGeneratorId() == generatorId && item.getKind() != model::PlaylistItem::Kind::visual
            && (! first || item.getStart() < first->getStart()))
            first = item;

    if (! first)
        return false;

    selectedClips = { first->state };
    selectionChanged();
    return true;
}

void PlaylistComponent::pruneSelection()
{
    // Clips deleted (by us, by undo, or by a song reload) leave detached trees
    // behind; drop anything that is no longer part of the playlist.
    const auto playlistState = song.getPlaylist().state;
    std::erase_if (selectedClips, [&] (const juce::ValueTree& clip)
    {
        return ! clip.isAChildOf (playlistState);
    });
}

void PlaylistComponent::selectionChanged()
{
    if (selectedClips == notifiedSelection)
        return;   // the rubber band recomputes the same set on every mouse move

    notifiedSelection = selectedClips;
    updateShortcutHelp();   // some shortcuts only exist while something is selected
    updateClipBar();

    repaint();

    if (onClipSelectionChanged)
    {
        std::vector<model::PlaylistItem> items;

        for (const auto& state : selectedClips)
            if (model::PlaylistItem::isPlacement (state))
                items.emplace_back (state);

        onClipSelectionChanged (items);
    }
}

void PlaylistComponent::updateShortcutHelp()
{
    // What the bar lists is what works *now*: the active tool, whether there is
    // a selection to act on, and whether a held modifier has re-pointed the
    // drag. Ordered most-useful-first, because the bar drops the overflow.
    // What every app does the same way -- click to select, drag to move,
    // Delete, copy and cut -- is left out: the bar is for what is not
    // guessed.
    std::vector<ShortcutHelpBar::Entry> entries;
    const auto mods = juce::ModifierKeys::getCurrentModifiers();

    if (rackMode)
    {
        entries.push_back ({ "double click", "edit pattern" });
        entries.push_back ({ "drag label", "reorder tracks" });

        if (onShortcutHelpChanged)
            onShortcutHelpChanged (std::move (entries));

        return;
    }

    // A row's name is not the grid: none of the tools reach it, and what it
    // does is listed nowhere else, so it gets the bar to itself.
    if (hoverVolume)
    {
        entries.push_back ({ "drag up / down", "track volume" });
        entries.push_back ({ "Shift+drag", "finer" });
        entries.push_back ({ "double click", "default volume" });

        if (onShortcutHelpChanged)
            onShortcutHelpChanged (std::move (entries));

        return;
    }

    if (hoverLabel)
    {
        entries.push_back ({ "drag", "reorder tracks" });
        entries.push_back ({ "double click", "open generator" });
        entries.push_back ({ "right click", "rename / delete" });

        if (onShortcutHelpChanged)
            onShortcutHelpChanged (std::move (entries));

        return;
    }

    if (isTouchUi && ! hoverMarkerLane && hoverLaneRow < 0)
    {
        entries = ShortcutHelpBar::fingerEntries (drawsAlong);
        entries.push_back ({ "double click", "edit pattern" });

        if (onShortcutHelpChanged)
            onShortcutHelpChanged (std::move (entries));

        return;
    }

    // Over the tempo lane nothing the tools offer applies, so it gets the bar
    // to itself: none of these gestures exist anywhere else.
    if (hoverMarkerLane)
    {
        entries.push_back ({ "drag", "move tempo / time sig" });
        entries.push_back ({ "double click", "edit, or add a tempo change" });
        entries.push_back ({ "right click", "add or remove" });
    }
    else if (hoverLaneRow >= 0)
    {
        // Same treatment for an automation lane: its gestures exist nowhere
        // else, so the bar lists them alone while the pointer is over one.
        entries.push_back ({ "click", "add automation point" });
        entries.push_back ({ "right-click", "delete point" });
        entries.push_back ({ "double click", "add point on the line" });
        entries.push_back ({ "<snapKey>", selection::isSnapOverrideModifier (mods) ? "ignoring snap" : "ignore snap" });
    }
    else
    {
        // The same entries, in the same words, as the piano roll's bar: the
        // two grids share these gestures, so the bars have to agree on them.
        // Shift is the select tool while it is held, so the bar says what the
        // grid would actually do, not what the toolbar is set to.
        const bool extending = selection::isExtendModifier (mods);

        if (getEffectiveTool (mods) == Tool::select)
        {
            // Only ⌘ makes the band add to the selection; a ⇧-band replaces
            // it (see SelectionModifiers.h), so "extending" is the wrong test
            // for this entry even though it is the right one for the click.
            if (selection::isRubberBandExtendModifier (mods))
                entries.push_back ({ "drag", "add to selection" });

            if (extending)
                entries.push_back ({ "click clip", "add / remove" });

            entries.push_back ({ "<copyKey>+drag clip", "duplicate" });
        }
        else
        {
            entries.push_back ({ "drag", "paint pattern" });

            if (extending)
                entries.push_back ({ "drag clip", "extend selection" });

            entries.push_back ({ "<copyKey>+drag clip", "duplicate" });
            entries.push_back ({ "<selectKey>", "select tool" });
        }
    }

    if (! hoverMarkerLane && hoverLaneRow < 0)
    {
        const bool pattern = shortcuts::edgeResizesPattern();
        entries.push_back ({ "drag clip edge", pattern ? "pattern length" : "clip length" });
        entries.push_back ({ "<copyKey>+drag clip edge", pattern ? "clip length" : "pattern length" });
    }

    if (! selectedClips.empty())
    {
        entries.push_back ({ "<duplicate>", "duplicate" });
        entries.push_back ({ "Cmd+C / Cmd+X", "copy / cut" });
        entries.push_back ({ "right-click", "delete selected" });
        entries.push_back ({ "arrow keys", "move a bar" });

        // Only audio and picture clips leave the grid: patterns stay on bars.
        if (std::any_of (selectedClips.begin(), selectedClips.end(),
                         [] (const juce::ValueTree& clip) { return ! snapsToBars (clip); }))
            entries.push_back ({ "<snapKey>", selection::isSnapOverrideModifier (mods) ? "ignoring snap" : "ignore snap" });
    }

    // Paste is worth listing whenever there is something to paste, selection or
    // not -- it is the half of the clipboard that works on an empty grid.
    if (readClipboardPayload().isValid())
        entries.push_back ({ "Cmd+V", "paste at pointer" });

    entries.push_back ({ "drop audio", "place on a track" });

    entries.push_back (getEffectiveTool (mods) == Tool::select ? ShortcutHelpBar::Entry { "<paintTool>", "paint tool" }
                                                                : ShortcutHelpBar::Entry { "<selectTool>", "select tool" });
    entries.push_back ({ "double click", tool == Tool::select ? "edit or place pattern" : "edit pattern" });
    entries.push_back ({ "right-click label", "rename / delete" });

    entries.push_back ({ "right-drag", "erase" });

    entries.push_back ({ "Cmd+scroll", "zoom" });

    // Without a host there is nothing to remember: caching now would swallow
    // the first real call, which comes once the host has wired itself up.
    if (! onShortcutHelpChanged || entries == notifiedShortcuts)
        return;

    notifiedShortcuts = entries;
    onShortcutHelpChanged (std::move (entries));
}

//==============================================================================
// Mouse

juce::MouseCursor PlaylistComponent::cursorFor (juce::Point<float> position,
                                                juce::ModifierKeys mods) const
{
    if (markerLaneBounds().contains (position))
        return markerAt (position) ? juce::MouseCursor::DraggingHandCursor   // drag moves the change
                                   : juce::MouseCursor::NormalCursor;

    if (rulerBounds().contains (position))
        return juce::MouseCursor::PointingHandCursor;   // drag sets the loop range

    // An automation lane's gestures are its own, so its cursors are too.
    if (const int laneRow = laneRowAt (position.y); laneRow >= 0 && ! headerBounds().contains (position))
    {
        if (laneSelectorBounds (laneRow).contains (position))
            return juce::MouseCursor::PointingHandCursor;

        if (inLabelBand (position))
            return juce::MouseCursor::NormalCursor;

        const auto point = autoPointAt (laneRow, position);

        if (selection::isEraseGesture (mods))
            return point ? eraseCursor : juce::MouseCursor::NormalCursor;

        return point ? juce::MouseCursor::DraggingHandCursor
                     : juce::MouseCursor::CrosshairCursor;
    }

    if (const int overRow = rowAt (position.y);
        overRow >= 0 && overRow < song.getNumGenerators()
            && ! headerBounds().contains (position)
            && disclosureTarget (overRow).contains (position))
        return juce::MouseCursor::PointingHandCursor;   // toggles the lane

    if (volumeKnobAt (position) >= 0)
        return juce::MouseCursor::UpDownResizeCursor;

    if (inLabelBand (position) || headerBounds().contains (position))
        return juce::MouseCursor::NormalCursor;

    if (rowButtonAt (position) >= 0)
        return juce::MouseCursor::PointingHandCursor;

    const int row = clipRowAt (position.y);
    if (row < 0 || row >= song.getNumGenerators())
        return juce::MouseCursor::NormalCursor;

    auto generator = song.getGenerator (row);
    const auto beat = xToBeat (position.x);
    const auto placement = placementAt (generator, beat);

    // The erase gesture beats whichever tool is active.
    if (selection::isEraseGesture (mods))
        return placement ? eraseCursor : juce::MouseCursor::NormalCursor;

    if (placement)
    {
        const auto bounds = slotBounds (row, placement->start, placement->length);

        const bool live = clipControlsRespond (placement->state);

        if (live && trimHandleBounds (bounds).contains (position))
            return juce::MouseCursor::LeftRightResizeCursor;

        if (live && placement->isPattern() && patternMenuBounds (bounds).contains (position))
        {
            return juce::MouseCursor::PointingHandCursor;
        }


        // ⇧ with the paint tool starts a band from the clip rather than
        // grabbing it, so the clip is aimed at like the empty grid is.
        if (bandStartsOnClips (mods))
            return juce::MouseCursor::CrosshairCursor;

        return juce::MouseCursor::DraggingHandCursor;   // click selects, drag moves
    }

    // Empty grid: the paint tool would lay a clip here, the select tool would
    // start a rubber band. Both are aimed, so both get the crosshair.
    if (getEffectiveTool (mods) == Tool::select)
        return juce::MouseCursor::CrosshairCursor;

    if (paintLengthForRow (generator))
        return juce::MouseCursor::CrosshairCursor;

    return juce::MouseCursor::NormalCursor;
}

void PlaylistComponent::updateHover (juce::Point<float> position)
{
    lastMousePosition = position;
    setMouseCursor (cursorFor (position, juce::ModifierKeys::getCurrentModifiers()));

    // The lane has gestures of its own, so entering or leaving it changes what
    // the help bar has to say.
    if (const bool inLane = markerLaneBounds().contains (position); inLane != hoverMarkerLane)
    {
        hoverMarkerLane = inLane;
        updateShortcutHelp();
    }

    // An automation lane has gestures of its own too, so the help bar follows
    // the pointer into one the same way it follows it into the tempo lane.
    const int laneRow = ! inLabelBand (position) && ! headerBounds().contains (position)
                            ? laneRowAt (position.y) : -1;
    if (laneRow != hoverLaneRow)
    {
        hoverLaneRow = laneRow;
        updateShortcutHelp();
    }

    // So does a row's name.
    const int labelRow = inLabelBand (position) && ! headerBounds().contains (position)
                             ? clipRowAt (position.y) : -1;
    if (const bool overLabel = labelRow >= 0 && labelRow < song.getNumGenerators(); overLabel != hoverLabel)
    {
        hoverLabel = overLabel;
        updateShortcutHelp();
    }

    if (const bool overVolume = volumeKnobAt (position) >= 0; overVolume != hoverVolume)
    {
        hoverVolume = overVolume;
        updateShortcutHelp();
    }

    const int row = ! inLabelBand (position) && ! headerBounds().contains (position)
                        ? clipRowAt (position.y) : -1;
    const auto start = row >= 0 && row < song.getNumGenerators()
                           ? snapForRow (song.getGenerator (row), xToBeat (position.x))
                           : snapToBar (xToBeat (position.x));

    juce::ValueTree clipUnder;

    if (row >= 0 && row < song.getNumGenerators())
        if (const auto placement = placementAt (song.getGenerator (row), xToBeat (position.x)))
            clipUnder = placement->state;

    if (row != hoverRow || std::abs (start - hoverStartBeats) > beatTolerance || clipUnder != hoverClip)
    {
        hoverRow = row;
        hoverStartBeats = start;
        hoverClip = clipUnder;
        repaint();   // only on crossing into another slot, not on every mouse move
    }
}

void PlaylistComponent::mouseMove (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    mouseIsOver = true;
    lastMousePosition = e.position;

    if (rackMode)
    {
        setMouseCursor (rowButtonAt (e.position) >= 0 ? juce::MouseCursor::PointingHandCursor
                        : volumeKnobAt (e.position) >= 0  ? juce::MouseCursor::UpDownResizeCursor
                                                          : juce::MouseCursor::NormalCursor);
        return;
    }

    updateHover (e.position);
}

void PlaylistComponent::mouseExit (const juce::MouseEvent&)
{
    mouseIsOver = false;
    hoverRow = -1;
    hoverClip = {};
    hoverMarkerLane = false;
    hoverLabel = false;
    hoverVolume = false;
    hoverLaneRow = -1;
    updateShortcutHelp();
    repaint();
}

void PlaylistComponent::selectAllClips()
{
    std::vector<juce::ValueTree> all;

    for (int row = 0; row < song.getNumGenerators(); ++row)
        for (const auto& placement : placementsFor (song.getGenerator (row)))
            all.push_back (placement.state);

    selectedClips = std::move (all);
    selectionChanged();
}

// A trackpad pinch zooms in time about the pointer, as Cmd+scroll does.
void PlaylistComponent::mouseMagnify (const juce::MouseEvent& e, float scaleFactor)
{
    setPixelsPerBeat (pixelsPerBeat * (double) scaleFactor, e.position.x);
}

void PlaylistComponent::mouseWheelMove (const juce::MouseEvent& e,
                                        const juce::MouseWheelDetails& wheel)
{
    if (e.mods.isCommandDown())
    {
        setPixelsPerBeat (pixelsPerBeat * std::pow (2.0, (double) wheel.deltaY * 1.5), e.position.x);
        return;
    }

    // Everything else belongs to the viewport: plain scrolling pans the grid,
    // and a shifted or horizontal wheel pans it in time.
    Component::mouseWheelMove (e, wheel);
}

void PlaylistComponent::mouseDoubleClick (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (e.mods.isPopupMenu())
        return;   // the press already opened a menu

    if (! twoFingerScroll.isDoubleTap())
        return;   // the first of them put it there, or was on something else

    if (rowButtonAt (e.position) >= 0)
        return;   // pressed twice, not the clip under it opened

    // A quick second press on a switch is the switch pressed again, which the
    // press has done; it opens nothing.
    if (inLabelBand (e.position))
        if (const int row = clipRowAt (e.position.y); rowSwitchAt (row, e.position) != RowSwitch::none)
            return;

    if (const int row = volumeKnobAt (e.position); row >= 0)
    {
        if (! isVolumePopupFor (row))
            undoManager.beginNewTransaction();

        // Where the mixer's fader goes back to.
        song.getGenerator (row).setVolumeDb (model::Generator::defaultVolumeDb, &undoManager);
        return;
    }

    // In the rack a double click opens what was double clicked: a label its
    // generator, a band the pattern it is playing.
    if (rackMode)
    {
        if (headerBounds().contains (e.position))
            return;

        const int row = clipRowAt (e.position.y);

        if (row < 0 || row >= song.getNumGenerators())
            return;

        auto generator = song.getGenerator (row);

        if (inLabelBand (e.position))
        {
            openTrack (generator);
        }
        else if (auto pattern = rackPatternFor (generator); pattern && onEditPattern)
        {
            onEditPattern (generator.getId(), pattern->getId());
        }

        return;
    }

    if (markerLaneBounds().contains (e.position))
    {
        if (auto marker = markerAt (e.position))
        {
            if (marker->isTempo())
                editTempoValue (marker->state, 0.0);
            else
                chooseTimeSigValue (marker->state, 0.0, marker->bounds);
        }
        else if (openingBounds().contains (e.position))
        {
            // Not the beat under the finger: a change there would leave the
            // tempo meant to be put right as it was, for a beat or two.
            editTempoValue ({}, 0.0);
        }
        else
        {
            // Empty lane adds a tempo change, because that is the kind that can
            // go where it was clicked; a time signature has to be picked from
            // the menu, which is also where it is told which bar it lands on.
            editTempoValue ({}, std::max (0.0, std::round (xToBeat (e.position.x))));
        }

        return;
    }

    if (headerBounds().contains (e.position))
        return;

    // A double click on a row label opens that generator's window, the same
    // window a clip's double click opens on the roll, or its details.
    if (inLabelBand (e.position))
    {
        if (const int labelRow = clipRowAt (e.position.y);
            labelRow >= 0 && labelRow < song.getNumGenerators())
            openTrack (song.getGenerator (labelRow));

        return;
    }

    // A double click on an automation lane's line splits the segment: the new
    // point takes the value the curve already has on that beat, so the shape
    // does not jump. The press before this either grabbed a point (nothing
    // more to do here) or was on the line, where a single click deliberately
    // does nothing.
    if (const int laneRow = laneRowAt (e.position.y); laneRow >= 0)
    {
        if (autoPointAt (laneRow, e.position))
            return;

        auto laneGenerator = song.getGenerator (laneRow);
        auto lane = displayedLaneFor (laneGenerator);

        if (! lane || ! isNearCurveSegment (laneRow, e.position))
            return;

        const auto beat = nearestFree (xToBeat (e.position.x), e.mods);

        // The first click of this double click may already have added a point
        // here; a second one on the same beat would only stack.
        for (const auto& existing : lane->getPoints())
            if (std::abs (existing.getBeat() - beat) < beatTolerance)
                return;

        undoManager.beginNewTransaction();
        lane->addPoint (beat, curveValueAtBeat (lane->getPoints(), beat), &undoManager);
        return;
    }

    const int row = clipRowAt (e.position.y);
    if (row < 0 || row >= song.getNumGenerators())
        return;

    auto generator = song.getGenerator (row);

    // A pattern clip opens its pattern and a drawn picture what draws it. An
    // audio clip is its file, with no editor: its settings are all there is.
    if (auto placement = placementAt (generator, xToBeat (e.position.x)))
    {
        if (placement->isPattern() && onEditPattern)
        {
            const model::PlaylistClip clip (placement->state);
            onEditPattern (clip.getGeneratorId(), clip.getPatternId());
        }
        else if (placement->isVisual() && onEditVisualClip)
        {
            onEditVisualClip (model::VisualClip (placement->state));
        }
        else if (placement->isAudio() && onShowDetails)
        {
            // Among others selected it is not what the details would show.
            selectedClips = { placement->state };
            selectionChanged();
            onShowDetails();
        }

        return;
    }

    // Empty grid with the select tool lays down what one click with the paint
    // tool would, as the piano roll does with a note. Not for the select tool
    // that is only Shift held: the paint tool is a click away there.
    if (tool != Tool::select || selection::isEraseGesture (e.mods))
        return;

    if (generator.isVisual())
    {
        const auto beat = xToBeat (e.position.x);
        askForFlipbook (generator, flipbookRange (generator, beat, beat, false));
        return;
    }

    undoManager.beginNewTransaction();

    if (auto painted = paintClip (row, xToBeat (e.position.x)); painted.isValid())
        selectClip (painted, false);

    updateHover (e.position);
}

void PlaylistComponent::openTrack (const model::Generator& generator)
{
    if (generator.playsPatterns())
    {
        if (onOpenGenerator)
            onOpenGenerator (generator.getId());

        return;
    }

    // Audio and pictures: no instrument, so no window. The details show the
    // track's strip, once no clip is selected.
    clearSelection();

    if (onSelectGenerator)
        onSelectGenerator (generator.getId());

    if (onShowDetails)
        onShowDetails();
}

void PlaylistComponent::updateMeters (const PeakSource& source)
{
    rowMeters.update (source);

    if (volumePopup != nullptr)
        volumePopup->setLevelDb (rowMeters.getLevelDb (volumePopup->getGeneratorId()));
}

bool PlaylistComponent::keyPressed (const juce::KeyPress& key)
{
    // Esc puts the volume's fader away, and takes back a drag on the knob.
    if (volumePopup != nullptr && key == juce::KeyPress::escapeKey)
    {
        cancelDrag();
        closeVolumePopup();
        return true;
    }

    // The rack has no clips to copy, delete or paint, and its ⌘D is the
    // host's: clone the pattern being worked on.
    if (rackMode)
        return key == juce::KeyPress::escapeKey && dragAs<VolumeDrag>() != nullptr && cancelDrag();

    // Esc takes back the drag under way; with none, it lets go of the
    // selection. With neither it is not ours.
    if (key == juce::KeyPress::escapeKey)
    {
        if (cancelDrag())
            return true;

        if (selectedClips.empty())
            return false;

        clearSelection();
        return true;
    }

    if (shortcuts::matches (key, shortcuts::Command::duplicate))
    {
        // With nothing to duplicate the key is the app's, if it has a use for
        // it -- but not to clone a pattern: over the arrangement that would be
        // a ⌘D that missed, not one that was meant.
        if (selectedClips.empty())
            return shortcuts::matches (key, shortcuts::Command::clonePattern);

        duplicateSelection();
        return true;
    }

    if (key == juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0))
    {
        selectAllClips();
        return true;
    }

    // Left / right move the selection a bar; with nothing selected they are
    // left to the viewport.
    if (key == juce::KeyPress (juce::KeyPress::leftKey) || key == juce::KeyPress (juce::KeyPress::rightKey))
        return nudgeSelection (key.getKeyCode() == juce::KeyPress::rightKey ? 1 : -1);

    if (key == juce::KeyPress ('c', juce::ModifierKeys::commandModifier, 0))
    {
        copySelection();
        return true;
    }

    if (key == juce::KeyPress ('x', juce::ModifierKeys::commandModifier, 0))
    {
        cutSelection();
        return true;
    }

    if (key == juce::KeyPress ('v', juce::ModifierKeys::commandModifier, 0))
    {
        pasteClips();
        return true;
    }

    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        deleteSelection();
        return true;
    }

    if (shortcuts::matches (key, shortcuts::Command::paintTool))
    {
        setTool (Tool::paint);
        return true;
    }

    if (shortcuts::matches (key, shortcuts::Command::selectTool))
    {
        setTool (Tool::select);
        return true;
    }

    if (const bool in = shortcuts::matches (key, shortcuts::Command::zoomIn);
        in || shortcuts::matches (key, shortcuts::Command::zoomOut))
    {
        zoomBy (in ? 1.5 : 1.0 / 1.5);
        return true;
    }

    // MainComponent owns Space and ⌘Z / ⇧⌘Z globally: let everything else
    // bubble up to it.
    return false;
}

} // namespace carve::app

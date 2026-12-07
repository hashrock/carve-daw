#include "PlaylistComponent.h"
#include "base/PerfProbe.h"
#include "AppClipboard.h"
#include "Fonts.h"
#include "Palette.h"
#include "TimelineView.h"
#include "TouchUi.h"
#include "model/VisualSampler.h"
#include "visual/MediaCache.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

#include <juce_audio_formats/juce_audio_formats.h>

namespace carve::app
{

namespace
{
    // Beats are doubles, so every "is this the same bar / does this overlap"
    // test needs a little slack.
    constexpr double beatTolerance = 1.0e-9;

    // The clipboard payload's root, named for this app: the system clipboard is
    // shared with every other program on the machine, so a paste has to be able
    // to tell that what it found is not ours and leave it alone.
    const juce::Identifier clipboardType ("CARVECLIPS");
    const juce::Identifier clipboardVersion ("version");
    constexpr int clipboardFormatVersion = 1;

    // Written next to each copied clip so a paste into a song where the
    // original generator has gone still has something to match on.
    const juce::Identifier clipboardGeneratorName ("generatorName");
    const juce::Identifier clipboardPatternName ("patternName");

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

    // What can be dropped on the grid. Deliberately the formats JUCE reads out
    // of the box, which is also all a wave clip can play: registerBasicFormats
    // is what both the peak reader and the model's length probe use.
    bool isAudioFile (const juce::String& path)
    {
        return juce::File (path).hasFileExtension ("wav;aiff;aif;flac;ogg;mp3;m4a;caf");
    }

    // "140" rather than "140.00", because a marker is only a few characters
    // wide -- but a tempo that really has a fraction in it still shows it.
    juce::String formatBpm (double bpm)
    {
        if (std::abs (bpm - std::round (bpm)) < 0.005)
            return juce::String ((int) std::round (bpm));

        return juce::String (bpm, 2).trimCharactersAtEnd ("0");
    }

    juce::String formatTimeSig (model::TimeSignature sig)
    {
        return juce::String (sig.numerator) + "/" + juce::String (sig.denominator);
    }

    // "0.65" rather than "0.650000", and whole numbers without the point: the
    // readout is glanced at mid-drag, not studied.
    juce::String formatAutoValue (float value)
    {
        if (std::abs (value - std::round (value)) < 0.005f)
            return juce::String ((int) std::round (value));

        return juce::String (value, 2).trimCharactersAtEnd ("0");
    }

    // The curve's value at a beat. Segments are straight lines here -- the
    // model's bend value is deliberately ignored this pass -- and the curve is
    // flat before the first point and after the last, which is also how the
    // engine plays it.
    float curveValueAtBeat (const std::vector<model::AutomationPoint>& points, double beat)
    {
        if (points.empty())
            return 0.0f;

        if (beat <= points.front().getBeat())
            return points.front().getValue();

        for (size_t i = 1; i < points.size(); ++i)
        {
            const auto b0 = points[i - 1].getBeat(), b1 = points[i].getBeat();

            if (beat <= b1)
            {
                // Two points on one beat make a step; the later one wins from
                // that beat on, which is what dividing by ~zero would not say.
                if (b1 - b0 < beatTolerance)
                    return points[i].getValue();

                const auto t = (beat - b0) / (b1 - b0);
                return points[i - 1].getValue()
                         + (float) t * (points[i].getValue() - points[i - 1].getValue());
            }
        }

        return points.back().getValue();
    }

    // The colours the two kinds of change carry everywhere they are drawn: on
    // the lane, and as the line down the grid where they take effect.
    constexpr juce::uint32 tempoColour = 0xff4fa3c7, timeSigColour = 0xff9b7fd4;

    // What the signature menu offers. Anything else needs a text field for two
    // numbers, which is a lot of dialog for a case this rare.
    constexpr model::TimeSignature commonTimeSignatures[] = {
        { 4, 4 }, { 3, 4 }, { 2, 4 }, { 5, 4 }, { 6, 4 }, { 6, 8 }, { 7, 8 }, { 9, 8 }, { 12, 8 }
    };

    // The timeline's text is a size up from the app's smallest. It is read
    // while something else has the attention -- a clip is dragged, a knob is
    // being turned in another window -- and the arrangement should be legible
    // at a glance rather than examined, which is what the smaller sizes are
    // for. The row's name is a size up again: it is what the eye scans down.
    constexpr float timelineTextHeight = fonts::normal;
    constexpr float rowLabelTextHeight = 15.0f;

    // Built where it is used rather than kept: a Font at namespace scope would
    // be constructed before the graphics side of JUCE is ready for it.
    juce::Font markerFont()  { return juce::Font (uiFont (fonts::small)); }
} // namespace

PlaylistComponent::PlaylistComponent (juce::UndoManager& um)
    : undoManager (um), eraseCursor (makeEraseCursor())
{
    song.state.addListener (this);

    // Two fingers spread or closed sideways zoom the timeline about the point
    // between them. The rack fits its loop to the width and has no zoom.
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

    paintToolButton.setTooltip (TRANS ("Paint (B): drag to lay the selected pattern into empty bars"));
    selectToolButton.setTooltip (TRANS ("Select (E): click and drag clips, or rubber-band empty space"));
    // Plain ASCII: a char* literal with anything else in it trips a jassert in
    // juce::String.
    zoomOutButton.setTooltip (keynames::forPlatform (TRANS ("Zoom out (- key, or cmd-scroll)")));
    zoomInButton.setTooltip (keynames::forPlatform (TRANS ("Zoom in (= key, or cmd-scroll)")));
    addTrackButton.setTooltip (TRANS ("Add a Generator: a row for an instrument (or for audio, or video)"));

    for (auto* b : { &paintToolButton, &selectToolButton, &zoomOutButton, &zoomInButton,
                     &addTrackButton })
    {
        b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe08a3c));
        b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        // Buttons never take focus themselves: the component owns ⌘D and the
        // tool shortcuts, and clicking one must not steal the keyboard from
        // the grid.
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }

    paintToolButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    selectToolButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    zoomOutButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    zoomInButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    latchedKeys.addTo (*this);
    latchedKeys.onChanged = [this] (juce::ModifierKeys mods) { setTouchModifiers (mods); };

    paintToolButton.onClick = [this] { setTool (Tool::paint); };
    selectToolButton.onClick = [this] { setTool (Tool::select); };
    zoomOutButton.onClick = [this] { zoomBy (1.0 / 1.5); };
    zoomInButton.onClick = [this] { zoomBy (1.5); };
    addTrackButton.onClick = [this]
    {
        if (onAddGenerator)
            onAddGenerator (addTrackButton.getScreenBounds());
    };

    setWantsKeyboardFocus (true);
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

    dragMode = DragMode::none;
    trimClip = {};
    dragAutoPoint = {};
    dragAutoRow = -1;
    rubberBand = {};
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
    repaint();
}

void PlaylistComponent::setTool (Tool newTool)
{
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

        repaint (column (playheadBeats));
        playheadBeats = beats;
        repaint (column (playheadBeats));
    }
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
        dragMode = DragMode::none;
        rubberBand = {};
        fileDropTarget.reset();
        clearSelection();
        rackBarGeneratorId = {};

        paintToolButton.setVisible (! rackMode);
        selectToolButton.setVisible (! rackMode);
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

    available -= labelWidth + 16;
    pixelsPerBeat = juce::jlimit (minPixelsPerBeat, maxRackPixelsPerBeat, available / juce::jmax (1.0, rackLoopBeats));
}

void PlaylistComponent::refresh()
{
    carve::perf::Scope perfProbe ("playlist.refresh");
    pruneSelection();
    selectionChanged();   // an undo or a reload can have taken clips out from under us
    updateSize();
    repaint();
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
    auto width = labelWidth + juce::roundToInt (getContentLengthBeats() * pixelsPerBeat);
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
    return headerHeight() + juce::jmax (rowHeight, rowsHeight) + addRowHeight;
}

int PlaylistComponent::rowTotalHeight (int row) const
{
    return rowHeight + (isRowExpanded (row) ? automationLaneHeight : 0);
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

    return y < rowY (row) + (float) rowHeight ? row : -1;
}

int PlaylistComponent::laneRowAt (float y) const
{
    const int row = rowAt (y);
    if (row < 0 || row >= song.getNumGenerators() || ! isRowExpanded (row))
        return -1;

    return y >= rowY (row) + (float) rowHeight ? row : -1;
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
    paintToolButton.setBounds (origin.x + toolbarInset + 6, y, iconToolWidth, h);
    selectToolButton.setBounds (paintToolButton.getRight(), y, iconToolWidth, h);

    // The rack has no tools to pick, so zoom takes their place.
    auto toolsRight = selectToolButton.getRight();

    if (latchedKeys.isVisible())
    {
        latchedKeys.erase.setBounds (toolsRight + 8, y, iconToolWidth, h);
        toolsRight = latchedKeys.erase.getRight();
    }

    zoomOutButton.setBounds (rackMode ? origin.x + toolbarInset + 6 : toolsRight + 12, y, toolStrip::zoomWidth, h);
    zoomInButton.setBounds (zoomOutButton.getRight(), y, toolStrip::zoomWidth, h);

    // "+ Generator" sits under the last row rather than in the toolbar: the row
    // labels down the left *are* the generator list, and the way to add to a
    // list is a button at the end of it. It scrolls up and down with the rows
    // it belongs to, and sideways it stays pinned to the label band the same
    // way the labels themselves do.
    // As wide as the label band, or as its word needs ("ジェネレーター" is
    // wider): the band under the last row has nothing else in it to cover.
    const auto addHeight = addRowHeight - 12;
    addTrackButton.setBounds ((int) labelBandLeft() + 6,
                              (int) rowY (song.getNumGenerators()) + 6,
                              juce::jmax (labelWidth - 12, addTrackButton.getWidthForText (addHeight, 8)), addHeight);

    updateClipBar();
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

    view = view.withTrimmedTop (headerHeight()).withTrimmedLeft (labelWidth).reduced (4);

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

void PlaylistComponent::beginLengthGesture()
{
    // The clip that ends last is the one the handle holds, as the edge a
    // mouse would grab. A pattern clip's handle resizes the pattern itself,
    // as the grip on its edge does without ⌘: the bars it lasts are the
    // pattern's, and every clip playing it at full length follows (see
    // patternLengthFollowers). Other clips take the same length as the
    // grabbed one, kind by kind (see trimSelectionTo).
    trimClip = {};
    trimTargets.clear();
    patternFollowers.clear();
    lengthGestureIsPattern = false;

    for (const auto& state : selectedClips)
        if (const auto placement = placementFor (state);
            placement && (! trimClip.isValid() || placement->getEnd() > lengthGestureEnd))
        {
            trimClip = state;
            lengthGestureEnd = placement->getEnd();
        }

    if (! trimClip.isValid())
        return;

    undoManager.beginNewTransaction();
    trimLastEnd = lengthGestureEnd;

    if (trimClip.hasType (model::ids::CLIP))
    {
        const model::PlaylistClip clip (trimClip);

        if (auto generator = song.findGenerator (clip.getGeneratorId()))
            if (auto pattern = generator->findPattern (clip.getPatternId()))
            {
                lengthGestureIsPattern = true;
                patternFollowers = patternLengthFollowers (*generator, *pattern);
                return;
            }
    }

    for (const auto& state : selectedClips)
        if (state.getType() == trimClip.getType())
            trimTargets.push_back (state);
}

void PlaylistComponent::dragLengthBy (float pixels)
{
    if (! trimClip.isValid())
        return;

    // The same snapping the edge drag does, kind by kind.
    const auto beat = lengthGestureEnd + (double) pixels / pixelsPerBeat;
    const auto start = (double) trimClip[model::ids::start];

    if (lengthGestureIsPattern)
        dragPatternLengthTo (std::max (nearestBar (beat), start + barLengthAt (start)));
    else if (trimClip.hasType (model::ids::VISUALCLIP))
        trimSelectionTo (std::max (nearestFine (beat), start + fineStep()));
    else if (trimClip.hasType (model::ids::AUDIOCLIP))
        trimSelectionTo (std::max (nearestFine (beat), start + fineStep()));
    else
        trimSelectionTo (std::max (nearestBar (beat), start + barLengthAt (start)));
}

void PlaylistComponent::endLengthGesture()
{
    trimClip = {};
    trimTargets.clear();
    patternFollowers.clear();
    lengthGestureIsPattern = false;
    updateClipBar();
}

// The duplicate pad dragged rather than tapped: the ⌘-drag of a mouse, with
// the pad standing in for the clip under the pointer. The selection is moved
// by the drag, and copies are put down where it started as soon as it has
// cleared that place (see syncDragDuplicate), so the clips left behind are
// the copies and the ones under the finger are the selection.
void PlaylistComponent::beginDuplicateDrag()
{
    if (selectedClips.empty())
        return;

    // The earliest clip anchors the move: it is the one that lands on the grid.
    std::optional<double> anchor;
    dragOriginStarts.clear();

    for (const auto& state : selectedClips)
        if (auto placement = placementFor (state))
        {
            dragOriginStarts.push_back (placement->start);
            anchor = anchor ? std::min (*anchor, placement->start) : placement->start;
        }

    if (! anchor || dragOriginStarts.size() != selectedClips.size())
    {
        dragOriginStarts.clear();
        return;
    }

    undoManager.beginNewTransaction();
    dragMode = DragMode::move;
    dragAnchorOriginStart = *anchor;
    dragLastStart = *anchor;
    originCopies.clear();
    dragFine = std::none_of (selectedClips.begin(), selectedClips.end(), snapsToBars);
}

void PlaylistComponent::dragDuplicateBy (float pixels)
{
    if (dragMode != DragMode::move)
        return;

    const auto target = dragAnchorOriginStart + (double) pixels / pixelsPerBeat;
    dragSelectionTo (dragFine ? nearestFine (target) : nearestBar (target),
                     juce::ModifierKeys (juce::ModifierKeys::commandModifier));
}

void PlaylistComponent::endDuplicateDrag()
{
    if (dragMode != DragMode::move)
        return;

    originCopies.clear();   // they stay in the song; only the handle on them goes
    dragOriginStarts.clear();
    dragMode = DragMode::none;
    updateClipBar();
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
                                                            double anchorBeat, double beat) const
{
    const auto anchor = snapFine (anchorBeat);
    double lo = anchor, hi = anchor + barLengthAt (anchor);

    if (flipbookDragged)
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
    if (generator.isVisualSampler())
        return barLengthAt (hoverStartBeats);

    if (auto pattern = patternForRow (generator); pattern && pattern->getLengthBeats() > 0.0)
        return pattern->getLengthBeats();

    return std::nullopt;
}

double PlaylistComponent::snapForRow (const model::Generator& generator, double beat) const
{
    return generator.isVisualSampler() ? snapFine (beat) : snapToBar (beat);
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
    // EditSync only ever looks at its audio placements.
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
             (float) (lengthBeats * pixelsPerBeat) - 1.0f, (float) rowHeight - 4.0f };
}

std::optional<juce::Rectangle<float>> PlaylistComponent::boundsForClip (int row,
                                                                       const juce::ValueTree& state) const
{
    if (auto placement = placementFor (state))
        return slotBounds (row, placement->start, placement->length);
    return std::nullopt;
}

juce::Rectangle<float> PlaylistComponent::patternMenuBounds (juce::Rectangle<float> clipRect) const
{
    // Only worth offering once the clip is wide enough to hold the chevron and
    // still show some of its name.
    if (clipRect.getWidth() < 46.0f)
        return {};

    return { clipRect.getRight() - menuButtonInset - menuButtonWidth, clipRect.getY() + 1.0f,
             menuButtonWidth, clipRect.getHeight() * 0.5f };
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

    const bool pictures = generator.isVisualSampler();

    // A group's mute and solo stand for its members' (see EditSync); pictures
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
        if (! other.isReference() && other.isVisualSampler() == pictures && soloed (other))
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
    if (hoverLabel)
    {
        entries.push_back ({ "drag", "reorder tracks" });
        entries.push_back ({ "double click", "open generator" });
        entries.push_back ({ "right click", "rename / delete" });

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
        entries.push_back ({ "Alt", selection::isSnapOverrideModifier (mods) ? "ignoring snap" : "ignore snap" });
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

            entries.push_back ({ "Cmd+drag clip", "duplicate" });
        }
        else
        {
            entries.push_back ({ "drag", "paint pattern" });

            if (extending)
                entries.push_back ({ "drag clip", "extend selection" });

            entries.push_back ({ "Cmd+drag clip", "duplicate" });
            entries.push_back ({ "Shift", "select tool" });
        }
    }

    if (! hoverMarkerLane && hoverLaneRow < 0)
    {
        entries.push_back ({ "drag clip edge", "pattern length" });
        entries.push_back ({ "Cmd+drag clip edge", "clip length" });
    }

    if (! selectedClips.empty())
    {
        entries.push_back ({ "Cmd+D", "duplicate" });
        entries.push_back ({ "Cmd+C / Cmd+X", "copy / cut" });
        entries.push_back ({ "right-click", "delete selected" });
        entries.push_back ({ "arrow keys", "move a bar" });

        // Only audio and picture clips leave the grid: patterns stay on bars.
        if (std::any_of (selectedClips.begin(), selectedClips.end(),
                         [] (const juce::ValueTree& clip) { return ! snapsToBars (clip); }))
            entries.push_back ({ "Alt", selection::isSnapOverrideModifier (mods) ? "ignoring snap" : "ignore snap" });
    }

    // Paste is worth listing whenever there is something to paste, selection or
    // not -- it is the half of the clipboard that works on an empty grid.
    if (readClipboardPayload().isValid())
        entries.push_back ({ "Cmd+V", "paste at pointer" });

    entries.push_back ({ "drop audio", "place on a track" });

    entries.push_back (getEffectiveTool (mods) == Tool::select ? ShortcutHelpBar::Entry { "B", "paint tool" }
                                                                : ShortcutHelpBar::Entry { "E", "select tool" });
    entries.push_back ({ "double click", "edit pattern" });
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
// Painting

const PlaylistComponent::WaveformPeaks& PlaylistComponent::peaksFor (const juce::File& file)
{
    const auto key = file.getFullPathName();

    if (const auto existing = peakCache.find (key); existing != peakCache.end())
        return existing->second;

    // Inserted before the read, and left empty if it fails: a file that has
    // gone missing must not be re-opened on every repaint.
    auto& peaks = peakCache[key];

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));

    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        return peaks;

    peaks.lengthSeconds = (double) reader->lengthInSamples / reader->sampleRate;
    peaks.minima.resize ((size_t) waveformBuckets);
    peaks.maxima.resize ((size_t) waveformBuckets);

    // A fixed number of buckets over the whole file, rather than one per pixel:
    // the same peaks then serve every placement of the file at every zoom, and
    // the file is read exactly once.
    for (int bucket = 0; bucket < waveformBuckets; ++bucket)
    {
        const auto from = reader->lengthInSamples * bucket / waveformBuckets;
        const auto to = reader->lengthInSamples * (bucket + 1) / waveformBuckets;

        juce::Range<float> range;
        reader->readMaxLevels (from, std::max ((juce::int64) 1, to - from), &range, 1);

        peaks.minima[(size_t) bucket] = range.getStart();
        peaks.maxima[(size_t) bucket] = range.getEnd();
    }

    return peaks;
}

juce::Image PlaylistComponent::clipThumbnailFor (const juce::File& file)
{
    const auto media = visual::getSharedMediaCache().get (file);

    if (media == nullptr || media->frames.empty())
        return {};

    auto& entry = clipThumbnails[file.getFullPathName()];

    if (entry.source != media || ! entry.image.isValid())
    {
        const auto& frame = media->frames.front();
        const auto height = 64;
        const auto width = juce::jmax (1, frame.getWidth() * height / juce::jmax (1, frame.getHeight()));
        entry = { media, frame.rescaled (width, height, juce::Graphics::mediumResamplingQuality) };
    }

    return entry.image;
}

void PlaylistComponent::paintVisualClip (juce::Graphics& g, const model::Generator&,
                                         const model::VisualClip& clip, juce::Rectangle<float> r,
                                         juce::Colour colour, bool selected, bool showGrip)
{
    // Darker than a pattern clip, so the picture on it reads.
    const auto fill = colour.darker (0.55f);
    g.setColour (selected ? fill.brighter (0.35f) : fill);
    g.fillRoundedRectangle (r, 3.0f);

    const auto file = clip.getFile();
    const bool present = file.existsAsFile();
    auto inner = r.reduced (2.0f);

    // The picture at the clip's start, as tall as the clip, cut off by its
    // end when the clip is shorter than the picture is wide.
    if (const auto thumb = clipThumbnailFor (file); thumb.isValid() && inner.getWidth() > 4.0f)
    {
        const auto h = inner.getHeight();
        const auto w = h * (float) thumb.getWidth() / (float) thumb.getHeight();
        juce::Graphics::ScopedSaveState saved (g);
        g.reduceClipRegion (inner.toNearestInt());
        g.drawImage (thumb, { inner.getX(), inner.getY(), w, h }, juce::RectanglePlacement::stretchToFit);
        inner.removeFromLeft (w + 4.0f);
    }

    g.setColour (selected ? juce::Colours::white : juce::Colours::black.withAlpha (0.5f));
    g.drawRoundedRectangle (r, 3.0f, selected ? 1.6f : 1.0f);

    const auto grip = showGrip ? trimHandleBounds (r) : juce::Rectangle<float>();

    if (! grip.isEmpty())
    {
        g.setColour (juce::Colours::white.withAlpha (0.25f));
        g.fillRect (grip.reduced (1.0f, 4.0f));
    }

    g.setColour (present ? juce::Colours::white.withAlpha (0.9f) : juce::Colour (0xffe0a060));
    g.setFont (uiFont (timelineTextHeight));
    g.drawText (present ? clip.getName() : TRANS ("<name> (missing)").replace ("<name>", clip.getName()),
                inner.withRight (juce::jmin (inner.getRight(), grip.isEmpty() ? r.getRight() : grip.getX()))
                    .reduced (2.0f, 0.0f).toNearestInt(),
                juce::Justification::centredLeft);
}

void PlaylistComponent::paintAudioClip (juce::Graphics& g, const model::AudioClip& clip,
                                        juce::Rectangle<float> r, juce::Colour colour, bool selected,
                                        bool showGrip)
{
    g.setColour (selected ? colour.brighter (0.4f) : colour);
    g.fillRoundedRectangle (r, 3.0f);

    const auto& peaks = peaksFor (clip.getFile());

    if (! peaks.minima.empty() && peaks.lengthSeconds > 0.0 && r.getWidth() >= 2.0f)
    {
        // Which slice of the source this placement shows. Past the end of the
        // file there is nothing to draw and the clip plays silence, so the
        // waveform simply stops -- which is also how an over-long clip reads.
        const auto fromSeconds = clip.getOffsetSeconds();
        const auto toSeconds = fromSeconds + clip.getLengthSeconds();
        const auto buckets = (double) peaks.minima.size();
        const auto centreY = r.getCentreY();
        const auto halfHeight = r.getHeight() * 0.5f - 3.0f;
        const auto width = (int) r.getWidth();

        juce::Graphics::ScopedSaveState saved (g);
        g.reduceClipRegion (r.toNearestInt());
        g.setColour (juce::Colours::black.withAlpha (0.45f));

        for (int x = 0; x < width; ++x)
        {
            const auto seconds = juce::jmap ((double) x, 0.0, (double) width, fromSeconds, toSeconds);
            const auto bucket = (int) (seconds / peaks.lengthSeconds * buckets);

            if (bucket < 0 || bucket >= (int) peaks.minima.size())
                continue;

            const auto top = centreY - peaks.maxima[(size_t) bucket] * halfHeight;
            const auto bottom = centreY - peaks.minima[(size_t) bucket] * halfHeight;
            g.fillRect (r.getX() + (float) x, top, 1.0f, std::max (1.0f, bottom - top));
        }
    }

    g.setColour (selected ? juce::Colours::white : juce::Colours::black.withAlpha (0.5f));
    g.drawRoundedRectangle (r, 3.0f, selected ? 1.6f : 1.0f);

    // The grip that trims the placement, drawn so it is findable without
    // hunting for the edge.
    const auto grip = showGrip ? trimHandleBounds (r) : juce::Rectangle<float>();

    if (! grip.isEmpty())
    {
        g.setColour (juce::Colours::black.withAlpha (0.3f));
        g.fillRect (grip.reduced (1.0f, 4.0f));
    }

    g.setColour (juce::Colours::black.withAlpha (0.75f));
    g.setFont (uiFont (timelineTextHeight));
    g.drawText (clip.getName(),
                r.withTrimmedRight (grip.isEmpty() ? 0.0f : trimHandleWidth).reduced (4.0f, 0.0f).toNearestInt(),
                juce::Justification::centredLeft);
}

void PlaylistComponent::paintAutomationLane (juce::Graphics& g, int row,
                                            const model::Generator& generator, juce::Colour rowColour)
{
    const auto lane = automationLaneBounds (row);
    if (lane.isEmpty())
        return;

    // A tint rather than an opaque fill, so the bar lines painted under it
    // still show through: they are what the points snap near.
    g.setColour (juce::Colours::black.withAlpha (0.25f));
    g.fillRect (automationCurveBounds (row));
    g.setColour (juce::Colour (0xff2f2f36));
    g.drawHorizontalLine ((int) lane.getY(), 0.0f, (float) getWidth());

    const auto info = displayedParamFor (generator.getId());

    // The label cell and its selector are painted in paintRowLabels: they are
    // pinned, so the curve scrolling under them must be drawn first.

    // The curve, clipped to its own band so a point dragged to beat 0 does not
    // paint into the labels.
    const auto curveArea = automationCurveBounds (row);
    juce::Graphics::ScopedSaveState saved (g);
    g.reduceClipRegion (curveArea.toNearestInt());

    const auto curveColour = rowColour.brighter (0.2f);
    auto maybeLane = displayedLaneFor (generator);
    const auto points = maybeLane ? maybeLane->getPoints() : std::vector<model::AutomationPoint>();

    if (points.empty())
    {
        // Where the parameter sits until a point says otherwise, plus a hint:
        // an empty strip would not say it is editable.
        const auto y = valueToLaneY (info.defaultValue, info, curveArea);
        g.setColour (curveColour.withAlpha (0.25f));
        g.drawHorizontalLine ((int) y, curveArea.getX(), curveArea.getRight());

        g.setColour (juce::Colours::white.withAlpha (0.25f));
        g.setFont (uiFont (fonts::small));
        g.drawText (TRANS ("click to add a point"), curveArea.toNearestInt().reduced (8, 0),
                    juce::Justification::centredLeft);
        return;
    }

    // Straight segments -- the model's bend value is ignored for drawing this
    // pass -- flat to the edges beyond the first and last points, which is
    // also how the engine plays the curve.
    juce::Path path;
    path.startNewSubPath (curveArea.getX(),
                          valueToLaneY (points.front().getValue(), info, curveArea));

    for (const auto& point : points)
        path.lineTo (beatToX (point.getBeat()), valueToLaneY (point.getValue(), info, curveArea));

    path.lineTo (curveArea.getRight(), valueToLaneY (points.back().getValue(), info, curveArea));

    g.setColour (curveColour.withAlpha (0.9f));
    g.strokePath (path, juce::PathStrokeType (1.6f));

    for (const auto& point : points)
    {
        const auto x = beatToX (point.getBeat());
        const auto y = valueToLaneY (point.getValue(), info, curveArea);
        const bool dragging = dragAutoPoint.isValid() && dragAutoPoint == point.state;

        g.setColour (dragging ? juce::Colours::white : curveColour);
        g.fillEllipse (x - autoPointRadius, y - autoPointRadius,
                       autoPointRadius * 2.0f, autoPointRadius * 2.0f);
        g.setColour (juce::Colours::black.withAlpha (0.6f));
        g.drawEllipse (x - autoPointRadius, y - autoPointRadius,
                       autoPointRadius * 2.0f, autoPointRadius * 2.0f, 1.0f);
    }
}

void PlaylistComponent::paintRowLabels (juce::Graphics& g)
{
    // Painted after everything that scrolls and before the header band: the
    // label column is pinned to the visible left edge, so clips, ghosts and
    // the playhead all pass underneath it.
    const auto left = labelBandLeft();
    const int numRows = song.getNumGenerators();

    for (int row = 0; row < numRows; ++row)
    {
        auto generator = song.getGenerator (row);
        const auto y = rowY (row);
        const bool isSelectedRow = generator.getId() == selectedGeneratorId;

        g.setColour (isSelectedRow ? juce::Colour (0xff35353d) : juce::Colour (0xff2b2b30));
        g.fillRect (left, y + 1.0f, (float) labelWidth - 2.0f, (float) rowHeight - 1.0f);
        g.setColour (isSelectedRow ? juce::Colours::white : juce::Colour (0xffb8b8c0));
        g.setFont (uiFont (rowLabelTextHeight));
        // Trimmed on the right so a long name never runs under the disclosure.
        g.drawText (generator.getName(), (int) left + 8, (int) y + 3, labelWidth - 30, rowHeight - 20,
                    juce::Justification::centredLeft);

        for (const auto& [kind, box] : rowSwitches (row))
        {
            const bool on = kind == RowSwitch::mute ? generator.isMuted()
                          : kind == RowSwitch::solo ? generator.isSoloed()
                                                    : generator.isReferenceLevelMatched();
            const auto lit = kind == RowSwitch::mute ? juce::Colour (0xffd9a53a)
                           : kind == RowSwitch::solo ? (generator.isReference() ? juce::Colour (0xff5fc4b8) : juce::Colour (0xff62b866))
                                                     : juce::Colour (0xff8f8fd6);
            g.setColour (on ? lit : juce::Colour (0xff3a3a42));
            g.fillRoundedRectangle (box, 2.5f);
            g.setColour (on ? juce::Colour (0xff18181c) : juce::Colour (0xff9a9aa4));
            g.setFont (uiFont (10.0f).withStyle ("Bold"));
            g.drawText (kind == RowSwitch::mute ? "M" : kind == RowSwitch::solo ? "S" : "Match",
                        box, juce::Justification::centred);
        }

        // Disclosure for the row's automation lane: a chevron pointing right
        // when closed and down at the lane when open. The rack has no lanes.
        if (! rackMode)
        {
            const auto d = disclosureBounds (row).getCentre();
            juce::Path tri;

            if (isRowExpanded (row))
            {
                tri.startNewSubPath (d.x - 3.5f, d.y - 2.0f);
                tri.lineTo (d.x, d.y + 2.0f);
                tri.lineTo (d.x + 3.5f, d.y - 2.0f);
            }
            else
            {
                tri.startNewSubPath (d.x - 2.0f, d.y - 3.5f);
                tri.lineTo (d.x + 2.0f, d.y);
                tri.lineTo (d.x - 2.0f, d.y + 3.5f);
            }

            g.setColour (juce::Colour (0xff8a8a94));
            g.strokePath (tri, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved,
                                                     juce::PathStrokeType::rounded));
        }

        if (! isRowExpanded (row))
            continue;

        // The expanded row's lane label cell, holding the parameter selector;
        // opening it is the only gesture the cell offers.
        const auto lane = automationLaneBounds (row);

        g.setColour (juce::Colour (0xff26262c));
        g.fillRect (left, lane.getY() + 1.0f, (float) labelWidth - 2.0f, lane.getHeight() - 1.0f);

        const auto info = displayedParamFor (generator.getId());
        const auto selector = laneSelectorBounds (row);

        g.setColour (juce::Colour (0xff35353d));
        g.fillRoundedRectangle (selector, 3.0f);
        g.setColour (juce::Colour (0xffb8b8c0));
        g.setFont (uiFont (timelineTextHeight));
        g.drawText (info.label, selector.reduced (6.0f, 0.0f).withTrimmedRight (10.0f).toNearestInt(),
                    juce::Justification::centredLeft);

        juce::Path chevron;
        const auto c = juce::Point<float> (selector.getRight() - 9.0f, selector.getCentreY());
        chevron.startNewSubPath (c.x - 3.0f, c.y - 1.5f);
        chevron.lineTo (c.x, c.y + 2.0f);
        chevron.lineTo (c.x + 3.0f, c.y - 1.5f);
        g.setColour (juce::Colour (0xff9a9aa4));
        g.strokePath (chevron, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved,
                                                     juce::PathStrokeType::rounded));
    }

    paintRowDrag (g);
}

//==============================================================================
// Reordering rows

int PlaylistComponent::rowGapAt (float y) const
{
    // Above a row's middle is the gap over it. A row with its lane open is
    // taken whole, lane and all, so its middle is the middle of both.
    const int numRows = song.getNumGenerators();

    for (int row = 0; row < numRows; ++row)
        if (y < rowY (row) + (float) rowTotalHeight (row) * 0.5f)
            return row;

    return numRows;
}

void PlaylistComponent::beginRowDrag (const model::Generator& generator, juce::Point<float> position)
{
    dragMode = DragMode::row;
    rowDragGeneratorId = generator.getId();
    rowDragGap = -1;
    rowDragY = position.y;
}

void PlaylistComponent::dragRowTo (const juce::MouseEvent& e)
{
    // A few pixels of slack, so a click -- or the first half of a double
    // click, which opens the generator -- is never taken for a move.
    if (rowDragGap < 0 && std::abs (e.getDistanceFromDragStartY()) < 4)
        return;

    // Past the top or bottom of what is on screen, the rows scroll to follow,
    // a little further each time the pointer moves.
    if (auto* viewport = getViewport())
    {
        const auto view = viewport->getViewArea();
        const auto top = (float) (view.getY() + headerHeight());
        const auto bottom = (float) view.getBottom();
        constexpr float edge = 16.0f;
        int by = 0;

        if (e.position.y < top + edge)
            by = -(int) std::ceil ((top + edge - e.position.y) * 0.5f);
        else if (e.position.y > bottom - edge)
            by = (int) std::ceil ((e.position.y - (bottom - edge)) * 0.5f);

        if (by != 0)
            viewport->setViewPosition (view.getX(), std::max (0, view.getY() + by));
    }

    rowDragY = e.position.y;
    rowDragGap = rowGapAt (e.position.y);
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    repaint();
}

void PlaylistComponent::dropRow()
{
    const auto gap = rowDragGap;
    const auto id = rowDragGeneratorId;

    dragMode = DragMode::none;
    rowDragGeneratorId = {};
    rowDragGap = -1;
    repaint();

    if (gap < 0)
        return;

    for (int from = 0; from < song.getNumGenerators(); ++from)
    {
        const auto generator = song.getGenerator (from);

        if (generator.getId() != id)
            continue;

        // Its own transaction, so ⌘Z puts the row back in one step and the
        // move never joins whatever the press before it did.
        undoManager.beginNewTransaction();
        song.moveGenerator (generator, indexForGap (from, gap), &undoManager);
        return;
    }
}

void PlaylistComponent::paintRowDrag (juce::Graphics& g)
{
    if (dragMode != DragMode::row || rowDragGap < 0)
        return;

    const auto generator = song.findGenerator (rowDragGeneratorId);

    if (! generator)
        return;

    const auto left = labelBandLeft();
    const auto right = (float) getWidth();

    // Where it lands: a line across the whole row in the app's orange, over
    // the gap -- drawn even where dropping changes nothing, so the line never
    // jumps out from under the pointer.
    const auto lineY = juce::jlimit ((float) headerHeight(), (float) getHeight(), rowY (rowDragGap));
    g.setColour (juce::Colour (palette::accent));
    g.fillRect (left, lineY - 1.0f, right - left, 2.0f);

    // And what is being carried: its label, lifted, under the pointer.
    const auto label = juce::Rectangle<float> (left + 4.0f, rowDragY - (float) rowHeight * 0.5f,
                                               (float) labelWidth - 8.0f, (float) rowHeight - 4.0f);
    g.setColour (juce::Colour (0xff35353d).withAlpha (0.92f));
    g.fillRoundedRectangle (label, 4.0f);
    g.setColour (juce::Colour (palette::accent));
    g.drawRoundedRectangle (label, 4.0f, 1.0f);
    g.setColour (juce::Colours::white);
    g.setFont (uiFont (rowLabelTextHeight));
    g.drawText (generator->getName(), label.reduced (6.0f, 0.0f).toNearestInt(), juce::Justification::centredLeft);
}

std::vector<PlaylistComponent::Marker> PlaylistComponent::markers() const
{
    const auto lane = markerLaneBounds();
    const auto font = markerFont();
    std::vector<Marker> result;

    // A marker's left edge sits on its beat and its label runs to the right of
    // it, so the thing that marks the position is the edge the eye lines up
    // with the bar line under it.
    auto add = [&] (const juce::ValueTree& state, double beat, const juce::String& text)
    {
        const auto width = juce::GlyphArrangement::getStringWidth (font, text) + 10.0f;
        result.push_back ({ state, beat, text,
                            { beatToX (beat), lane.getY() + 2.0f, width, lane.getHeight() - 4.0f } });
    };

    for (const auto& change : song.getTempoChanges())
        add (change.state, change.getStartBeat(), formatBpm (change.getBpm()));

    for (const auto& change : song.getTimeSigChanges())
        add (change.state, change.getStartBeat(), formatTimeSig (change.getSignature()));

    return result;
}

std::optional<PlaylistComponent::Marker> PlaylistComponent::markerAt (juce::Point<float> position) const
{
    const auto all = markers();

    // In reverse, so whichever marker is drawn on top of an overlapping pair is
    // also the one that gets clicked.
    for (auto i = all.rbegin(); i != all.rend(); ++i)
        if (i->bounds.contains (position))
            return *i;

    return std::nullopt;
}

void PlaylistComponent::paintMarkerLane (juce::Graphics& g)
{
    const auto lane = markerLaneBounds();

    g.setColour (juce::Colour (0xff1e1e23));
    g.fillRect (lane);
    g.setColour (juce::Colour (0xff2f2f36));
    g.drawHorizontalLine ((int) lane.getBottom() - 1, 0.0f, (float) getWidth());

    // The label cell says what the lane is: nothing else here names it, and an
    // empty strip would otherwise read as padding.
    g.setFont (uiFont (fonts::small));
    g.setColour (juce::Colour (0xff6a6a74));
    g.drawText (TRANS ("TEMPO / SIG"), (int) labelBandLeft() + 8, (int) lane.getY(),
                labelWidth - 12, (int) lane.getHeight(),
                juce::Justification::centredLeft);

    // What the song opens with, dim and untouchable, so the lane says what it
    // holds in a song that never changes either. Dropped as soon as a change
    // of either kind sits on beat 0, which is where this would be drawn.
    if (! hasChangeAt (true, 0.0) && ! hasChangeAt (false, 0.0))
    {
        const auto opening = formatBpm (song.getTempo()) + " " + formatTimeSig (song.getTimeSigAt (0.0));

        g.setFont (markerFont());
        g.setColour (juce::Colour (0xff5c5c66));
        g.drawText (opening, (int) beatToX (0.0) + 4, (int) lane.getY(), 90, (int) lane.getHeight(),
                    juce::Justification::centredLeft);
    }

    for (const auto& marker : markers())
    {
        const auto colour = juce::Colour (marker.isTempo() ? tempoColour : timeSigColour);
        const bool dragging = dragMarker.isValid() && dragMarker == marker.state;

        g.setColour (colour.withAlpha (dragging ? 0.95f : 0.75f));
        g.fillRoundedRectangle (marker.bounds, 2.0f);

        // The tick is the marker's actual position; the block behind the label
        // only hangs off it.
        g.fillRect (marker.bounds.getX() - 1.0f, lane.getY(), 2.0f, lane.getHeight());

        g.setFont (markerFont());
        g.setColour (juce::Colours::black.withAlpha (0.85f));
        g.drawText (marker.text, marker.bounds.reduced (4.0f, 0.0f).toNearestInt(),
                    juce::Justification::centredLeft);
    }
}

void PlaylistComponent::paintRuler (juce::Graphics& g)
{
    const auto ruler = rulerBounds();
    g.setColour (juce::Colour (0xff17171b));
    g.fillRect (ruler);

    // The loop range, as a bar with a grab handle at each end. An empty range
    // means "loop the whole song", so there is nothing to draw for it -- and
    // the rack loops its patterns whatever the song's range says.
    if (song.hasLoopRange() && ! rackMode)
    {
        const auto x1 = beatToX (song.getLoopStart());
        const auto x2 = beatToX (song.getLoopEnd());

        g.setColour (juce::Colour (0xffe08a3c).withAlpha (0.5f));
        g.fillRect (x1, ruler.getY() + 1.0f, x2 - x1, 5.0f);
        g.setColour (juce::Colour (0xffe08a3c));
        for (auto x : { x1, x2 })
            g.fillRect (x - 1.0f, ruler.getY() + 1.0f, 2.0f, ruler.getHeight() - 2.0f);
    }

    // Bar numbers, thinned to whatever power-of-two step keeps the labels from
    // colliding at this zoom. Measured against the shortest bar in the song, so
    // the step that clears a 3/4 bar clears every other one too.
    const auto narrowestBarWidth = shortestBar() * pixelsPerBeat;
    int labelStep = 1;
    while ((double) labelStep * narrowestBarWidth < 46.0)
        labelStep *= 2;

    g.setFont (uiFont (timelineTextHeight));

    forEachBar (getContentLengthBeats(), [&] (int bar, double startBeat, double lengthBeats)
    {
        if (bar % labelStep != 0)
            return;

        const auto x = beatToX (startBeat);
        g.setColour (juce::Colour (0xff4a4a52));
        g.drawVerticalLine ((int) x, ruler.getY() + 6.0f, ruler.getBottom());
        g.setColour (juce::Colour (0xff9a9aa4));

        // Bars are 0-based in the model and 1-based on screen, like every
        // other DAW.
        g.drawText (juce::String (bar + 1), (int) x + 3, (int) ruler.getY(),
                    juce::roundToInt ((double) labelStep * lengthBeats * pixelsPerBeat), rulerHeight,
                    juce::Justification::centredLeft);
    });

    // Playhead marker, so the ruler shows where playback is even when the rows
    // are scrolled out of view.
    const auto playheadX = beatToX (playheadBeats);
    juce::Path marker;
    marker.addTriangle (playheadX - 4.0f, ruler.getBottom() - 6.0f,
                        playheadX + 4.0f, ruler.getBottom() - 6.0f,
                        playheadX, ruler.getBottom());
    g.setColour (juce::Colours::orangered);
    g.fillPath (marker);
}

void PlaylistComponent::paint (juce::Graphics& g)
{
    carve::perf::Scope perfProbe ("playlist.paint");

    // Taller than its rows only on a touch screen (see updateSize): below
    // them is empty window, not more song, so no grid runs into it.
    if (const auto bottom = contentHeight(); bottom < getHeight())
    {
        g.setColour (juce::Colour (0xff26262c));
        g.fillRect (0, bottom, getWidth(), getHeight() - bottom);
        g.reduceClipRegion (0, 0, getWidth(), bottom);
    }

    if (rackMode)
    {
        paintRack (g);
        return;
    }

    g.fillAll (juce::Colour (0xff232327));

    const auto lengthBeats = getContentLengthBeats();
    const int numRows = song.getNumGenerators();
    const auto gridTop = (float) headerHeight();

    // Vertical grid, thinned as we zoom out: beat lines only while a beat is
    // still a few pixels wide, then every 2nd / 4th / ... bar, so the lines
    // never close up into a solid block. Thinned against the shortest bar in
    // the song, for the same reason the ruler's labels are.
    const bool drawBeats = pixelsPerBeat >= 7.0;
    int barStep = 1;
    while ((double) barStep * shortestBar() * pixelsPerBeat < 9.0)
        barStep *= 2;

    forEachBar (lengthBeats, [&] (int bar, double barStart, double barLength)
    {
        if (bar % barStep == 0)
        {
            g.setColour (juce::Colour (0xff4a4a52));
            g.drawVerticalLine ((int) beatToX (barStart), gridTop, (float) getHeight());
        }

        if (drawBeats)
        {
            g.setColour (juce::Colour (0xff2c2c31));
            for (double beat = 1.0; beat < barLength - beatTolerance; beat += 1.0)
                g.drawVerticalLine ((int) beatToX (barStart + beat), gridTop, (float) getHeight());
        }
    });

    // Where the song changes tempo or meter, drawn the full height of the grid
    // so the change reads as applying to everything from there on rather than
    // being a note in the header band.
    for (const auto& marker : markers())
    {
        g.setColour (juce::Colour (marker.isTempo() ? tempoColour : timeSigColour).withAlpha (0.25f));
        g.drawVerticalLine ((int) beatToX (marker.beat), gridTop, (float) getHeight());
    }

    // The loop range washes over the whole grid, not just the ruler, so it
    // reads as "this is the part that plays".
    if (song.hasLoopRange())
    {
        const auto x1 = beatToX (song.getLoopStart());
        const auto x2 = beatToX (song.getLoopEnd());
        g.setColour (juce::Colour (0xffe08a3c).withAlpha (0.06f));
        g.fillRect (x1, gridTop, x2 - x1, (float) getHeight() - gridTop);
        g.setColour (juce::Colour (0xffe08a3c).withAlpha (0.3f));
        g.drawVerticalLine ((int) x1, gridTop, (float) getHeight());
        g.drawVerticalLine ((int) x2, gridTop, (float) getHeight());
    }

    // rows + clips
    for (int row = 0; row < numRows; ++row)
    {
        auto generator = song.getGenerator (row);
        const auto y = rowY (row);

        g.setColour (juce::Colour (0xff3a3a40));
        g.drawHorizontalLine ((int) y, 0.0f, (float) getWidth());

        // The label cell is painted in paintRowLabels, after everything that
        // scrolls: it is pinned, so scrolled clips pass under it.

        // clips
        const auto rowColour = juce::Colour::fromHSV (0.08f + 0.13f * (float) row, 0.55f, 0.75f, 1.0f);
        const bool silenced = isSilenced (generator);

        // A row that is not heard -- muted, or left out by another row's
        // solo -- keeps its clips' layout but washes them back towards the
        // grid, so what plays stands out. The selection outline is drawn
        // again over the wash: it still has to read.
        auto fadeIfSilenced = [&g, silenced] (juce::Rectangle<float> r, bool selected)
        {
            if (! silenced)
                return;

            g.setColour (juce::Colour (0xff232327).withAlpha (0.6f));
            g.fillRoundedRectangle (r, 3.0f);

            if (selected)
            {
                g.setColour (juce::Colours::white);
                g.drawRoundedRectangle (r, 3.0f, 1.6f);
            }
        };

        for (const auto& placement : placementsFor (generator))
        {
            const auto r = slotBounds (row, placement.start, placement.length);
            const bool selected = isSelected (placement.state);
            const bool controls = showsClipControls (placement.state, selected);

            // An audio placement is a waveform with a trim grip, not a named
            // block with a pattern chevron, so it is drawn on its own.
            if (placement.isAudio())
            {
                paintAudioClip (g, model::AudioClip (placement.state), r, rowColour, selected, controls);
                fadeIfSilenced (r, selected);
                continue;
            }

            if (placement.isVisual())
            {
                paintVisualClip (g, generator, model::VisualClip (placement.state), r, rowColour, selected,
                                 controls);
                fadeIfSilenced (r, selected);
                continue;
            }

            const model::PlaylistClip clip (placement.state);
            auto pattern = generator.findPattern (clip.getPatternId());
            if (! pattern)
                continue;

            const auto patternLength = pattern->getLengthBeats();
            const auto clipLength = placement.length;

            g.setColour (selected ? rowColour.brighter (0.4f) : rowColour);
            g.fillRoundedRectangle (r, 3.0f);
            g.setColour (selected ? juce::Colours::white : juce::Colours::black.withAlpha (0.5f));
            g.drawRoundedRectangle (r, 3.0f, selected ? 1.6f : 1.0f);

            // A clip longer than its pattern loops it, so mark where each
            // repeat starts: without this it reads as one long pattern.
            // Skipped when the repeats are too close together to tell apart.
            const auto repeatWidth = (float) (patternLength * pixelsPerBeat);

            if (patternLength > 0.0 && clipLength > patternLength + beatTolerance
                    && repeatWidth >= 4.0f)
            {
                g.setColour (juce::Colours::black.withAlpha (0.35f));
                for (auto x = r.getX() + repeatWidth; x < r.getRight() - 1.0f; x += repeatWidth)
                    g.fillRect (x, r.getY() + 2.0f, 1.0f, r.getHeight() - 4.0f);
            }

            // The grip that resizes the clip in bars, under the chevron so
            // the two never draw over each other.
            if (const auto grip = trimHandleBounds (r); controls && ! grip.isEmpty())
            {
                g.setColour (juce::Colours::black.withAlpha (0.3f));
                g.fillRect (grip.withTrimmedTop (r.getHeight() * 0.5f + 1.0f).reduced (1.0f, 3.0f));
            }

            const auto menuRect = controls ? patternMenuBounds (r) : juce::Rectangle<float>();

            g.setColour (juce::Colours::black.withAlpha (0.7f));
            g.setFont (uiFont (timelineTextHeight));
            g.drawText (pattern->getName(),
                        r.withTrimmedRight (menuRect.isEmpty() ? 0.0f : r.getRight() - menuRect.getX())
                         .reduced (4.0f, 0.0f).toNearestInt(),
                        juce::Justification::centredLeft);

            // Pattern chevron: click it to play a different pattern of this
            // generator from this clip.
            if (! menuRect.isEmpty())
            {
                g.setColour (juce::Colours::black.withAlpha (0.25f));
                g.fillRoundedRectangle (menuRect, 2.0f);

                juce::Path chevron;
                const auto c = menuRect.getCentre();
                chevron.startNewSubPath (c.x - 3.5f, c.y - 1.5f);
                chevron.lineTo (c.x, c.y + 2.0f);
                chevron.lineTo (c.x + 3.5f, c.y - 1.5f);
                g.setColour (juce::Colours::black.withAlpha (0.8f));
                g.strokePath (chevron, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved,
                                                             juce::PathStrokeType::rounded));
            }

            fadeIfSilenced (r, selected);
        }

        if (isRowExpanded (row))
            paintAutomationLane (g, row, generator, rowColour);
    }

    // ghost of the bar the paint tool would fill, so the tool's effect is
    // visible before committing to it
    // On a video track's row it is the flipbook it would make, labelled,
    // and while dragging, the stretch marked out so far.
    auto drawGhost = [&g] (juce::Rectangle<float> r, bool labelled)
    {
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        g.drawRoundedRectangle (r, 3.0f, 1.0f);

        if (labelled && r.getWidth() > 40.0f)
        {
            g.setColour (juce::Colours::white.withAlpha (0.7f));
            g.setFont (uiFont (timelineTextHeight));
            g.drawText (TRANS ("New Flipbook"), r.reduced (5.0f, 0.0f).toNearestInt(),
                        juce::Justification::centredLeft, true);
        }
    };

    if (dragMode == DragMode::flipbookRange && flipbookRow >= 0 && flipbookRow < numRows)
    {
        const auto [lo, hi] = flipbookRange (song.getGenerator (flipbookRow), flipbookAnchor,
                                             xToBeat (lastMousePosition.x));
        if (hi - lo > beatTolerance)
            drawGhost (slotBounds (flipbookRow, lo, hi - lo), true);
    }
    else if (tool == Tool::paint && mouseIsOver && dragMode == DragMode::none
            && hoverRow >= 0 && hoverRow < numRows)
    {
        auto generator = song.getGenerator (hoverRow);

        if (generator.isVisualSampler())
        {
            if (isRangeFree (generator, hoverStartBeats, fineStep()))
            {
                const auto [lo, hi] = flipbookRange (generator, hoverStartBeats, hoverStartBeats);
                drawGhost (slotBounds (hoverRow, lo, hi - lo), true);
            }
        }
        else if (const auto length = paintLengthForRow (generator))
            if (isRangeFree (generator, hoverStartBeats, *length))
                drawGhost (slotBounds (hoverRow, hoverStartBeats, *length), false);
    }

    // Where a file drag would land. An audio row takes the files outright;
    // anywhere else says so, because the drop makes a generator first.
    if (fileDropTarget)
    {
        const auto r = slotBounds (fileDropTarget->ghostRow, fileDropTarget->startBeats,
                                   barLengthAt (fileDropTarget->startBeats));

        g.setColour (juce::Colour (0xffe08a3c).withAlpha (0.20f));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (juce::Colour (0xffe08a3c));
        g.drawRoundedRectangle (r, 3.0f, 1.4f);

        if (fileDropTarget->row < 0)
        {
            g.setFont (uiFont (timelineTextHeight));
            g.drawText (fileDropTarget->pictures ? TRANS ("New visual track") : TRANS ("New audio track"),
                        r.reduced (4.0f, 0.0f).toNearestInt(), juce::Justification::centredLeft);
        }
    }

    // playhead
    g.setColour (juce::Colours::orangered);
    g.drawVerticalLine ((int) beatToX (playheadBeats), (float) headerHeight(), (float) getHeight());

    // Rubber band over the grid but under the header, so a band dragged up
    // into the ruler does not paint over it.
    if (dragMode == DragMode::rubberBand && ! rubberBand.isEmpty())
    {
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.fillRect (rubberBand);
        g.setColour (juce::Colours::white.withAlpha (0.5f));
        g.drawRect (rubberBand, 1.0f);
    }

    // While a pattern clip's edge is dragged, the length being set is the
    // pattern's, and every placement that follows it changes too -- possibly
    // far off screen. Each one in view is outlined, and a tag at the grabbed
    // edge says how many there are, so the drag cannot be mistaken for
    // trimming the one clip under the pointer (Cmd+drag does that).
    if (trimClip.isValid() && ! patternFollowers.empty())
        paintPatternLengthHint (g);

    // The value under the pointer while an automation point is dragged: the
    // readout is the only place the actual number shows, the curve itself is
    // only a shape.
    if (dragMode == DragMode::autoPoint && dragAutoPoint.isValid())
    {
        const model::AutomationPoint point (dragAutoPoint);
        const auto curveArea = automationCurveBounds (dragAutoRow);

        if (! curveArea.isEmpty())
        {
            const auto x = beatToX (point.getBeat());
            const auto y = valueToLaneY (point.getValue(), dragAutoInfo, curveArea);
            const auto text = dragAutoInfo.label + ": " + formatAutoValue (point.getValue());
            const auto textWidth = juce::GlyphArrangement::getStringWidth (
                                       juce::Font (uiFont (fonts::small)), text) + 10.0f;

            auto box = juce::Rectangle<float> (x + 8.0f, y - 24.0f, textWidth, 17.0f);

            // Keep it readable when the point sits at the very top or right.
            if (box.getRight() > (float) getWidth())
                box.setX (x - 8.0f - textWidth);
            if (box.getY() < curveArea.getY())
                box.setY (y + 8.0f);

            g.setColour (juce::Colours::black.withAlpha (0.8f));
            g.fillRoundedRectangle (box, 3.0f);
            g.setColour (juce::Colours::white);
            g.setFont (uiFont (fonts::small));
            g.drawText (text, box.toNearestInt(), juce::Justification::centred);
        }
    }

    // The pinned label column, over the scrolling grid but under the header.
    paintRowLabels (g);

    // Header band last and opaque: it is pinned to the visible area, so it
    // covers whatever grid has scrolled underneath it.
    const auto header = headerBounds();
    g.setColour (juce::Colour (0xff1b1b1f));
    g.fillRect (toolbarBounds());
    paintMarkerLane (g);
    paintRuler (g);
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine ((int) header.getBottom() - 1, 0.0f, (float) getWidth());
}

//==============================================================================
// Rack (Pattern mode)

std::optional<model::Pattern> PlaylistComponent::rackPatternFor (const model::Generator& generator) const
{
    if (const auto it = rackPatterns.find (generator.getId()); it != rackPatterns.end())
        return generator.findPattern (it->second);

    return std::nullopt;
}

juce::Rectangle<float> PlaylistComponent::rackBandBounds (int row) const
{
    return slotBounds (row, 0.0, rackLoopBeats);
}

juce::Rectangle<float> PlaylistComponent::rackPillBounds (int row, const juce::String& patternName) const
{
    const auto band = rackBandBounds (row);
    const auto textWidth = juce::GlyphArrangement::getStringWidth (juce::Font (uiFont (timelineTextHeight)), patternName);

    // At the visible head of the band rather than its true one, so it stays
    // in reach when the start of the loop is scrolled under the labels.
    const auto left = juce::jmax (band.getX(), labelBandRight()) + 4.0f;
    return { left, band.getY() + 4.0f, juce::jmin (textWidth + 26.0f, juce::jmax (0.0f, band.getRight() - left - 4.0f)), 17.0f };
}

void PlaylistComponent::paintRack (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff1f1f23));

    const int numRows = song.getNumGenerators();
    const auto gridTop = (float) headerHeight();
    const auto loopRight = beatToX (rackLoopBeats);

    // The loop's bars and beats, and nothing past its end: the rack is only
    // as long as what plays.
    g.setColour (juce::Colour (0xff232327));
    g.fillRect (beatToX (0.0), gridTop, loopRight - beatToX (0.0), (float) getHeight() - gridTop);

    forEachBar (rackLoopBeats, [&] (int, double barStart, double barLength)
    {
        g.setColour (juce::Colour (0xff4a4a52));
        g.drawVerticalLine ((int) beatToX (barStart), gridTop, (float) getHeight());

        if (pixelsPerBeat >= 7.0)
        {
            g.setColour (juce::Colour (0xff2c2c31));
            for (double beat = 1.0; beat < barLength - beatTolerance; beat += 1.0)
                g.drawVerticalLine ((int) beatToX (barStart + beat), gridTop, (float) getHeight());
        }
    });

    g.setColour (juce::Colour (0xff6a6a74));
    g.drawVerticalLine ((int) loopRight, gridTop, (float) getHeight());

    for (int row = 0; row < numRows; ++row)
    {
        auto generator = song.getGenerator (row);
        const auto y = rowY (row);

        g.setColour (juce::Colour (0xff3a3a40));
        g.drawHorizontalLine ((int) y, 0.0f, (float) getWidth());

        const auto band = rackBandBounds (row);
        const auto pattern = rackPatternFor (generator);
        const bool selectedRow = generator.getId() == selectedGeneratorId;

        // Nothing of this generator plays in this mode: say why, quietly.
        if (! pattern)
        {
            g.setColour (juce::Colour (0xff6e6e78));
            g.setFont (uiFont (timelineTextHeight));
            g.drawText (generator.isReference() ? TRANS ("Reference: solo it to hear it from its start")
                        : generator.isAudio() ? TRANS ("Audio track: plays in Song mode")
                        : generator.isVisualSampler() ? TRANS ("Pictures: show in Song mode") : TRANS ("No pattern"),
                        band.withLeft (juce::jmax (band.getX(), labelBandRight()) + 8.0f).toNearestInt(),
                        juce::Justification::centredLeft);
            continue;
        }

        const auto rowColour = juce::Colour::fromHSV (0.08f + 0.13f * (float) row, 0.55f, 0.75f, 1.0f)
                                   .withMultipliedSaturation (isSilenced (generator) ? 0.2f : 1.0f)
                                   .withMultipliedBrightness (isSilenced (generator) ? 0.6f : 1.0f);

        g.setColour (rowColour.withMultipliedAlpha (selectedRow ? 1.0f : 0.85f));
        g.fillRoundedRectangle (band, 3.0f);

        // The pattern's notes, in each repeat across the loop, pitch upwards
        // over the band: enough to tell a bassline from a beat at a glance.
        const auto notes = pattern->getNotes();
        const auto patternLength = pattern->getLengthBeats();

        if (! notes.empty() && patternLength > 0.0)
        {
            int lowest = 127, highest = 0;

            for (const auto& note : notes)
            {
                lowest = juce::jmin (lowest, note.getPitch());
                highest = juce::jmax (highest, note.getPitch());
            }

            // A floor on the span, so three notes a semitone apart do not
            // fill the band like a chord chart.
            const int span = juce::jmax (12, highest - lowest + 1);
            const auto noteArea = band.reduced (2.0f, 4.0f).withTrimmedTop (16.0f);
            const auto noteHeight = juce::jmax (1.5f, noteArea.getHeight() / (float) span);

            juce::Graphics::ScopedSaveState clip (g);
            g.reduceClipRegion (band.toNearestInt());
            g.setColour (juce::Colours::black.withAlpha (0.45f));

            for (double offset = 0.0; offset < rackLoopBeats - beatTolerance; offset += patternLength)
                for (const auto& note : notes)
                {
                    const auto start = offset + note.getStart();

                    if (start >= rackLoopBeats - beatTolerance)
                        continue;

                    const auto x = beatToX (start);
                    const auto w = juce::jmax (1.5f, (float) (juce::jmin (note.getLength(), rackLoopBeats - start) * pixelsPerBeat) - 1.0f);
                    const auto yNote = noteArea.getBottom() - (float) (note.getPitch() - lowest + 1) * noteArea.getHeight() / (float) span;
                    g.fillRect (x, yNote, w, noteHeight);
                }
        }

        // Where each repeat starts, as on a clip that loops its pattern.
        if (patternLength > 0.0 && patternLength < rackLoopBeats - beatTolerance)
        {
            g.setColour (juce::Colours::black.withAlpha (0.35f));

            for (double beat = patternLength; beat < rackLoopBeats - beatTolerance; beat += patternLength)
                g.fillRect (beatToX (beat), band.getY() + 2.0f, 1.0f, band.getHeight() - 4.0f);
        }

        g.setColour (selectedRow ? juce::Colours::white : juce::Colours::black.withAlpha (0.5f));
        g.drawRoundedRectangle (band, 3.0f, selectedRow ? 1.6f : 1.0f);

        // The pill: which pattern, and the way to another.
        const auto pill = rackPillBounds (row, pattern->getName());

        if (pill.getWidth() > 20.0f)
        {
            g.setColour (juce::Colours::black.withAlpha (0.3f));
            g.fillRoundedRectangle (pill, 3.0f);
            g.setColour (juce::Colours::white.withAlpha (0.92f));
            g.setFont (uiFont (timelineTextHeight));
            g.drawText (pattern->getName(), pill.reduced (6.0f, 0.0f).withTrimmedRight (12.0f).toNearestInt(),
                        juce::Justification::centredLeft);

            juce::Path chevron;
            const auto c = juce::Point<float> (pill.getRight() - 9.0f, pill.getCentreY());
            chevron.startNewSubPath (c.x - 3.0f, c.y - 1.5f);
            chevron.lineTo (c.x, c.y + 2.0f);
            chevron.lineTo (c.x + 3.0f, c.y - 1.5f);
            g.strokePath (chevron, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved,
                                                         juce::PathStrokeType::rounded));
        }
    }

    // The playhead goes round the loop.
    g.setColour (juce::Colours::orangered);
    g.drawVerticalLine ((int) beatToX (playheadBeats), gridTop, (float) getHeight());

    paintRowLabels (g);

    // The header: what this view is, the loop's ruler, and where input goes.
    const auto header = headerBounds();
    g.setColour (juce::Colour (0xff1b1b1f));
    g.fillRect (toolbarBounds());

    paintRuler (g);
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine ((int) header.getBottom() - 1, 0.0f, (float) getWidth());

    // No status line: the loop's length is in the transport's LOOP fields,
    // and which pattern takes input is the row outlined in white. The
    // toolbar has no room to say either again.
}

void PlaylistComponent::rackMouseDown (const juce::MouseEvent& e)
{
    // The ruler moves the playhead round the loop; nothing else in the header
    // is the rack's (the buttons take their own clicks).
    if (rulerBounds().contains (e.position))
    {
        if (onSeek && ! e.mods.isPopupMenu())
            onSeek (juce::jlimit (0.0, rackLoopBeats, nearestBar (xToBeat (e.position.x))));

        return;
    }

    if (headerBounds().contains (e.position))
        return;

    const int row = clipRowAt (e.position.y);

    // The touch bar follows a tap on a row's pattern, and any other tap puts
    // it away -- as a tap on empty space lets go of the Song mode's clips.
    if (rackBar != nullptr && ! e.mods.isPopupMenu())
    {
        rackBarGeneratorId = {};

        if (row >= 0 && row < song.getNumGenerators() && ! inLabelBand (e.position))
            rackBarGeneratorId = song.getGenerator (row).getId();

        updateRackBar();
    }

    if (row < 0 || row >= song.getNumGenerators())
        return;

    auto generator = song.getGenerator (row);

    if (inLabelBand (e.position) && ! e.mods.isPopupMenu())
        if (const auto kind = rowSwitchAt (row, e.position); kind != RowSwitch::none)
        {
            toggleRowSwitch (row, kind);
            return;
        }

    if (onSelectGenerator)
        onSelectGenerator (generator.getId());

    if (inLabelBand (e.position))
    {
        if (e.mods.isPopupMenu() && onGeneratorMenu)
        {
            const juce::Rectangle<int> label ((int) labelBandLeft(), (int) rowY (row), labelWidth, rowHeight);
            onGeneratorMenu (generator.getId(), localAreaToGlobal (label));
        }
        else
        {
            beginRowDrag (generator, e.position);
        }

        return;
    }

    // The pill, or a right click anywhere on the band: another pattern.
    if (auto pattern = rackPatternFor (generator))
    {
        const auto pill = rackPillBounds (row, pattern->getName());

        if (pill.contains (e.position) || e.mods.isPopupMenu())
            showRackPatternMenu (generator, pill);
    }
}

void PlaylistComponent::showRackPatternMenu (const model::Generator& generator, juce::Rectangle<float> pill)
{
    const auto patterns = generator.getPatterns();
    const auto current = rackPatternFor (generator);

    if (patterns.empty())
        return;

    juce::PopupMenu menu;

    for (int i = 0; i < (int) patterns.size(); ++i)
        menu.addItem (i + 1, patterns[(size_t) i].getName(), true,
                      current && patterns[(size_t) i].getId() == current->getId());

    juce::Component::SafePointer<PlaylistComponent> safeThis (this);
    const auto generatorId = generator.getId();

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                                  .withTargetScreenArea (localAreaToGlobal (pill.toNearestInt())),
                        [safeThis, generatorId, patterns] (int result)
    {
        if (safeThis == nullptr || result <= 0 || result > (int) patterns.size())
            return;

        // Choosing a generator's pattern is choosing what it plays here.
        if (safeThis->onSelectPattern)
            safeThis->onSelectPattern (generatorId, patterns[(size_t) (result - 1)].getId());
    });
}

//==============================================================================
// Editing

juce::ValueTree PlaylistComponent::paintClip (int row, double beat)
{
    auto generator = song.getGenerator (row);

    // A video track's row is marked out for a flipbook instead (see
    // flipbookRange); nothing is painted on it.
    if (generator.isVisualSampler())
        return {};

    auto pattern = patternForRow (generator);
    if (! pattern || pattern->getLengthBeats() <= 0.0)
        return {};

    const auto start = snapToBar (beat);

    // Never stack. This is also what keeps a paint drag cheap: once a slot is
    // filled the test fails, so sweeping back and forth writes nothing.
    if (! isRangeFree (generator, start, pattern->getLengthBeats()))
        return {};

    return song.getPlaylist().addClip (generator, *pattern, start, &undoManager).state;
}

bool PlaylistComponent::eraseClip (int row, double beat)
{
    auto generator = song.getGenerator (row);
    auto placement = placementAt (generator, beat);
    if (! placement)
        return false;

    removePlacement (placement->state);
    return true;
}

void PlaylistComponent::removePlacement (const juce::ValueTree& state)
{
    song.getPlaylist().removeItem (model::PlaylistItem (state), &undoManager);
}

void PlaylistComponent::setPlacementStart (const juce::ValueTree& state, double startBeats)
{
    model::PlaylistItem (state).setStart (startBeats, &undoManager);
}

juce::ValueTree PlaylistComponent::copyPlacement (const juce::ValueTree& state, double startBeats)
{
    auto generator = song.findGenerator (state[model::ids::generatorId].toString());
    if (! generator)
        return {};

    auto playlist = song.getPlaylist();

    if (state.hasType (model::ids::AUDIOCLIP))
    {
        // The same slice of the same file: length and offset are the whole of
        // what an audio placement says beyond where it sits.
        const model::AudioClip source (state);
        auto copy = playlist.addAudioClip (*generator, source.getFile(), startBeats,
                                           source.getLengthSeconds(), &undoManager);

        if (source.getOffsetSeconds() > 0.0)
            copy.setOffsetSeconds (source.getOffsetSeconds(), &undoManager);

        return copy.state;
    }

    if (state.hasType (model::ids::VISUALCLIP))
    {
        // The whole node -- picture, look, length -- at its new place.
        auto copy = state.createCopy();
        copy.setProperty (model::ids::id, juce::Uuid().toString(), nullptr);
        copy.setProperty (model::ids::start, model::VisualClip::clampStart (startBeats), nullptr);
        playlist.state.appendChild (copy, &undoManager);
        return copy;
    }

    const model::PlaylistClip clip (state);
    auto pattern = generator->findPattern (clip.getPatternId());
    if (! pattern)
        return {};

    // A copy has to play the same thing for the same time, so it is placed
    // with everything the original said about itself rather than adjusted
    // into shape afterwards.
    return playlist.addClip (*generator, *pattern, startBeats,
                             model::ClipPlacement::of (clip), &undoManager).state;
}

void PlaylistComponent::trimSelectionTo (double targetEnd)
{
    if (! trimClip.isValid())
        return;

    // The pointer sets the length of the clip it grabbed; the rest of the
    // selection takes the same length, not the same edge, so a trim does not
    // line every clip's end up on one beat. The same rule as resizing notes.
    const auto grabbedStart = (double) trimClip[model::ids::start];
    const auto length = std::max (0.0, targetEnd - grabbedStart);

    if (std::abs (grabbedStart + length - trimLastEnd) < beatTolerance)
        return;   // still inside the beat we last wrote: no model write, no resync

    trimLastEnd = grabbedStart + length;

    // Every write calls back into refresh(), which rewrites selectedClips, so
    // work from our own copy for the whole gesture.
    const auto targets = trimTargets;

    for (const auto& state : targets)
    {
        if (state.hasType (model::ids::VISUALCLIP))
        {
            model::VisualClip clip (state);
            auto generator = song.findGenerator (clip.getGeneratorId());

            if (generator && length > 0.0
                    && isRangeFree (*generator, clip.getStart(), length, false, state)
                    && std::abs (clip.getLength() - length) > beatTolerance)
                clip.setLength (length, &undoManager);

            continue;
        }

        if (state.hasType (model::ids::CLIP))
        {
            model::PlaylistClip clip (state);
            auto generator = song.findGenerator (clip.getGeneratorId());

            if (! generator || length <= 0.0
                    || ! isRangeFree (*generator, clip.getStart(), length, false, state))
                continue;

            const auto current = placementFor (state);

            if (! current || std::abs (current->length - length) > beatTolerance)
                clip.setLength (length, &undoManager);

            continue;
        }

        model::AudioClip clip (state);
        auto generator = song.findGenerator (clip.getGeneratorId());

        // Growing a clip over its neighbour would hide it, so refuse rather
        // than overlap -- the same rule painting follows. Per clip: the one
        // that has room grows even when another in the selection has none.
        if (! generator || ! isRangeFree (*generator, clip.getStart(), length, false, state))
            continue;

        // The grid trims in beats but the clip is measured in seconds, so
        // convert through the tempo the clip actually plays through.
        const auto seconds = song.secondsFromBeats (clip.getStart() + length)
                                 - song.secondsFromBeats (clip.getStart());

        if (std::abs (seconds - clip.getLengthSeconds()) > 1.0e-9)
            clip.setLengthSeconds (seconds, &undoManager);
    }
}

std::vector<juce::ValueTree> PlaylistComponent::patternLengthFollowers (const model::Generator& generator,
                                                                         const model::Pattern& pattern) const
{
    const auto generatorId = generator.getId();
    const auto patternId = pattern.getId();
    const auto patternLength = pattern.getLengthBeats();
    std::vector<juce::ValueTree> result;

    for (const auto& child : song.getPlaylist().state)
    {
        if (! child.hasType (model::ids::CLIP))
            continue;

        const model::PlaylistClip clip (child);

        if (clip.getGeneratorId() != generatorId || clip.getPatternId() != patternId)
            continue;

        if (! clip.hasOwnLength()
                || std::abs (clip.getLength (patternLength) - patternLength) < beatTolerance)
            result.push_back (child);
    }

    return result;
}

void PlaylistComponent::paintPatternLengthHint (juce::Graphics& g) const
{
    const model::PlaylistClip grabbed (trimClip);
    const auto generatorId = grabbed.getGeneratorId();
    int row = -1;

    for (int i = 0; i < song.getNumGenerators(); ++i)
        if (song.getGenerator (i).getId() == generatorId)
            row = i;

    if (row < 0)
        return;

    const auto accent = juce::Colour (0xffffd27a);
    g.setColour (accent.withAlpha (0.9f));

    for (const auto& state : patternFollowers)
        if (state != trimClip)
            if (auto placement = placementFor (state))
                g.drawRoundedRectangle (slotBounds (row, placement->start, placement->length).reduced (0.5f),
                                        3.0f, 1.5f);

    const auto count = (int) patternFollowers.size();
    const auto text = count > 1 ? TRANS ("Pattern length - affects <n> placements").replace ("<n>", juce::String (count))
                                : TRANS ("Pattern length");

    auto placement = placementFor (trimClip);

    if (! placement)
        return;

    const auto clipBounds = slotBounds (row, placement->start, placement->length);
    const auto font = juce::Font (uiFont (fonts::small, juce::Font::bold));
    const auto width = juce::GlyphArrangement::getStringWidth (font, text) + 12.0f;
    auto box = juce::Rectangle<float> (clipBounds.getRight() + 6.0f, clipBounds.getY() - 20.0f, width, 18.0f);

    // Inside the view: to the left of the edge near the right, below the clip
    // on the top row.
    auto visible = getLocalBounds().toFloat();

    if (auto* viewport = getViewport())
        visible = viewport->getViewArea().toFloat();

    if (box.getRight() > visible.getRight())
        box.setX (clipBounds.getRight() - 6.0f - width);
    if (box.getY() < headerBounds().getBottom())
        box.setY (clipBounds.getBottom() + 2.0f);

    g.setColour (juce::Colours::black.withAlpha (0.8f));
    g.fillRoundedRectangle (box, 3.0f);
    g.setColour (accent);
    g.setFont (font);
    g.drawText (text, box, juce::Justification::centred, false);
}

bool PlaylistComponent::resizePattern (const model::Generator& generator, model::Pattern pattern,
                                       double lengthBeats, const std::vector<juce::ValueTree>& followers)
{
    if (lengthBeats <= 0.0)
        return false;

    // Check every follower before writing any, so a refused length leaves the
    // song exactly as it was rather than half-resized.
    for (const auto& state : followers)
        if (! isRangeFree (generator, model::PlaylistClip (state).getStart(), lengthBeats, false, state))
            return false;

    // Every write calls back into refresh(), so work from our own copy.
    const auto targets = followers;

    if (std::abs (pattern.getLengthBeats() - lengthBeats) > beatTolerance)
        pattern.setLengthBeats (lengthBeats, &undoManager);

    // A follower that had the old length written into it would otherwise keep
    // it; handing the length back to the pattern is what makes it follow.
    for (const auto& state : targets)
    {
        model::PlaylistClip clip (state);

        if (clip.hasOwnLength())
            clip.clearLength (&undoManager);
    }

    return true;
}

void PlaylistComponent::dragPatternLengthTo (double targetEnd)
{
    if (! trimClip.isValid())
        return;

    const model::PlaylistClip grabbed (trimClip);
    const auto length = targetEnd - grabbed.getStart();

    if (std::abs (grabbed.getStart() + length - trimLastEnd) < beatTolerance)
        return;   // same bar as last time: no write, no resync

    auto generator = song.findGenerator (grabbed.getGeneratorId());
    if (! generator)
        return;

    auto pattern = generator->findPattern (grabbed.getPatternId());
    if (! pattern)
        return;

    // The grabbed clip follows whatever length it had: dragging its edge is
    // saying "this is how long the pattern is", so it ends where it was let go.
    auto followers = patternFollowers;
    if (std::find (followers.begin(), followers.end(), trimClip) == followers.end())
        followers.push_back (trimClip);

    if (resizePattern (*generator, *pattern, length, followers))
        trimLastEnd = grabbed.getStart() + length;
}

void PlaylistComponent::dragSelectionTo (double targetStart, const juce::ModifierKeys& mods)
{
    if (selectedClips.empty() || selectedClips.size() != dragOriginStarts.size()
            || std::abs (targetStart - dragLastStart) < beatTolerance)
        return;   // nothing to write: a drag inside the same bar must not resync the Edit

    // Every model write calls back into refresh(), which rewrites
    // selectedClips, so hold our own copy for the duration.
    const auto clips = selectedClips;

    // Never let the leftmost clip run off the front of the song.
    const auto minOrigin = *std::min_element (dragOriginStarts.begin(), dragOriginStarts.end());
    const auto delta = std::max (targetStart - dragAnchorOriginStart, -minOrigin);

    // A duplicate drag whose copies are still to be put down has to keep the
    // origin slots clear for them: see syncDragDuplicate.
    const bool keepOriginFree = selection::isDuplicateModifier (mods) && originCopies.empty();

    // All-or-nothing: if any clip would land on top of an unselected one, the
    // whole gesture stays where it is rather than half-moving the selection.
    for (size_t i = 0; i < clips.size(); ++i)
    {
        auto placement = placementFor (clips[i]);
        auto generator = song.findGenerator (clips[i][model::ids::generatorId].toString());

        if (! placement || ! generator)
            return;

        const auto start = dragOriginStarts[i] + delta;

        if (! isRangeFree (*generator, start, placement->length, true))
            return;

        if (! keepOriginFree)
            continue;

        for (size_t j = 0; j < clips.size(); ++j)
        {
            auto origin = placementFor (clips[j]);

            if (! origin || clips[j][model::ids::generatorId] != clips[i][model::ids::generatorId])
                continue;

            if (start < dragOriginStarts[j] + origin->length - beatTolerance
                    && dragOriginStarts[j] < start + placement->length - beatTolerance)
                return;
        }
    }

    for (size_t i = 0; i < clips.size(); ++i)
        setPlacementStart (clips[i], dragOriginStarts[i] + delta);

    dragLastStart = dragAnchorOriginStart + delta;

    // The move may just have cleared the origin the copies are waiting for.
    syncDragDuplicate (mods);
}

void PlaylistComponent::syncDragDuplicate (const juce::ModifierKeys& mods)
{
    if (dragMode != DragMode::move || selectedClips.size() != dragOriginStarts.size())
        return;

    const bool wantCopies = selection::isDuplicateModifier (mods);

    if (wantCopies && originCopies.empty())
    {
        // Copies go where the drag began, not where the clips are now, so the
        // originals appear to have stayed put and the dragged ones to be new.
        // Clips never stack, so this waits until every origin slot is clear --
        // of the moved selection above all, which is still sitting in them
        // until the drag has carried it a full length away.
        const auto clips = selectedClips;

        for (size_t i = 0; i < clips.size(); ++i)
        {
            auto placement = placementFor (clips[i]);
            auto generator = song.findGenerator (clips[i][model::ids::generatorId].toString());

            if (! placement || ! generator
                    || ! isRangeFree (*generator, dragOriginStarts[i], placement->length))
                return;
        }

        for (size_t i = 0; i < clips.size(); ++i)
            if (auto copy = copyPlacement (clips[i], dragOriginStarts[i]); copy.isValid())
                originCopies.push_back (copy);
    }
    else if (! wantCopies && ! originCopies.empty())
    {
        // Let go of the key before the mouse: back to a plain move.
        for (const auto& state : originCopies)
            removePlacement (state);

        originCopies.clear();
    }
}

void PlaylistComponent::duplicateSelection()
{
    if (selectedClips.empty())
        return;

    // Adding clips calls back into refresh(), which rewrites selectedClips, so
    // hold our own copy for the duration.
    const auto clips = selectedClips;

    // Offset by the span of the selection, rounded up to a bar, so repeated ⌘D
    // lays down a chain of copies rather than piling them up.
    double spanStart = std::numeric_limits<double>::max(), spanEnd = 0.0;
    for (const auto& state : clips)
    {
        if (auto placement = placementFor (state))
        {
            spanStart = std::min (spanStart, placement->start);
            spanEnd = std::max (spanEnd, placement->getEnd());
        }
    }
    if (spanEnd <= spanStart)
        return;

    // A whole number of bars, and at least one, measured from the bar the
    // selection starts in -- so the copies land on the grid however the meter
    // changes across them.
    const auto from = snapToBar (spanStart);
    auto to = nextBarAfter (from);

    while (to < spanEnd - beatTolerance)
        to = nextBarAfter (to);

    // Pictures alone chain end to end: a cut is repeated right after itself,
    // not at the next bar.
    const bool allPictures = std::all_of (clips.begin(), clips.end(),
                                          [] (const juce::ValueTree& s) { return s.hasType (model::ids::VISUALCLIP); });
    const auto offset = allPictures ? spanEnd - spanStart : to - from;

    undoManager.beginNewTransaction();

    std::vector<juce::ValueTree> copies;

    for (const auto& state : clips)
    {
        auto placement = placementFor (state);
        auto generator = song.findGenerator (state[model::ids::generatorId].toString());

        if (! placement || ! generator)
            continue;

        const auto start = placement->start + offset;

        if (! isRangeFree (*generator, start, placement->length))
            continue;

        if (auto copy = copyPlacement (state, start); copy.isValid())
            copies.push_back (copy);
    }

    // Select the copies so ⌘D again continues the chain.
    if (! copies.empty())
    {
        selectedClips = std::move (copies);
        selectionChanged();
    }
}

void PlaylistComponent::deleteSelection()
{
    if (selectedClips.empty())
        return;

    // Each removal calls back into refresh(), which drops the clip from
    // selectedClips, so iterate a copy rather than the live vector.
    const auto clips = selectedClips;

    undoManager.beginNewTransaction();
    for (const auto& state : clips)
        removePlacement (state);

    clearSelection();
}

//==============================================================================
// Clipboard

juce::ValueTree PlaylistComponent::makeClipboardPayload() const
{
    // Everything is measured from the earliest clip in the selection, so the
    // payload holds the shape of the group and nothing about where it was.
    double anchor = std::numeric_limits<double>::max();

    for (const auto& state : selectedClips)
        if (auto placement = placementFor (state))
            anchor = std::min (anchor, placement->start);

    if (juce::exactlyEqual (anchor, std::numeric_limits<double>::max()))
        return {};

    juce::ValueTree payload (clipboardType);
    payload.setProperty (clipboardVersion, clipboardFormatVersion, nullptr);

    for (const auto& state : selectedClips)
    {
        auto placement = placementFor (state);
        auto generator = song.findGenerator (state[model::ids::generatorId].toString());

        if (! placement || ! generator)
            continue;

        // A copy of the node itself rather than a hand-written list of
        // properties: a CLIP that grows another one later travels without
        // anyone having to remember this.
        auto entry = state.createCopy();
        entry.setProperty (model::ids::start, placement->start - anchor, nullptr);

        // An audio placement's id names *this* placement -- EditSync matches a
        // live wave clip by it -- so a copy must not carry it. Pasting mints a
        // fresh one.
        entry.removeProperty (model::ids::id, nullptr);

        // The relative path is worked out against whichever .carve the song is
        // saved to, so it means nothing outside the document it came from; the
        // absolute one in `file` is what a paste resolves.
        entry.removeProperty (model::ids::relPath, nullptr);

        entry.setProperty (clipboardGeneratorName, generator->getName(), nullptr);

        if (entry.hasType (model::ids::CLIP))
            if (auto pattern = generator->findPattern (model::PlaylistClip (state).getPatternId()))
                entry.setProperty (clipboardPatternName, pattern->getName(), nullptr);

        payload.appendChild (entry, nullptr);
    }

    return payload.getNumChildren() > 0 ? payload : juce::ValueTree();
}

juce::ValueTree PlaylistComponent::readClipboardPayload()
{
    const auto text = appclipboard::getText();

    // Anything at all can be on the clipboard, so every step here has to be
    // able to say "not ours" rather than assume: no XML, the wrong root, or a
    // version written by something newer all read as nothing.
    if (! text.trimStart().startsWith ("<"))
        return {};

    auto xml = juce::parseXML (text);

    if (xml == nullptr || ! xml->hasTagName (clipboardType.toString()))
        return {};

    auto payload = juce::ValueTree::fromXml (*xml);

    if (! payload.isValid() || (int) payload.getProperty (clipboardVersion, 0) != clipboardFormatVersion)
        return {};

    return payload;
}

double PlaylistComponent::pasteTargetBeat() const
{
    // The pointer when there is one over a row -- pasting where you are
    // looking is what every grid does -- and the playhead otherwise, which is
    // what a paste driven from the keyboard alone can only mean.
    if (mouseIsOver && hoverRow >= 0)
        return hoverStartBeats;

    return snapToBar (playheadBeats);
}

std::optional<model::Generator> PlaylistComponent::generatorForClipboardEntry (const juce::ValueTree& entry) const
{
    if (auto generator = song.findGenerator (entry[model::ids::generatorId].toString()))
        return generator;

    // Only reached by a paste into a different document, where the ids are all
    // someone else's. A name is the one thing the user would recognise, so it
    // is what the fallback matches on -- and if nothing matches, the clip is
    // dropped rather than guessed at.
    const auto name = entry[clipboardGeneratorName].toString();

    if (name.isNotEmpty())
        for (const auto& generator : song.getGenerators())
            if (generator.getName() == name)
                return generator;

    return std::nullopt;
}

// Clips copied from one row and pasted with the pointer over another go to
// that row -- but only audio clips onto an audio track and pictures onto a
// visual sampler, the same rows a dropped file of each may land on. Each of
// those is a file and a place, and means the same on any such row.
//
// A pattern clip never moves row: it plays a Pattern, and a Pattern belongs
// to its Generator, so putting it on another row would mean making a copy of
// the Pattern there -- a new Pattern each paste, which is not what a paste
// looks like it does. The piano roll's copy and paste, and the pattern
// menu's Copy to generator, are where notes cross generators. Nor does a
// group copied from several rows: there is no one row to move it to.
std::optional<model::Generator> PlaylistComponent::rowForPastedMedia (const juce::ValueTree& payload) const
{
    if (! mouseIsOver || hoverRow < 0 || hoverRow >= song.getNumGenerators() || payload.getNumChildren() == 0)
        return std::nullopt;

    const auto aimed = song.getGenerator (hoverRow);
    const auto first = payload.getChild (0);
    const auto fromId = first[model::ids::generatorId].toString();

    for (const auto& entry : payload)
        if (entry.getType() != first.getType() || entry[model::ids::generatorId].toString() != fromId)
            return std::nullopt;

    if (aimed.getId() == fromId)
        return std::nullopt;

    if ((first.hasType (model::ids::AUDIOCLIP) && aimed.isAudio())
         || (first.hasType (model::ids::VISUALCLIP) && aimed.isVisualSampler()))
        return aimed;

    return std::nullopt;
}

void PlaylistComponent::copySelection()
{
    if (auto payload = makeClipboardPayload(); payload.isValid())
        appclipboard::copyText (payload.toXmlString());
}

void PlaylistComponent::cutSelection()
{
    if (selectedClips.empty())
        return;

    copySelection();
    deleteSelection();   // one transaction of its own, so undo puts the clips back
}

void PlaylistComponent::pasteClips()
{
    const auto payload = readClipboardPayload();

    if (! payload.isValid())
    {
        if (onNothingToPaste)
            onNothingToPaste();

        return;
    }

    const auto target = pasteTargetBeat();
    const auto otherRow = rowForPastedMedia (payload);

    undoManager.beginNewTransaction();

    auto playlist = song.getPlaylist();
    std::vector<juce::ValueTree> pasted;

    for (const auto& entry : payload)
    {
        auto generator = otherRow ? otherRow : generatorForClipboardEntry (entry);

        if (! generator)
            continue;

        const auto start = std::max (0.0, target + (double) entry[model::ids::start]);

        if (entry.hasType (model::ids::VISUALCLIP))
        {
            const model::VisualClip source (entry);

            if (! generator->isVisualSampler() || ! isRangeFree (*generator, start, source.getLength()))
                continue;

            // The clipboard copy is the node itself, so look and all come
            // with it; it only needs a fresh id, its row and its place.
            auto copy = entry.createCopy();
            copy.removeProperty (clipboardGeneratorName, nullptr);
            copy.setProperty (model::ids::id, juce::Uuid().toString(), nullptr);
            copy.setProperty (model::ids::generatorId, generator->getId(), nullptr);
            copy.setProperty (model::ids::start, start, nullptr);
            playlist.state.appendChild (copy, &undoManager);
            pasted.push_back (copy);
            continue;
        }

        if (entry.hasType (model::ids::AUDIOCLIP))
        {
            const model::AudioClip source (entry);
            const auto file = source.getFile();

            if (! file.existsAsFile())
                continue;   // the copy was made somewhere this song cannot reach

            // Seconds are what an audio placement is measured in, but the grid
            // it must not overlap on is in beats, so the length is converted
            // at the beat it would actually land on.
            const auto length = song.beatsFromSeconds (song.secondsFromBeats (start)
                                                           + source.getLengthSeconds()) - start;

            // Never stack: the same rule painting, dragging and duplicating
            // all follow, so a paste onto an occupied bar drops that clip
            // rather than burying what is already there.
            if (! isRangeFree (*generator, start, length))
                continue;

            auto copy = playlist.addAudioClip (*generator, file, start,
                                               source.getLengthSeconds(), &undoManager);

            if (source.getOffsetSeconds() > 0.0)
                copy.setOffsetSeconds (source.getOffsetSeconds(), &undoManager);

            pasted.push_back (copy.state);
            continue;
        }

        const model::PlaylistClip source (entry);
        auto pattern = generator->findPattern (source.getPatternId());

        // Same fallback as the generator's, and for the same reason: a paste
        // into another document knows the pattern only by what it was called.
        if (! pattern)
            if (const auto name = entry[clipboardPatternName].toString(); name.isNotEmpty())
                for (const auto& candidate : generator->getPatterns())
                    if (candidate.getName() == name)
                    {
                        pattern = candidate;
                        break;
                    }

        if (! pattern)
            continue;

        const auto length = source.getLength (pattern->getLengthBeats());

        if (! isRangeFree (*generator, start, length))
            continue;

        // Only what the original stated outright is carried over, which keeps
        // a pasted clip's XML identical to the one it was copied from.
        auto copy = playlist.addClip (*generator, *pattern, start,
                                      model::ClipPlacement::of (source), &undoManager);

        pasted.push_back (copy.state);
    }

    // Select what landed: it is what the user will want to move, and it makes
    // clear which of the copied clips actually fitted.
    if (! pasted.empty())
    {
        selectedClips = std::move (pasted);
        selectionChanged();
    }
}

void PlaylistComponent::showPatternMenu (const model::PlaylistClip& clip,
                                         juce::Rectangle<float> buttonBounds)
{
    auto generator = song.findGenerator (clip.getGeneratorId());
    if (! generator || generator->getNumPatterns() == 0)
        return;

    // Only this generator's own patterns are offered: a clip plays its
    // generator's track, so anything else would have nowhere to sound.
    const auto patterns = generator->getPatterns();
    const auto currentId = clip.getPatternId();

    // New and Clone are ids of their own above the patterns', so one callback
    // can tell "the third pattern" from them.
    enum { newPatternId = 1000, clonePatternId, patternFromClipId, clipFromPatternId,
           bounceToSlicerId, bounceToFileId };

    juce::PopupMenu menu;
    for (int i = 0; i < (int) patterns.size(); ++i)
        menu.addItem (i + 1, patterns[(size_t) i].getName(), true,
                      patterns[(size_t) i].getId() == currentId);

    // Making a pattern from here, rather than only picking one that exists:
    // the timeline is where you can see the gap a new pattern should fill.
    menu.addSeparator();
    menu.addItem (newPatternId, TRANS ("New"));
    menu.addItem (clonePatternId, TRANS ("Clone"));

    // The two directions between a clip's own length and its pattern's. Only
    // a clip that has drifted from its pattern has anything to offer.
    if (auto current = generator->findPattern (currentId))
    {
        const auto patternLength = current->getLengthBeats();
        const bool differs = clip.hasOwnLength()
                                 && std::abs (clip.getLength (patternLength) - patternLength) > beatTolerance;

        menu.addSeparator();
        menu.addItem (patternFromClipId, TRANS ("Set Pattern Length to This Clip"), differs);
        menu.addItem (clipFromPatternId, TRANS ("Fit Clip to Pattern Length"), differs);

        // A visual sampler's clip makes no sound to bounce.
        if (onBounceClip && generator->makesSound())
        {
            // Headed by the bars it covers, so what goes into the file is
            // never a guess.
            const auto start = clip.getStart();
            const auto end = start + clip.getLength (patternLength);
            const auto firstBar = song.toBarsAndBeats (start).bar + 1;
            const auto lastBar = song.toBarsAndBeats (juce::jmax (start, end - beatTolerance)).bar + 1;

            juce::PopupMenu bounceMenu;
            bounceMenu.addSectionHeader (firstBar == lastBar ? TRANS ("Bar <n>").replace ("<n>", juce::String (firstBar))
                                                             : TRANS ("Bars <first>-<last>").replace ("<first>", juce::String (firstBar))
                                                                                             .replace ("<last>", juce::String (lastBar)));
            bounceMenu.addItem (bounceToSlicerId, TRANS ("To New Slicer"));
            bounceMenu.addItem (bounceToFileId, TRANS ("To File"));

            menu.addSeparator();
            menu.addSubMenu (TRANS ("Bounce Clip"), bounceMenu);
        }
    }

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (buttonBounds.toNearestInt()));

    // The menu is asynchronous, so nothing captured here may be dereferenced
    // without checking that we - and the clip - are still around.
    juce::Component::SafePointer<PlaylistComponent> safeThis (this);
    const auto clipState = clip.state;

    showMenuForThisPlatform (menu, options, [safeThis, clipState, patterns] (int result)
    {
        if (safeThis == nullptr || result <= 0)
            return;

        if (result == newPatternId || result == clonePatternId)
        {
            safeThis->makePatternForClip (clipState, result == clonePatternId);
            return;
        }

        if (result == bounceToSlicerId || result == bounceToFileId)
        {
            if (clipState.isAChildOf (safeThis->song.getPlaylist().state) && safeThis->onBounceClip)
                safeThis->onBounceClip (model::PlaylistClip (clipState), result == bounceToSlicerId);

            return;
        }

        if (result == patternFromClipId || result == clipFromPatternId)
        {
            if (! clipState.isAChildOf (safeThis->song.getPlaylist().state))
                return;

            model::PlaylistClip target (clipState);
            auto owner = safeThis->song.findGenerator (target.getGeneratorId());
            auto pattern = owner ? owner->findPattern (target.getPatternId()) : std::nullopt;

            if (! owner || ! pattern)
                return;

            safeThis->undoManager.beginNewTransaction();

            if (result == patternFromClipId)
            {
                auto followers = safeThis->patternLengthFollowers (*owner, *pattern);
                followers.push_back (clipState);
                safeThis->resizePattern (*owner, *pattern,
                                         target.getLength (pattern->getLengthBeats()), followers);
            }
            else if (safeThis->isRangeFree (*owner, target.getStart(),
                                            pattern->getLengthBeats(), false, clipState))
            {
                target.clearLength (&safeThis->undoManager);
            }

            return;
        }

        if (result > (int) patterns.size())
            return;

        model::PlaylistClip target (clipState);
        if (! clipState.isAChildOf (safeThis->song.getPlaylist().state))
            return;

        auto owner = safeThis->song.findGenerator (target.getGeneratorId());
        if (! owner)
            return;

        // Re-look the pattern up rather than trusting the copy the menu was
        // built from: it may have been renamed, resized or deleted since.
        auto chosen = owner->findPattern (patterns[(size_t) (result - 1)].getId());
        if (! chosen || chosen->getId() == target.getPatternId())
            return;

        // A longer pattern still has to fit; refuse rather than overlap. A clip
        // with its own length keeps it, so only then does the pattern's matter.
        if (! safeThis->isRangeFree (*owner, target.getStart(),
                                     target.getLength (chosen->getLengthBeats()),
                                     false, clipState))
            return;

        safeThis->undoManager.beginNewTransaction();
        target.setPatternId (chosen->getId(), &safeThis->undoManager);

        // Remember it: the next clip painted on this row is the row's selected
        // pattern, and having just said which one this clip plays is as clear
        // a statement of that as picking it in the generator's own picker.
        if (safeThis->onSelectPattern)
            safeThis->onSelectPattern (owner->getId(), chosen->getId());
    });
}

void PlaylistComponent::makePatternForClip (juce::ValueTree clipState, bool clone)
{
    // Asynchronous menu: the clip may have been deleted or the song replaced
    // since it was built.
    if (! clipState.isAChildOf (song.getPlaylist().state))
        return;

    model::PlaylistClip target (clipState);
    auto owner = song.findGenerator (target.getGeneratorId());

    if (! owner)
        return;

    const auto current = owner->findPattern (target.getPatternId());

    if (! current)
        return;   // nothing to clone, and nothing to take a length from

    undoManager.beginNewTransaction();

    // A new pattern opens at the length of the one the clip plays now rather
    // than at a bar: the clip then keeps exactly the footprint it has, so this
    // can never be refused for overlapping its neighbour the way picking a
    // longer pattern from the list above can. A clone has that length already.
    auto made = clone ? owner->duplicatePattern (*current, &undoManager)
                      : owner->createPattern (&undoManager, current->getLengthBeats());

    target.setPatternId (made.getId(), &undoManager);

    // An empty pattern with no way to see it is a dead end, so open the roll on
    // it -- the same window a double click on the clip opens. Cloning is the
    // middle of "make one, clone it, vary it", which wants it just as much.
    if (onEditPattern)
        onEditPattern (owner->getId(), made.getId());
}

void PlaylistComponent::dragLoopTo (double beat)
{
    // Loop edges land on the nearest bar, not the one before, so the range
    // follows the pointer in both directions.
    const auto snapped = nearestBar (beat);
    const auto start = std::min (loopAnchorBeats, snapped);
    const auto end = std::max (loopAnchorBeats, snapped);

    if (end - start < beatTolerance)
        return;   // still in the bar the drag started in: no range yet

    loopDragMoved = true;

    if (song.hasLoopRange()
            && std::abs (start - song.getLoopStart()) < beatTolerance
            && std::abs (end - song.getLoopEnd()) < beatTolerance)
        return;

    song.setLoopRange (start, end, &undoManager);
}

//==============================================================================
// The tempo lane
//
// A tempo change may sit on any beat -- a fill that speeds up does not care
// where the bar line is -- but a time signature change may only sit on a bar
// line, because a bar that changes meter part way through is not a bar. Bar
// alignment is this view's rule and lives here; one change per beat is the
// model's, and the two add paths below simply let it hold.

// Whether a change of this kind owns this beat, not counting `ignore` -- the
// marker being dragged, which is allowed to sit where it already is.
//
// Asked of the model, which is where "one change per beat" is enforced: the
// two add methods refuse to make a second, setStartBeat refuses to drag one
// onto another, and a song loaded with a pair has one dropped. So there is at
// most one to find, and the only reason not to count it is `ignore`.
bool PlaylistComponent::hasChangeAt (bool tempo, double beat, const juce::ValueTree& ignore) const
{
    if (tempo)
        if (auto change = song.findTempoChangeAt (beat))
            return change->state != ignore;

    if (! tempo)
        if (auto change = song.findTimeSigChangeAt (beat))
            return change->state != ignore;

    return false;
}

// Both of these are one line past the snapping, because addTempoChange and
// addTimeSigChange clamp the beat and refuse a second change on one that is
// taken -- so a request on an occupied beat writes nothing and the change
// already there is still the one to edit. A transaction opened over a write
// that does not happen is not one the user can undo, so it costs nothing.
void PlaylistComponent::addTempoChangeAt (double beat, double bpm)
{
    undoManager.beginNewTransaction();
    song.addTempoChange (beat, bpm, &undoManager);
}

void PlaylistComponent::addTimeSigChangeAt (double beat, model::TimeSignature signature)
{
    // The bar line is this view's rule, and the only part of the position the
    // model has no opinion about.
    undoManager.beginNewTransaction();
    song.addTimeSigChange (nearestBar (std::max (0.0, beat)), signature, &undoManager);
}

void PlaylistComponent::removeMarker (const juce::ValueTree& state)
{
    undoManager.beginNewTransaction();

    if (state.hasType (model::ids::TEMPO))
        song.removeTempoChange (model::TempoChange (state), &undoManager);
    else
        song.removeTimeSigChange (model::TimeSigChange (state), &undoManager);
}

void PlaylistComponent::dragMarkerTo (double beat)
{
    if (! dragMarker.isValid())
        return;

    const bool tempo = dragMarker.hasType (model::ids::TEMPO);

    // A tempo change lands on the nearest beat, the same coarseness an audio
    // trim uses: fine enough to put one anywhere the grid means anything, and
    // coarse enough that a drag writes once per beat rather than once per
    // pixel. A time signature change lands on the nearest bar line of the song
    // as it would be without this change in it -- the bars it defines itself
    // travel with it, so measuring against those would let it end up between
    // the bar lines everything else is drawn on.
    const auto target = tempo ? std::max (0.0, std::round (beat))
                              : nearestBar (std::max (0.0, beat), dragMarker);

    // hasChangeAt as well as setStartBeat's own refusal, because this is what
    // stops markerLastBeat from advancing past a beat the drag never reached.
    if (std::abs (target - markerLastBeat) < model::sameBeatTolerance
         || hasChangeAt (tempo, target, dragMarker))
        return;   // nothing to write, or another change already owns that beat

    markerLastBeat = target;

    // Held by value: the write calls back into refresh() synchronously.
    const auto state = dragMarker;

    if (tempo)
        model::TempoChange (state).setStartBeat (target, &undoManager);
    else
        model::TimeSigChange (state).setStartBeat (target, &undoManager);
}

void PlaylistComponent::editTempoValue (juce::ValueTree existing, double beatForNew)
{
    const auto beat = existing.isValid() ? model::TempoChange (existing).getStartBeat() : beatForNew;
    const auto current = existing.isValid() ? model::TempoChange (existing).getBpm()
                                            : song.getTempoAt (beat);
    const auto bars = song.toBarsAndBeats (beat);

    auto* window = new juce::AlertWindow (TRANS ("Tempo change"),
                                          TRANS ("Tempo in BPM from bar <n>").replace ("<n>", juce::String (bars.bar + 1)),
                                          juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor ("bpm", formatBpm (current), "BPM");
    window->addButton (TRANS ("OK"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    window->addButton (TRANS ("Cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    keepAboveOtherWindows (*window);

    // The dialog is asynchronous, so nothing captured here may be dereferenced
    // without checking that we - and the change - are still around. The window
    // itself outlives the callback: it is deleted after the callbacks run.
    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    window->enterModalState (true, juce::ModalCallbackFunction::create (
        [safeThis, window, existing, beat] (int result)
        {
            if (safeThis == nullptr || result == 0)
                return;

            const auto bpm = window->getTextEditorContents ("bpm").getDoubleValue();

            if (bpm <= 0.0)
                return;   // not a number, or nonsense: leave the song alone

            if (existing.isValid())
            {
                // It may have been dragged, undone or deleted while the dialog
                // was up, so a change that has left the song writes nothing
                // rather than being resurrected.
                if (existing.isAChildOf (safeThis->song.state))
                {
                    safeThis->undoManager.beginNewTransaction();
                    model::TempoChange (existing).setBpm (bpm, &safeThis->undoManager);
                }

                return;
            }

            safeThis->addTempoChangeAt (beat, bpm);
        }), true);
}

void PlaylistComponent::chooseTimeSigValue (juce::ValueTree existing, double beatForNew,
                                            juce::Rectangle<float> targetArea)
{
    const auto beat = existing.isValid() ? model::TimeSigChange (existing).getStartBeat() : beatForNew;
    const auto current = existing.isValid() ? model::TimeSigChange (existing).getSignature()
                                            : song.getTimeSigAt (beat);

    juce::PopupMenu menu;
    for (int i = 0; i < (int) std::size (commonTimeSignatures); ++i)
        menu.addItem (i + 1, formatTimeSig (commonTimeSignatures[i]), true,
                      commonTimeSignatures[i] == current);

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (targetArea.toNearestInt()));

    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    menu.showMenuAsync (options, [safeThis, existing, beat] (int result)
    {
        if (safeThis == nullptr || result <= 0 || result > (int) std::size (commonTimeSignatures))
            return;

        const auto chosen = commonTimeSignatures[result - 1];

        if (! existing.isValid())
        {
            safeThis->addTimeSigChangeAt (beat, chosen);
            return;
        }

        if (! existing.isAChildOf (safeThis->song.state))
            return;

        safeThis->undoManager.beginNewTransaction();
        model::TimeSigChange (existing).setSignature (chosen, &safeThis->undoManager);
    });
}

void PlaylistComponent::showMarkerMenu (const Marker& marker)
{
    juce::PopupMenu menu;
    menu.addItem (1, marker.isTempo() ? TRANS ("Edit tempo...") : TRANS ("Change signature..."));
    menu.addItem (2, TRANS ("Remove"));

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (marker.bounds.toNearestInt()));

    juce::Component::SafePointer<PlaylistComponent> safeThis (this);
    const auto state = marker.state;
    const auto bounds = marker.bounds;

    menu.showMenuAsync (options, [safeThis, state, bounds] (int result)
    {
        if (safeThis == nullptr || result <= 0 || ! state.isAChildOf (safeThis->song.state))
            return;

        if (result == 2)
        {
            safeThis->removeMarker (state);
            return;
        }

        if (state.hasType (model::ids::TEMPO))
            safeThis->editTempoValue (state, 0.0);
        else
            safeThis->chooseTimeSigValue (state, 0.0, bounds);
    });
}

void PlaylistComponent::showLaneMenu (double beat, juce::Point<float> position)
{
    // The two kinds land differently, so the beats are worked out here and the
    // menu says which bar each one would go on.
    const auto tempoBeat = std::max (0.0, std::round (beat));
    const auto sigBeat = nearestBar (std::max (0.0, beat));

    juce::PopupMenu signatures;
    for (int i = 0; i < (int) std::size (commonTimeSignatures); ++i)
        signatures.addItem (10 + i, formatTimeSig (commonTimeSignatures[i]));

    juce::PopupMenu menu;
    menu.addItem (1, TRANS ("Add tempo change at bar <n>...").replace ("<n>", juce::String (song.toBarsAndBeats (tempoBeat).bar + 1)));
    menu.addSubMenu (TRANS ("Add time signature at bar <n>").replace ("<n>", juce::String (song.toBarsAndBeats (sigBeat).bar + 1)),
                     signatures);

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (juce::Rectangle<int> ((int) position.x,
                                                                                             (int) position.y,
                                                                                             1, 1)));

    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    showMenuForThisPlatform (menu, options, [safeThis, tempoBeat, sigBeat] (int result)
    {
        if (safeThis == nullptr || result <= 0)
            return;

        if (result == 1)
        {
            safeThis->editTempoValue ({}, tempoBeat);
            return;
        }

        const auto index = result - 10;

        if (index >= 0 && index < (int) std::size (commonTimeSignatures))
            safeThis->addTimeSigChangeAt (sigBeat, commonTimeSignatures[index]);
    });
}

//==============================================================================
// Automation lanes
//
// One lane per expanded generator row, showing one parameter's curve at a
// time; the selector in the lane's label cell switches which. Points are the
// model's own values against the parameter's own range -- the lane maps
// linearly between the two and never has to know what the number means.

bool PlaylistComponent::isGeneratorExpanded (const juce::String& generatorId) const
{
    return std::find (expandedGenerators.begin(), expandedGenerators.end(), generatorId)
               != expandedGenerators.end();
}

bool PlaylistComponent::isRowExpanded (int row) const
{
    // Automation is the song's; the rack has no timeline to draw it against.
    return ! rackMode && row >= 0 && row < song.getNumGenerators()
               && isGeneratorExpanded (song.getGenerator (row).getId());
}

void PlaylistComponent::toggleRowExpanded (int row)
{
    if (row < 0 || row >= song.getNumGenerators())
        return;

    const auto id = song.getGenerator (row).getId();

    if (isGeneratorExpanded (id))
        std::erase (expandedGenerators, id);
    else
        expandedGenerators.push_back (id);

    // Pure UI state, like the selection: expanding a lane must not dirty the
    // document or touch the undo history.
    updateSize();
    repaint();
}

std::vector<std::pair<PlaylistComponent::RowSwitch, juce::Rectangle<float>>> PlaylistComponent::rowSwitches (int row) const
{
    if (row < 0 || row >= song.getNumGenerators())
        return {};

    const auto top = rowY (row) + (float) rowHeight - 17.0f;
    juce::Rectangle<float> box (labelBandLeft() + 8.0f, top, 18.0f, 13.0f);

    if (song.getGenerator (row).isReference())
        return { { RowSwitch::solo, box }, { RowSwitch::match, box.translated (22.0f, 0.0f).withWidth (38.0f) } };

    return { { RowSwitch::mute, box }, { RowSwitch::solo, box.translated (22.0f, 0.0f) } };
}

PlaylistComponent::RowSwitch PlaylistComponent::rowSwitchAt (int row, juce::Point<float> p) const
{
    for (const auto& [kind, box] : rowSwitches (row))
        if (box.expanded (2.0f).contains (p))
            return kind;

    return RowSwitch::none;
}

void PlaylistComponent::toggleRowSwitch (int row, RowSwitch kind)
{
    auto generator = song.getGenerator (row);
    undoManager.beginNewTransaction();

    if (kind == RowSwitch::mute)
        generator.setMuted (! generator.isMuted(), &undoManager);
    else if (kind == RowSwitch::solo)
        generator.setSoloed (! generator.isSoloed());   // not an edit: see Generator::setSoloed
    else if (kind == RowSwitch::match)
        generator.setReferenceLevelMatched (! generator.isReferenceLevelMatched(), &undoManager);

    repaint();
}

juce::Rectangle<float> PlaylistComponent::disclosureBounds (int row) const
{
    // The right end of the row's label cell, where the pattern chevron sits on
    // a clip: the same corner meaning "there is more here" in both places.
    return { labelBandRight() - 20.0f, rowY (row) + (float) rowHeight * 0.5f - 7.0f,
             14.0f, 14.0f };
}

juce::Rectangle<float> PlaylistComponent::automationLaneBounds (int row) const
{
    if (! isRowExpanded (row))
        return {};

    return { 0.0f, rowY (row) + (float) rowHeight, (float) getWidth(), (float) automationLaneHeight };
}

juce::Rectangle<float> PlaylistComponent::automationCurveBounds (int row) const
{
    return automationLaneBounds (row).withTrimmedLeft (labelBandRight());
}

juce::Rectangle<float> PlaylistComponent::laneSelectorBounds (int row) const
{
    const auto lane = automationLaneBounds (row);
    if (lane.isEmpty())
        return {};

    return { labelBandLeft() + 6.0f, lane.getCentreY() - 9.0f, (float) labelWidth - 14.0f, 18.0f };
}

std::vector<PlaylistComponent::AutomatableParamInfo> PlaylistComponent::automatableParamsFor (const juce::String& generatorId) const
{
    if (getAutomatableParams)
        if (auto params = getAutomatableParams (generatorId); ! params.empty())
            return params;

    // No host wired up, or nothing live to describe: volume and pan exist on
    // every track no matter what it hosts. Volume is the fader position, which
    // is why its default is 0.65 rather than a dB figure.
    return { { model::AutomationLane::volumeTarget, {}, "Volume", 0.0f, 1.0f, 0.65f },
             { model::AutomationLane::panTarget, {}, "Pan", -1.0f, 1.0f, 0.0f } };
}

PlaylistComponent::AutomatableParamInfo PlaylistComponent::displayedParamFor (const juce::String& generatorId) const
{
    const auto params = automatableParamsFor (generatorId);

    if (const auto choice = laneParamChoices.find (generatorId); choice != laneParamChoices.end())
        for (const auto& info : params)
            if (info.target == choice->second.first && info.param == choice->second.second)
                return info;

    // No choice yet, or the chosen parameter's plugin has gone: the first
    // offered parameter, which the fallback list makes volume.
    return params.front();
}

std::optional<model::AutomationLane> PlaylistComponent::displayedLaneFor (const model::Generator& generator) const
{
    const auto info = displayedParamFor (generator.getId());
    return generator.findAutomationLane (info.target, info.param);
}

float PlaylistComponent::valueToLaneY (float value, const AutomatableParamInfo& info,
                                       juce::Rectangle<float> curveArea) const
{
    const auto range = std::max (1.0e-6f, info.maxValue - info.minValue);
    const auto proportion = juce::jlimit (0.0f, 1.0f, (value - info.minValue) / range);
    const auto top = curveArea.getY() + autoLaneValuePad;
    const auto bottom = curveArea.getBottom() - autoLaneValuePad;
    return bottom - proportion * (bottom - top);
}

float PlaylistComponent::laneYToValue (float y, const AutomatableParamInfo& info,
                                       juce::Rectangle<float> curveArea) const
{
    const auto top = curveArea.getY() + autoLaneValuePad;
    const auto bottom = curveArea.getBottom() - autoLaneValuePad;
    const auto proportion = juce::jlimit (0.0f, 1.0f, (bottom - y) / std::max (1.0f, bottom - top));
    return info.minValue + proportion * (info.maxValue - info.minValue);
}

std::optional<model::AutomationPoint> PlaylistComponent::autoPointAt (int row,
                                                                     juce::Point<float> position) const
{
    if (row < 0 || row >= song.getNumGenerators())
        return std::nullopt;

    auto generator = song.getGenerator (row);
    auto lane = displayedLaneFor (generator);
    if (! lane)
        return std::nullopt;

    const auto info = displayedParamFor (generator.getId());
    const auto curveArea = automationCurveBounds (row);
    const auto points = lane->getPoints();

    // In reverse, so of two points drawn on top of each other the one drawn
    // last is also the one that gets grabbed -- same rule as clips and markers.
    for (auto i = points.rbegin(); i != points.rend(); ++i)
    {
        const juce::Point<float> centre (beatToX (i->getBeat()),
                                         valueToLaneY (i->getValue(), info, curveArea));
        if (centre.getDistanceFrom (position) <= autoPointHitRadius)
            return *i;
    }

    return std::nullopt;
}

bool PlaylistComponent::isNearCurveSegment (int row, juce::Point<float> position) const
{
    if (row < 0 || row >= song.getNumGenerators())
        return false;

    auto generator = song.getGenerator (row);
    auto lane = displayedLaneFor (generator);
    if (! lane || lane->getNumPoints() == 0)
        return false;

    const auto info = displayedParamFor (generator.getId());
    const auto curveArea = automationCurveBounds (row);
    const auto value = curveValueAtBeat (lane->getPoints(), xToBeat (position.x));

    return std::abs (valueToLaneY (value, info, curveArea) - position.y) <= autoSegmentHitDistance;
}

void PlaylistComponent::showLaneParamMenu (int row)
{
    if (row < 0 || row >= song.getNumGenerators())
        return;

    auto generator = song.getGenerator (row);
    const auto generatorId = generator.getId();
    const auto params = automatableParamsFor (generatorId);
    const auto current = displayedParamFor (generatorId);

    juce::PopupMenu menu;
    for (int i = 0; i < (int) params.size(); ++i)
    {
        const auto& info = params[(size_t) i];

        // A star on whatever already has points, so the parameters with
        // automation on them can be found without flipping through the list.
        auto lane = generator.findAutomationLane (info.target, info.param);
        const bool automated = lane && lane->getNumPoints() > 0;

        menu.addItem (i + 1, info.label + (automated ? " *" : ""), true,
                      info.target == current.target && info.param == current.param);
    }

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (laneSelectorBounds (row).toNearestInt()));

    // The menu is asynchronous, so nothing captured here may be dereferenced
    // without checking that we are still around.
    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    menu.showMenuAsync (options, [safeThis, generatorId, params] (int result)
    {
        if (safeThis == nullptr || result <= 0 || result > (int) params.size())
            return;

        const auto& chosen = params[(size_t) (result - 1)];

        // The choice is UI state: the AUTOCURVE itself is only made once a
        // point lands on it, so browsing parameters leaves the song alone.
        safeThis->laneParamChoices[generatorId] = { chosen.target, chosen.param };
        safeThis->repaint();
    });
}

void PlaylistComponent::dragAutoPointTo (juce::Point<float> position, const juce::ModifierKeys& mods)
{
    if (! dragAutoPoint.isValid())
        return;

    const auto curveArea = automationCurveBounds (dragAutoRow);
    if (curveArea.isEmpty())
        return;

    // Beats land on the fine grid the clips use -- a beat, or half or a
    // quarter of one as the zoom allows -- so a filter sweep can open on the
    // last sixteenth before a drop; Alt frees it entirely. A drag still writes
    // only when the beat changes, and point writes take EditSync's cheap path
    // anyway. The value is never snapped; the mapping clamps it to the
    // parameter's range instead.
    const auto beat = nearestFree (xToBeat (position.x), mods);
    const auto value = laneYToValue (position.y, dragAutoInfo, curveArea);

    model::AutomationPoint point (dragAutoPoint);

    if (std::abs (beat - autoPointLastBeat) > beatTolerance)
    {
        point.setBeat (beat, &undoManager);
        autoPointLastBeat = beat;
    }

    const auto valueTolerance = 1.0e-4f * std::abs (dragAutoInfo.maxValue - dragAutoInfo.minValue);

    if (std::abs (value - autoPointLastValue) > valueTolerance)
    {
        point.setValue (value, &undoManager);
        autoPointLastValue = value;
    }
}

void PlaylistComponent::updateRubberBand (juce::Point<float> position)
{
    rubberBand = juce::Rectangle<float> (rubberBandAnchor, position);

    // Selection is UI state, so recomputing it from scratch on every move is
    // free: no model write, no resync.
    auto newSelection = rubberBandBaseSelection;

    for (int row = 0; row < song.getNumGenerators(); ++row)
    {
        for (const auto& placement : placementsFor (song.getGenerator (row)))
        {
            if (! slotBounds (row, placement.start, placement.length).intersects (rubberBand))
                continue;

            if (std::find (newSelection.begin(), newSelection.end(), placement.state) == newSelection.end())
                newSelection.push_back (placement.state);
        }
    }

    selectedClips = std::move (newSelection);
    selectionChanged();
    repaint();   // the band itself moved even when the selection did not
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
            && disclosureBounds (overRow).contains (position))
        return juce::MouseCursor::PointingHandCursor;   // toggles the lane

    if (inLabelBand (position) || headerBounds().contains (position))
        return juce::MouseCursor::NormalCursor;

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
        setMouseCursor (juce::MouseCursor::NormalCursor);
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
    hoverLaneRow = -1;
    updateShortcutHelp();
    repaint();
}

void PlaylistComponent::modifierKeysChanged (const juce::ModifierKeys& mods)
{
    // So that holding Ctrl (a right click, on the Mac) shows the erase cursor
    // without moving the mouse.
    if (mouseIsOver)
        setMouseCursor (cursorFor (lastMousePosition, mods));

    // A move in progress becomes a copy the moment the key goes down, not on
    // the next mouse movement -- the copies should appear under a still hand.
    if (dragMode == DragMode::move)
        syncDragDuplicate (mods);

    // Alt, ⌘ and ⇧ all change the next drag, so the help bar has to follow
    // the key. This is called for every modifier; the entries only change for
    // the ones that matter, and updateShortcutHelp stays quiet for the rest.
    updateShortcutHelp();
}

void PlaylistComponent::mouseDown (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseDown (e, getViewport(), [this, &e] { cancelGesture (e); }))
        return;

    // Its own transaction even where the press goes on to change nothing, so
    // that taking the gesture back can never reach the one before it.
    if (isTouchUi)
        undoManager.beginNewTransaction();

    mouseIsOver = true;
    lastMousePosition = e.position;
    grabKeyboardFocus();   // ⌘D and the tool keys are ours once the grid is clicked

    dragMode = DragMode::none;
    pendingToggleClip = {};

    if (rackMode)
    {
        rackMouseDown (e);
        return;
    }

    if (markerLaneBounds().contains (e.position))
    {
        const auto marker = markerAt (e.position);

        if (e.mods.isPopupMenu())
        {
            if (marker)
                showMarkerMenu (*marker);
            else
                showLaneMenu (xToBeat (e.position.x), e.position);

            return;
        }

        // A press on empty lane does nothing: adding is a double click or the
        // menu, so a stray click here cannot litter the song with changes.
        if (marker)
        {
            dragMode = DragMode::marker;
            dragMarker = marker->state;
            markerGrabOffsetBeats = xToBeat (e.position.x) - marker->beat;
            markerLastBeat = marker->beat;
            undoManager.beginNewTransaction();
            repaint();
        }

        return;
    }

    if (rulerBounds().contains (e.position))
    {
        // A right click clears the loop range; the plain click that used to is
        // the seek gesture now.
        if (e.mods.isRightButtonDown())
        {
            if (song.hasLoopRange())
            {
                undoManager.beginNewTransaction();
                song.clearLoopRange (&undoManager);
            }
            return;
        }

        // Drag the ruler to set the loop range. Grabbing within a few pixels of
        // an existing edge drags that edge (the other one becomes the anchor);
        // anywhere else starts a fresh range from that bar. A click that never
        // leaves its bar moves the transport there instead - see mouseUp.
        rulerPressBeats = nearestBar (xToBeat (e.position.x));
        loopAnchorBeats = rulerPressBeats;
        loopDragMoved = false;

        if (song.hasLoopRange())
        {
            constexpr float grabPixels = 5.0f;
            if (std::abs (e.position.x - beatToX (song.getLoopStart())) <= grabPixels)
                loopAnchorBeats = song.getLoopEnd();
            else if (std::abs (e.position.x - beatToX (song.getLoopEnd())) <= grabPixels)
                loopAnchorBeats = song.getLoopStart();
        }

        dragMode = DragMode::loopRange;
        undoManager.beginNewTransaction();
        return;
    }

    if (headerBounds().contains (e.position))
        return;   // header band; the tool buttons handle their own clicks

    // The disclosure and the automation lane both sit inside what used to be
    // plain row space, so they get first claim on the press.
    if (const int pressRow = rowAt (e.position.y);
        pressRow >= 0 && pressRow < song.getNumGenerators()
            && disclosureBounds (pressRow).contains (e.position))
    {
        toggleRowExpanded (pressRow);
        return;
    }

    if (const int laneRow = laneRowAt (e.position.y); laneRow >= 0)
    {
        auto generator = song.getGenerator (laneRow);

        if (laneSelectorBounds (laneRow).contains (e.position))
        {
            showLaneParamMenu (laneRow);
            return;
        }

        if (inLabelBand (e.position))
            return;   // the rest of the lane's label cell does nothing

        const auto info = displayedParamFor (generator.getId());
        const auto curveArea = automationCurveBounds (laneRow);
        auto point = autoPointAt (laneRow, e.position);

        // A right click deletes, the same gesture that erases clips. The
        // empty AUTOCURVE is left behind on the last point: undo of the delete
        // should put the point back, not have to resurrect the lane too.
        if (selection::isEraseGesture (e.mods))
        {
            if (point)
                if (auto lane = displayedLaneFor (generator))
                {
                    undoManager.beginNewTransaction();
                    lane->removePoint (*point, &undoManager);
                }

            return;
        }

        // On the line itself a single click deliberately does nothing -- a
        // double click inserts exactly on it (see mouseDoubleClick). Anywhere
        // else it adds a point where it was aimed and picks it straight up, so
        // add and place are one gesture and one undo.
        if (! point && isNearCurveSegment (laneRow, e.position))
            return;

        undoManager.beginNewTransaction();

        if (! point)
        {
            const auto beat = nearestFree (xToBeat (e.position.x), e.mods);
            const auto value = laneYToValue (e.position.y, info, curveArea);

            // The first point is what materialises the lane in the model.
            auto lane = displayedLaneFor (generator);
            if (! lane)
                lane = generator.addAutomationLane (info.target, info.param, &undoManager);

            point = lane->addPoint (beat, value, &undoManager);
        }

        dragMode = DragMode::autoPoint;
        dragAutoPoint = point->state;
        dragAutoInfo = info;
        dragAutoRow = laneRow;
        autoPointLastBeat = point->getBeat();
        autoPointLastValue = point->getValue();
        repaint();
        return;
    }

    const int row = clipRowAt (e.position.y);
    if (row < 0 || row >= song.getNumGenerators())
        return;

    auto generator = song.getGenerator (row);

    if (inLabelBand (e.position))
    {
        if (! e.mods.isPopupMenu())
            if (const auto kind = rowSwitchAt (row, e.position); kind != RowSwitch::none)
            {
                toggleRowSwitch (row, kind);
                return;
            }

        if (onSelectGenerator)
            onSelectGenerator (generator.getId());

        if (e.mods.isPopupMenu() && onGeneratorMenu)
        {
            const juce::Rectangle<int> label ((int) labelBandLeft(), (int) rowY (row),
                                              labelWidth, rowHeight);
            onGeneratorMenu (generator.getId(), localAreaToGlobal (label));
        }
        else
        {
            beginRowDrag (generator, e.position);
        }

        return;
    }

    const auto clickBeat = xToBeat (e.position.x);
    const auto placement = placementAt (generator, clickBeat);

    // One transaction per gesture, so a whole paint or erase drag is one undo.
    undoManager.beginNewTransaction();

    // A right click on a clip that is part of the selection takes the whole
    // selection away. Sweeping clips out one by one is what the erase gesture
    // below is for; once a set has been picked out deliberately, "delete this"
    // is the only thing a right click on it can mean.
    if (selection::isEraseGesture (e.mods) && selectedClips.size() > 1
            && placement && isSelected (placement->state))
    {
        deleteSelection();
        updateHover (e.position);
        return;
    }

    if (selection::isEraseGesture (e.mods))
    {
        dragMode = DragMode::erase;
        eraseClip (row, clickBeat);
        return;
    }

    if (placement)
    {
        const auto bounds = slotBounds (row, placement->start, placement->length);
        const auto extend = selection::isExtendModifier (e.mods);

        // The grip on the right edge resizes: an audio clip's placement by
        // the beat, a pattern clip's pattern (or with ⌘ its placement) by the
        // bar. Select it too, so the resize
        // reads as happening to the clip it highlights -- but never take it
        // out of the selection: the edge of a selected clip resizes every
        // selected clip of the same kind (see trimSelectionTo), so the clip
        // has to stay in it. Checked before the chevron, which it overlaps
        // by a few pixels at the corner.
        //
        // Both only where they are drawn (clipControlsRespond): on a touch
        // screen a tap on an unselected clip's corner is a tap on the clip.
        const bool live = clipControlsRespond (placement->state);

        if (live && trimHandleBounds (bounds).contains (e.position))
        {
            // A pattern clip's grip resizes the pattern itself, not the clip:
            // repeating a pattern is just painting it again, which a paint
            // drag already does. ⌘ is left to resize the placement on its own
            // (cutting the pattern short or repeating it) -- ⌘ on a clip is a
            // duplicate drag, but nothing duplicates from a grip, so the key
            // is free here.
            if (placement->isPattern() && ! selection::isDuplicateModifier (e.mods))
            {
                const model::PlaylistClip clip (placement->state);

                if (auto pattern = generator.findPattern (clip.getPatternId()))
                {
                    if (! isSelected (placement->state))
                        selectClip (placement->state, false);

                    dragMode = DragMode::patternLength;
                    trimClip = placement->state;
                    trimLastEnd = placement->getEnd();
                    patternFollowers = patternLengthFollowers (generator, *pattern);
                }

                return;
            }

            if (! isSelected (placement->state))
                selectClip (placement->state, extend);

            dragMode = DragMode::trim;
            trimClip = placement->state;
            trimLastEnd = placement->getEnd();
            trimTargets.clear();

            for (const auto& state : selectedClips)
                if (state.getType() == placement->state.getType())
                    trimTargets.push_back (state);

            return;
        }

        // The chevron swaps which pattern the clip plays: it must not also
        // select the clip or start a move.
        if (live && placement->isPattern() && patternMenuBounds (bounds).contains (e.position))
        {
            showPatternMenu (model::PlaylistClip (placement->state), patternMenuBounds (bounds));
            return;
        }

        // ⇧ on a clip with the paint tool up is the rubber band, not a grab
        // (see bandStartsOnClips): the band has to be able to start on a clip
        // or a painted section could never be banded at all. A click that
        // never moves is still the ⇧-click toggle, so the toggle is armed
        // the way ⌘'s is below and mouseDrag / mouseUp decide. Nothing is
        // selected or cleared yet: the click keeps the selection and toggles
        // one clip, the band replaces it, and neither is known until then.
        if (bandStartsOnClips (e.mods))
        {
            pendingToggleClip = placement->state;
            dragMode = DragMode::rubberBand;
            rubberBandAnchor = e.position;
            rubberBand = {};
            rubberBandBaseSelection.clear();
            updateHover (e.position);
            return;
        }

        // ⌘ on a clip is two gestures at once, and which one it is only
        // becomes clear when the mouse either moves or does not: a drag from
        // here duplicates the selection, a click alone is the selection
        // toggle it has always been. So arm both and let mouseDrag/mouseUp
        // decide. Whichever tool is up: painting a section is exactly when
        // copying the bars just painted is worth having.
        if (selection::isDuplicateModifier (e.mods))
        {
            // Only a clip that was already selected has a toggle to hold
            // back; adding an unselected one to the selection is what a
            // duplicate drag needs anyway, so that half happens now.
            if (isSelected (placement->state))
                pendingToggleClip = placement->state;
            else
                selectClip (placement->state, true);
        }
        else
        {
            selectClip (placement->state, extend);

            // ⇧-clicking a clip that was selected takes it back out again,
            // and then there is nothing under the pointer left to drag.
            if (! isSelected (placement->state))
            {
                updateHover (e.position);
                return;
            }
        }

        // Drag from here moves the selection. Snapshot the starts now so the
        // move is always relative to where the gesture began.
        dragMode = DragMode::move;
        dragGrabOffsetBeats = clickBeat - placement->start;
        dragAnchorOriginStart = placement->start;
        dragLastStart = placement->start;
        dragOriginStarts.clear();
        for (const auto& state : selectedClips)
            if (auto selected = placementFor (state))
                dragOriginStarts.push_back (selected->start);

        dragFine = std::none_of (selectedClips.begin(), selectedClips.end(), snapsToBars);
        return;
    }

    if (getEffectiveTool (e.mods) == Tool::paint)
    {
        // The clips this gesture paints become the selection, the way a note
        // just drawn does in the piano roll: Backspace takes them away again
        // and ⌘D chains them, without having to find them first.
        clearSelection();

        if (song.getGenerator (row).isVisualSampler())
        {
            // Only where there is room: a click inside a clip is handled above.
            if (! isRangeFree (song.getGenerator (row), snapFine (clickBeat), fineStep()))
                return;

            dragMode = DragMode::flipbookRange;
            flipbookRow = row;
            flipbookAnchor = clickBeat;
            flipbookDragged = false;
            repaint();
            return;
        }

        dragMode = DragMode::paint;

        if (auto painted = paintClip (row, clickBeat); painted.isValid())
            addToSelection (painted);

        updateHover (e.position);
        return;
    }

    // Select tool on empty space: rubber band. ⌘ adds to what is already
    // selected, so the band starts from the current selection rather than
    // replacing it. ⇧ does not: holding it is what asked for the select tool
    // in the first place, so it cannot also mean "add", and a ⇧-band from the
    // paint tool has to be able to start a fresh selection.
    if (! selection::isRubberBandExtendModifier (e.mods))
        clearSelection();

    dragMode = DragMode::rubberBand;
    rubberBandAnchor = e.position;
    rubberBand = {};
    rubberBandBaseSelection = selectedClips;
    updateHover (e.position);
}

void PlaylistComponent::mouseDrag (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseDrag (e, getViewport()))
        return;

    lastMousePosition = e.position;

    // Before the rack's early return: its rows are dragged the same way.
    if (dragMode == DragMode::row)
    {
        dragRowTo (e);
        return;
    }

    if (rackMode)
        return;

    const int row = clipRowAt (e.position.y);
    const auto beat = xToBeat (e.position.x);
    const bool insideGrid = ! inLabelBand (e.position)
                                && ! headerBounds().contains (e.position)
                                && row >= 0 && row < song.getNumGenerators();

    switch (dragMode)
    {
        case DragMode::paint:
            // paintClip is a no-op unless the pointer has entered an empty
            // slot, which is what keeps the model (and EditSync) quiet.
            if (! insideGrid)
                break;

            if (auto painted = paintClip (row, beat); painted.isValid())
            {
                addToSelection (painted);
                updateHover (e.position);
            }
            break;

        case DragMode::flipbookRange:
            if (e.getDistanceFromDragStart() > 3)
                flipbookDragged = true;
            repaint();
            break;

        case DragMode::erase:
            if (insideGrid)
                eraseClip (row, beat);
            break;

        case DragMode::move:
            // The press armed a toggle in case this was a click; the mouse has
            // now moved, so it is a drag and the toggle is off.
            pendingToggleClip = {};

            // Nearest bar line, not the one below: a clip sitting on a bar line
            // -- which is where every clip is -- would otherwise slide a whole
            // bar back the instant the pointer moved a pixel left, while
            // needing a full bar of travel to move forward. Nearest makes the
            // two directions alike, with half a bar of slack around standing
            // still. The grab offset is already taken off, so this measures
            // from where the clip is rather than from the pointer.
            //
            // Audio and picture clips follow the fine grid instead, and while
            // Alt is held, the pointer itself: a sample is placed against what
            // it sounds with, which is rarely a bar line.
            dragSelectionTo (dragFine ? nearestFree (beat - dragGrabOffsetBeats, e.mods)
                                      : nearestBar (beat - dragGrabOffsetBeats), e.mods);
            break;

        case DragMode::trim:
            if (! snapsToBars (trimClip))
            {
                // The fine grid, not bars: a dropped file is almost never a
                // whole number of bars long, and a picture is cut to the music,
                // so bar-snapping a trim would only ever be in the way.
                const auto start = (double) trimClip[model::ids::start];
                const auto shortest = selection::isSnapOverrideModifier (e.mods) ? 1.0 / 16.0 : fineStep();
                trimSelectionTo (std::max (nearestFree (beat, e.mods), start + shortest));
            }
            else
            {
                // A pattern clip is laid down in bars, so it is resized in bars:
                // the nearest bar line, the same slack a move has, and never
                // shorter than the bar the clip starts in.
                const auto start = (double) trimClip[model::ids::start];
                trimSelectionTo (std::max (nearestBar (beat), start + barLengthAt (start)));
            }
            break;

        case DragMode::patternLength:
        {
            const auto start = (double) trimClip[model::ids::start];
            dragPatternLengthTo (std::max (nearestBar (beat), start + barLengthAt (start)));
            break;
        }

        case DragMode::loopRange:
            dragLoopTo (xToBeat (e.position.x));
            break;

        case DragMode::marker:
            dragMarkerTo (xToBeat (e.position.x) - markerGrabOffsetBeats);
            break;

        case DragMode::autoPoint:
            dragAutoPointTo (e.position, e.mods);
            break;

        case DragMode::rubberBand:
            // A band armed on a clip (⇧ with the paint tool) held its toggle
            // back in case this was a click. The mouse has moved, so it is a
            // band, and a ⇧-band starts a fresh selection just as one from
            // empty space does.
            if (pendingToggleClip.isValid())
            {
                pendingToggleClip = {};
                clearSelection();
            }

            updateRubberBand (e.position);
            break;

        case DragMode::row:   // handled above, rack or not
        case DragMode::none:
            break;
    }
}

void PlaylistComponent::cancelGesture (const juce::MouseEvent& e)
{
    // Whatever the first finger painted, moved or erased goes back, and the
    // drag is wound up as if the finger had lifted without meaning anything.
    pendingToggleClip = {};
    dragMode = DragMode::none;

    if (! rackMode)
        clearSelection();

    undoManager.undoCurrentTransactionOnly();
    mouseUp (e);
}

void PlaylistComponent::mouseUp (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseUp (e))
        return;

    if (dragMode == DragMode::row)
        dropRow();

    if (rackMode)
        return;

    // A ruler click that never grew into a drag moves the transport to the bar
    // it landed on. Clearing the loop moved to the ruler's right click.
    if (dragMode == DragMode::loopRange && ! loopDragMoved && onSeek)
        onSeek (rulerPressBeats);

    // An armed toggle that never became a drag was a plain ⌘ or ⇧ click, and
    // those add the clip to the selection or take it out again.
    if (pendingToggleClip.isValid())
        selectClip (pendingToggleClip, true);

    pendingToggleClip = {};
    originCopies.clear();   // they stay in the song; only the handle on them goes

    if (dragMode == DragMode::flipbookRange && flipbookRow >= 0 && flipbookRow < song.getNumGenerators())
    {
        const auto generator = song.getGenerator (flipbookRow);
        const auto range = flipbookRange (generator, flipbookAnchor, xToBeat (e.position.x));
        const auto lo = range.first, hi = range.second;

        if (hi - lo > beatTolerance && onNewFlipbook)
        {
            // Async: the host opens a window, which must not happen under
            // this component's own mouse handling.
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer (this),
                                              id = generator.getId(), lo, hi]
            {
                if (safe != nullptr && safe->onNewFlipbook)
                    safe->onNewFlipbook (id, lo, hi - lo);
            });
        }

        flipbookRow = -1;
        flipbookDragged = false;   // the hover ghost is a click's bar again
    }

    dragMode = DragMode::none;
    dragOriginStarts.clear();
    dragMarker = {};
    dragAutoPoint = {};
    dragAutoRow = -1;
    trimClip = {};
    trimTargets.clear();
    patternFollowers.clear();
    rubberBand = {};
    rubberBandBaseSelection.clear();
    updateHover (e.position);
    repaint();
}

bool PlaylistComponent::cancelDrag()
{
    switch (dragMode)
    {
        case DragMode::none:
            return false;

        // These only ever changed the selection or what is drawn, so there
        // is nothing in the song to take back -- and no transaction of their
        // own was opened to take it back from.
        case DragMode::rubberBand:
            selectedClips = rubberBandBaseSelection;
            selectionChanged();
            break;

        case DragMode::row:
            rowDragGeneratorId = {};
            rowDragGap = -1;
            break;

        // Everything else opened a transaction at the press and wrote into
        // it; taking that back puts the song as it was before the press.
        case DragMode::paint:
        case DragMode::flipbookRange:
        case DragMode::erase:
        case DragMode::move:
        case DragMode::trim:
        case DragMode::patternLength:
        case DragMode::loopRange:
        case DragMode::marker:
        case DragMode::autoPoint:
            undoManager.undoCurrentTransactionOnly();
            break;
    }

    // As mouseUp winds a drag up, but without what a release means: no
    // toggle for an armed click, no flipbook made, no seek.
    pendingToggleClip = {};
    originCopies.clear();
    flipbookRow = -1;
    flipbookDragged = false;
    dragMode = DragMode::none;
    dragOriginStarts.clear();
    dragMarker = {};
    dragAutoPoint = {};
    dragAutoRow = -1;
    trimClip = {};
    trimTargets.clear();
    patternFollowers.clear();
    rubberBand = {};
    rubberBandBaseSelection.clear();
    pruneSelection();
    selectionChanged();
    updateHover (lastMousePosition);
    repaint();
    return true;
}

bool PlaylistComponent::nudgeSelection (int direction)
{
    if (selectedClips.empty() || dragMode != DragMode::none)
        return false;

    // The earliest clip is the one a bar is measured from, as the grabbed clip
    // is in a drag: a bar after the one it starts in, or the bar before.
    dragOriginStarts.clear();

    for (const auto& state : selectedClips)
        if (auto placement = placementFor (state))
            dragOriginStarts.push_back (placement->start);

    if (dragOriginStarts.size() != selectedClips.size())
    {
        dragOriginStarts.clear();
        return true;
    }

    const auto anchor = *std::min_element (dragOriginStarts.begin(), dragOriginStarts.end());
    const auto barStart = snapToBar (anchor + beatTolerance);
    const auto delta = direction > 0 ? nextBarAfter (barStart) - barStart
                                     : -barLengthAt (std::max (0.0, barStart - beatTolerance));

    nudgeTransactions.begin (undoManager, juce::Time::getMillisecondCounter());

    dragAnchorOriginStart = anchor;
    dragLastStart = anchor;
    dragSelectionTo (anchor + delta, {});
    dragOriginStarts.clear();
    return true;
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

    // A quick second press on a switch is the switch pressed again, which the
    // press has done; it opens nothing.
    if (inLabelBand (e.position))
        if (const int row = clipRowAt (e.position.y); rowSwitchAt (row, e.position) != RowSwitch::none)
            return;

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
            if (onOpenGenerator)
                onOpenGenerator (generator.getId());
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
    // window a clip's double click opens on the roll.
    if (inLabelBand (e.position))
    {
        if (const int labelRow = clipRowAt (e.position.y);
            labelRow >= 0 && labelRow < song.getNumGenerators() && onOpenGenerator)
            onOpenGenerator (song.getGenerator (labelRow).getId());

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

    // Only a pattern clip has an editor to open; an audio placement is its
    // file, and there is nothing behind it to show.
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
    }
}

bool PlaylistComponent::keyPressed (const juce::KeyPress& key)
{
    // The rack has no clips to copy, delete or paint, and its ⌘D is the
    // host's: clone the pattern being worked on.
    if (rackMode)
        return false;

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

    if (key == juce::KeyPress ('d', juce::ModifierKeys::commandModifier, 0))
    {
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

    if (key == juce::KeyPress ('b'))
    {
        setTool (Tool::paint);
        return true;
    }

    if (key == juce::KeyPress ('e'))
    {
        setTool (Tool::select);
        return true;
    }

    if (key == juce::KeyPress ('-') || key == juce::KeyPress ('='))
    {
        zoomBy (key == juce::KeyPress ('=') ? 1.5 : 1.0 / 1.5);
        return true;
    }

    // MainComponent owns Space and ⌘Z / ⇧⌘Z globally: let everything else
    // bubble up to it.
    return false;
}

//==============================================================================
// Dropping audio files

bool PlaylistComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    // A file lands at a point in the song, and the rack is not the song.
    if (rackMode)
        return false;

    for (const auto& path : files)
        if (isAudioFile (path) || visual::MediaCache::isSupported (juce::File (path)))
            return true;

    return false;
}

bool PlaylistComponent::isPictureDrop (const juce::StringArray& files)
{
    bool anyPicture = false;

    for (const auto& path : files)
    {
        if (isAudioFile (path))
            return false;

        anyPicture = anyPicture || visual::MediaCache::isSupported (juce::File (path));
    }

    return anyPicture;
}

std::optional<PlaylistComponent::FileDropTarget> PlaylistComponent::fileDropTargetFor (juce::Point<float> position,
                                                                                      bool pictures) const
{
    if (inLabelBand (position) || headerBounds().contains (position))
        return std::nullopt;

    const auto numRows = song.getNumGenerators();

    // The whole row band, lane included: files aimed at an expanded audio
    // row's lane still mean that row.
    const auto row = rowAt (position.y);

    FileDropTarget target;
    target.pictures = pictures;
    // On the fine grid, pictures and audio alike (a sample is placed against
    // what it sounds with, which is rarely a bar line), or where the pointer
    // is while Alt is held. A file drag carries no modifiers of its own, so
    // they are asked of the system.
    target.startBeats = nearestFree (xToBeat (position.x), juce::ModifierKeys::getCurrentModifiersRealtime());

    // Only an audio generator's row can hold audio files, and only a visual
    // sampler's pictures; a drop anywhere else makes one. The preview still
    // follows the pointer, so the drop looks like it lands where it was aimed.
    if (row >= 0 && row < numRows
         && (pictures ? song.getGenerator (row).isVisualSampler() : song.getGenerator (row).isAudio()))
        target.row = row;

    target.ghostRow = target.row >= 0 ? target.row
                                      : juce::jlimit (0, std::max (0, numRows - 1), row);
    return target;
}

void PlaylistComponent::fileDragEnter (const juce::StringArray& files, int x, int y)
{
    fileDragMove (files, x, y);
}

void PlaylistComponent::fileDragMove (const juce::StringArray& files, int x, int y)
{
    draggingPictures = isPictureDrop (files);
    const auto target = fileDropTargetFor ({ (float) x, (float) y }, draggingPictures);

    if (target.has_value() != fileDropTarget.has_value()
         || (target && (target->row != fileDropTarget->row
                         || target->ghostRow != fileDropTarget->ghostRow
                         || std::abs (target->startBeats - fileDropTarget->startBeats) > beatTolerance)))
    {
        fileDropTarget = target;
        repaint();   // only on crossing into another slot, not on every move
    }
}

void PlaylistComponent::fileDragExit (const juce::StringArray&)
{
    fileDropTarget.reset();
    repaint();
}

void PlaylistComponent::filesDropped (const juce::StringArray& files, int x, int y)
{
    const auto target = fileDropTargetFor ({ (float) x, (float) y }, isPictureDrop (files));

    fileDropTarget.reset();
    repaint();

    if (! target)
        return;

    if (target->pictures)
    {
        std::vector<juce::File> pictures;

        for (const auto& path : files)
            if (visual::MediaCache::isSupported (juce::File (path)))
                pictures.emplace_back (path);

        dropPictures (pictures, *target);
        return;
    }

    std::vector<juce::File> audioFiles;
    for (const auto& path : files)
        if (isAudioFile (path))
            audioFiles.emplace_back (path);

    if (audioFiles.empty())
        return;

    // One transaction for the whole drop, generator and all, so a mistaken
    // drop is one undo away.
    undoManager.beginNewTransaction();

    // Held back until a file actually turns out to be readable, so a drop of
    // nothing but unreadable files doesn't leave an empty track behind.
    std::optional<model::Generator> generator;

    if (target->row >= 0)
        generator = song.getGenerator (target->row);

    auto playlist = song.getPlaylist();
    auto start = target->startBeats;
    std::vector<juce::ValueTree> placed;

    for (const auto& file : audioFiles)
    {
        const auto seconds = model::readAudioFileLengthSeconds (file);

        if (seconds <= 0.0)
            continue;   // nothing here we can read, so nothing to place

        if (! generator)
            generator = song.addGenerator (file.getFileNameWithoutExtension(),
                                           model::Generator::audioType, &undoManager);

        // How much grid the file covers depends on where it lands, so this is
        // recomputed as the search below moves it.
        auto lengthInBeats = [this, seconds] (double at)
        {
            return song.beatsFromSeconds (song.secondsFromBeats (at) + seconds) - at;
        };

        // Never stack, the same rule painting follows: slide past whatever the
        // row already holds rather than burying it.
        while (! isRangeFree (*generator, start, lengthInBeats (start)))
            start = nextBarAfter (start);

        const auto length = lengthInBeats (start);
        placed.push_back (playlist.addAudioClip (*generator, file, start, seconds, &undoManager).state);

        // Several files dropped at once lay out end to end, rounded up to the
        // bar so the next one still lands on the grid.
        const auto end = start + length;
        while (start < end - beatTolerance)
            start = nextBarAfter (start);
    }

    // Select what was placed: it is what the user will want to move or trim,
    // and it makes clear which row took the files.
    if (! placed.empty())
    {
        selectedClips = std::move (placed);
        selectionChanged();
    }

    if (generator && onSelectGenerator)
        onSelectGenerator (generator->getId());
}

void PlaylistComponent::dropPictures (const std::vector<juce::File>& pictures, const FileDropTarget& target)
{
    if (pictures.empty())
        return;

    // One transaction for the whole drop, the generator included.
    undoManager.beginNewTransaction();

    auto generator = target.row >= 0 ? std::optional (song.getGenerator (target.row))
                                     : std::optional (song.addGenerator ("Video", model::Generator::visualSamplerType,
                                                                         &undoManager));
    auto playlist = song.getPlaylist();
    auto start = target.startBeats;
    std::vector<juce::ValueTree> placed;

    for (const auto& file : pictures)
    {
        // A bar each, a picture to a bar being where a cut usually falls;
        // trimmed from there. Several land end to end.
        const auto length = barLengthAt (start);

        // Never stack: slide past what the row already holds.
        while (! isRangeFree (*generator, start, length))
            start += fineStep();

        placed.push_back (playlist.addVisualClip (*generator, file, start, length, &undoManager).state);
        start += length;
    }

    selectedClips = std::move (placed);
    selectionChanged();

    if (onSelectGenerator)
        onSelectGenerator (generator->getId());
}

} // namespace carve::app

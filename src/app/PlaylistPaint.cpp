// The playlist's drawing: clips of each kind (pattern, audio, pictures), the
// automation curves, the row labels, the marker lane, the ruler, and paint()
// that lays them out. The rows' reordering lives here too, as the gap a row
// drag points at is drawn in the same pass.

#include "PlaylistComponent.h"
#include "PlaylistText.h"
#include "base/PerfProbe.h"
#include "FaderTaper.h"
#include "Fonts.h"
#include "Palette.h"
#include "TrackLabel.h"
#include "VisualClipNames.h"
#include "VoicelessSingers.h"
#include "model/VisualSampler.h"
#include "visual/PortraitShelf.h"
#include "visual/MediaCache.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <juce_audio_formats/juce_audio_formats.h>

namespace carve::app
{

namespace
{
    // "0.65" rather than "0.650000", and whole numbers without the point: the
    // readout is glanced at mid-drag, not studied.
    juce::String formatAutoValue (float value)
    {
        if (std::abs (value - std::round (value)) < 0.005f)
            return juce::String ((int) std::round (value));

        return juce::String (value, 2).trimCharactersAtEnd ("0");
    }

    // The colours the two kinds of change carry everywhere they are drawn: on
    // the lane, and as the line down the grid where they take effect.
    constexpr juce::uint32 tempoColour = 0xff4fa3c7, timeSigColour = 0xff9b7fd4;
} // namespace

using playlisttext::formatBpm;
using playlisttext::formatTimeSig;
using playlisttext::markerFont;
using playlisttext::rowLabelTextHeight;
using playlisttext::timelineTextHeight;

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

void PlaylistComponent::paintVisualClip (juce::Graphics& g, const model::Generator& generator,
                                         const model::VisualClip& clip, juce::Rectangle<float> r,
                                         juce::Colour colour, bool selected, bool showGrip)
{
    // Darker than a pattern clip, so the picture on it reads.
    const auto fill = colour.darker (0.55f);
    g.setColour (selected ? fill.brighter (0.35f) : fill);
    g.fillRoundedRectangle (r, 3.0f);

    const auto file = clip.getFile();
    const auto portrait = model::VisualLook (clip.state).getPortrait();
    const bool present = generator.showsPictures() ? file.existsAsFile()
                                                   : portrait.isEmpty() || visual::getSharedPortraitShelf().isKnown (portrait.getKey());
    const auto name = visualClipName (song, generator, clip);
    auto inner = r.reduced (2.0f);

    if (generator.getVisualContent() == model::VisualContent::colour && inner.getWidth() > 8.0f)
    {
        g.setColour (juce::Colour (model::VisualLook (clip.state).getColour()));
        g.fillRoundedRectangle (inner.removeFromLeft (juce::jmin (inner.getHeight(), inner.getWidth() * 0.5f)), 2.0f);
        inner.removeFromLeft (4.0f);
    }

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

    const auto grip = showGrip && ! isTouchUi ? trimHandleBounds (r) : juce::Rectangle<float>();

    if (! grip.isEmpty())
    {
        g.setColour (juce::Colours::white.withAlpha (0.25f));
        g.fillRect (grip.reduced (1.0f, 4.0f));
    }

    g.setColour (present ? juce::Colours::white.withAlpha (0.9f) : juce::Colour (0xffe0a060));
    g.setFont (uiFont (timelineTextHeight));
    g.drawText (present ? name : TRANS ("<name> (missing)").replace ("<name>", name),
                inner.withRight (juce::jmin (inner.getRight(), grip.isEmpty() ? r.getRight() : grip.getX()))
                    .reduced (2.0f, 0.0f).toNearestInt(),
                juce::Justification::centredLeft);
}

PlaylistComponent::RowNeed PlaylistComponent::rowNeed (const model::Generator& generator) const
{
    if (onGetVoice != nullptr && lacksVoice (generator))
        return RowNeed::voice;

    // A reference is loaded in the Mixer, and its row is not for clips.
    if (onLoadBacking != nullptr && generator.isAudio() && generator.heardInMix() && placementsFor (generator).empty())
        return RowNeed::backing;

    return RowNeed::nothing;
}

juce::String PlaylistComponent::rowButtonText (RowNeed need)
{
    return need == RowNeed::voice ? TRANS ("Get a Singer...") : TRANS ("Load Backing...");
}

juce::Rectangle<float> PlaylistComponent::rowButtonBounds (int row) const
{
    if (row < 0 || row >= song.getNumGenerators())
        return {};

    const auto need = rowNeed (song.getGenerator (row));

    // Being recorded onto, it needs nothing: the take is where the button was.
    if (need == RowNeed::nothing || take.generatorId == song.getGenerator (row).getId())
        return {};

    const auto height = juce::jmin ((float) forTouch (24, 36), (float) rowHeight() - 6.0f);
    const auto sign = need == RowNeed::voice ? height * 0.6f : 0.0f;
    const auto width = juce::GlyphArrangement::getStringWidth (uiFont (fonts::normal), rowButtonText (need)) + 28.0f + sign;

    // In the rack, past the pattern's name, which is pressed for another.
    if (need == RowNeed::voice && rackMode)
        if (const auto pattern = rackPatternFor (song.getGenerator (row)))
            return { rackPillBounds (row, pattern->getName()).getRight() + 8.0f, rowY (row) + ((float) rowHeight() - height) * 0.5f, width, height };

    // A singer has clips there: along the bottom, so that their names show and
    // there is some of them left to press.
    const auto y = need == RowNeed::voice ? rowY (row) + (float) rowHeight() - height - 3.0f
                                          : rowY (row) + ((float) rowHeight() - height) * 0.5f;
    return { labelBandRight() + 8.0f, y, width, height };
}

int PlaylistComponent::rowButtonAt (juce::Point<float> position) const
{
    if (headerBounds().contains (position))
        return -1;

    const int row = clipRowAt (position.y);
    return rowButtonBounds (row).contains (position) ? row : -1;
}

void PlaylistComponent::paintRowButton (juce::Graphics& g, int row)
{
    auto bounds = rowButtonBounds (row);

    if (bounds.isEmpty())
        return;

    const auto need = rowNeed (song.getGenerator (row));
    const bool warns = need == RowNeed::voice;
    const auto edge = warns ? juce::Colour (0xffe0a060) : palette::accent().withAlpha (0.7f);

    g.setColour (juce::Colour (pressedButtonRow == row ? 0xff54545e : 0xff3e3e46));
    g.fillRoundedRectangle (bounds, 4.0f);
    g.setColour (edge);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 4.0f, 1.0f);

    if (warns)
    {
        // Drawn, as not every font has the sign.
        const auto size = bounds.getHeight() * 0.5f;
        const auto sign = bounds.withTrimmedLeft (10.0f).withWidth (size).withSizeKeepingCentre (size, size * 0.9f);
        juce::Path triangle;
        triangle.addTriangle (sign.getCentreX(), sign.getY(), sign.getRight(), sign.getBottom(), sign.getX(), sign.getBottom());
        g.fillPath (triangle);
        g.setColour (juce::Colour (0xff2a2a30));
        g.fillRect (juce::Rectangle<float> (1.6f, sign.getHeight() * 0.36f).withCentre ({ sign.getCentreX(), sign.getY() + sign.getHeight() * 0.54f }));
        g.fillRect (juce::Rectangle<float> (1.6f, 1.6f).withCentre ({ sign.getCentreX(), sign.getBottom() - sign.getHeight() * 0.14f }));
        bounds.setLeft (sign.getRight() - 4.0f);
    }

    g.setColour (juce::Colours::white.withAlpha (0.9f));
    g.setFont (uiFont (fonts::normal));
    g.drawText (rowButtonText (need), bounds, juce::Justification::centred);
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
    const auto grip = showGrip && ! isTouchUi ? trimHandleBounds (r) : juce::Rectangle<float>();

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
        g.drawText (isTouchUi ? TRANS ("tap to add a point") : TRANS ("click to add a point"), curveArea.toNearestInt().reduced (8, 0),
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
        const auto* held = dragAs<AutoPointDrag>();
        const bool dragging = held != nullptr && held->point.isValid() && held->point == point.state;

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

    // The column is opaque, not just its cells: the gaps between them and the
    // space under the last row would otherwise show the grid lines and clips
    // passing under it. The row lines are drawn again, since they are not
    // time and belong to the labels as much as to the lanes.
    const auto gridTop = (float) headerHeight();
    g.setColour (labelGroundColour());
    g.fillRect (left, gridTop, (float) labelColumnWidth(), (float) contentHeight() - gridTop);

    g.setColour (juce::Colour (0xff3a3a40));
    for (int row = 0; row < numRows; ++row)
        g.drawHorizontalLine ((int) rowY (row), left, left + (float) labelColumnWidth());

    for (int row = 0; row < numRows; ++row)
    {
        auto generator = song.getGenerator (row);
        const auto y = rowY (row);
        const bool isSelectedRow = generator.getId() == selectedGeneratorId;

        g.setColour (labelCellColour (generator));
        g.fillRect (left, y + 1.0f, (float) labelColumnWidth() - 2.0f, (float) rowHeight() - 1.0f);
        g.setColour (isSelectedRow ? juce::Colours::white : juce::Colour (0xffb8b8c0));
        g.setFont (uiFont (rowLabelTextHeight));
        // Trimmed on the right so a long name never runs under what is there.
        const auto rightEnd = compact ? RowMeters::width + 2
                            : isTouchUi ? RowMeters::width + touchTarget::minimum + 2 : 22;   // the knob's, or the disclosure's
        g.drawText (trackLabel (generator.getName()), (int) left + 8, (int) y + 3, labelColumnWidth() - 8 - rightEnd, rowHeight() - (compact ? 44 : forTouch (23, 33)),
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
            g.setFont (uiFont (kind == RowSwitch::match ? 10.0f : compact ? 14.0f : (float) forTouch (11, 13)).withStyle ("Bold"));
            g.drawText (kind == RowSwitch::mute ? "M" : kind == RowSwitch::solo ? "S" : "Match",
                        box, juce::Justification::centred);
        }

        paintVolumeKnob (g, row, generator);

        if ((recording && isSelectedRow && generator.playsPatterns()) || take.generatorId == generator.getId())
        {
            g.setColour (juce::Colour (0xffe5484d));
            // A finger's switches leave it no room beside them: up in the corner.
            g.fillEllipse (isForFinger() ? juce::Rectangle<float> (labelBandRight() - (float) RowMeters::width - 11.0f, y + 3.0f, 8.0f, 8.0f)
                                   : juce::Rectangle<float> (left + 61.0f, y + (float) rowHeight() - 16.0f, 8.0f, 8.0f));
        }

        // Disclosure for the row's automation lane: a chevron pointing right
        // when closed and down at the lane when open. The rack has no lanes.
        if (! rackMode && ! compact)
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
        g.fillRect (left, lane.getY() + 1.0f, (float) labelColumnWidth() - 2.0f, lane.getHeight() - 1.0f);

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
    paintVolumeReadout (g);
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

void PlaylistComponent::paintVolumeKnob (juce::Graphics& g, int row, const model::Generator& generator)
{
    const auto bounds = volumeKnobBounds (row);

    if (bounds.isEmpty())
        return;

    // Three quarters of a turn over the fader's own travel, open at the
    // bottom; 0 dB is at three quarters of it, where the fader has it.
    constexpr auto end = juce::MathConstants<float>::pi * 0.75f;
    const auto angle = juce::jmap (juce::jlimit (0.0f, 1.0f, dbToFaderPosition (generator.getVolumeDb())), -end, end);
    const auto centre = bounds.getCentre();
    const auto radius = bounds.getWidth() * 0.5f - 1.5f;
    const auto* held = dragAs<VolumeDrag>();
    const bool isHeld = (held != nullptr && held->generatorId == generator.getId()) || isVolumePopupFor (row);

    const auto arc = [&] (float to, juce::Colour colour)
    {
        juce::Path path;
        path.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, -end, to, true);
        g.setColour (colour);
        g.strokePath (path, juce::PathStrokeType (2.0f));
    };

    arc (end, juce::Colour (0xff4c4c56));
    arc (angle, isHeld ? palette::accent() : juce::Colour (0xff9a9aa4));

    g.setColour (isHeld ? juce::Colours::white : juce::Colour (0xffc8c8d0));
    g.drawLine ({ centre.getPointOnCircumference (1.0f, angle), centre.getPointOnCircumference (radius - 1.5f, angle) }, 1.6f);
}

// Beside the row's name, over the clips: a finger on the knob covers the rest
// of the cell.
void PlaylistComponent::paintVolumeReadout (juce::Graphics& g)
{
    const auto* held = dragAs<VolumeDrag>();

    if (held == nullptr || volumePopup != nullptr)   // which says it larger
        return;

    for (int row = 0; row < song.getNumGenerators(); ++row)
    {
        const auto generator = song.getGenerator (row);

        if (generator.getId() != held->generatorId)
            continue;

        const juce::Rectangle<float> box (labelBandRight() + 8.0f, rowY (row) + (float) rowHeight() * 0.5f - 12.0f, 76.0f, 24.0f);
        g.setColour (juce::Colour (0xf0101014));
        g.fillRoundedRectangle (box, 4.0f);
        g.setColour (juce::Colour (0xff4c4c56));
        g.drawRoundedRectangle (box.reduced (0.5f), 4.0f, 1.0f);
        g.setColour (juce::Colours::white);
        g.setFont (uiFont (fonts::normal));
        g.drawText (formatDb (generator.getVolumeDb()) + " dB", box, juce::Justification::centred);
        return;
    }
}

void PlaylistComponent::paintRowDrag (juce::Graphics& g)
{
    const auto* row = dragAs<RowDrag>();

    if (row == nullptr || row->gap < 0)
        return;

    const auto generator = song.findGenerator (row->generatorId);

    if (! generator)
        return;

    const auto left = labelBandLeft();
    const auto right = (float) getWidth();

    // Where it lands: a line across the whole row in the app's orange, over
    // the gap -- drawn even where dropping changes nothing, so the line never
    // jumps out from under the pointer.
    const auto lineY = juce::jlimit ((float) headerHeight(), (float) getHeight(), rowY (row->gap));
    g.setColour (palette::accent());
    g.fillRect (left, lineY - 1.0f, right - left, 2.0f);

    // And what is being carried: its label, lifted, under the pointer.
    const auto label = juce::Rectangle<float> (left + 4.0f, row->y - (float) rowHeight() * 0.5f,
                                               (float) labelColumnWidth() - 8.0f, (float) rowHeight() - 4.0f);
    g.setColour (juce::Colour (0xff35353d).withAlpha (0.92f));
    g.fillRoundedRectangle (label, 4.0f);
    g.setColour (palette::accent());
    g.drawRoundedRectangle (label, 4.0f, 1.0f);
    g.setColour (juce::Colours::white);
    g.setFont (uiFont (rowLabelTextHeight));
    g.drawText (trackLabel (generator->getName()), label.reduced (6.0f, 0.0f).toNearestInt(), juce::Justification::centredLeft);
}

void PlaylistComponent::paintMarkerLane (juce::Graphics& g)
{
    const auto lane = markerLaneBounds();

    g.setColour (juce::Colour (0xff1e1e23));
    g.fillRect (lane);
    g.setColour (juce::Colour (0xff2f2f36));
    g.drawHorizontalLine ((int) lane.getBottom() - 1, lane.getX(), lane.getRight());

    // Markers scrolled left of the lane pass under the corner, not over it.
    juce::Graphics::ScopedSaveState clipped (g);
    g.reduceClipRegion (lane.toNearestInt());

    // What the song opens with, dim and not to be dragged, so the lane says what it
    // holds in a song that never changes either. Dropped as soon as a change
    // of either kind sits on beat 0, which is where this would be drawn.
    if (const auto opening = openingText(); opening.isNotEmpty())
    {
        g.setFont (markerFont());
        g.setColour (juce::Colour (0xff5c5c66));
        g.drawText (opening, (int) beatToX (0.0) + 4, (int) lane.getY(), 90, (int) lane.getHeight(),
                    juce::Justification::centredLeft);
    }

    for (const auto& marker : markers())
    {
        const auto colour = juce::Colour (marker.isTempo() ? tempoColour : timeSigColour);
        const auto* held = dragAs<MarkerDrag>();
        const bool dragging = held != nullptr && held->marker.isValid() && held->marker == marker.state;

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

void PlaylistComponent::paintHeaderCorner (juce::Graphics& g)
{
    // Over the labels, under the tool strip: the header's own cell, in the
    // colours of the lane and the ruler beside it but with no time in it.
    const auto corner = headerCornerBounds();
    const auto lane = corner.withHeight ((float) laneHeight());

    g.setColour (juce::Colour (0xff17171b));
    g.fillRect (corner);

    if (lane.isEmpty())
        return;

    g.setColour (juce::Colour (0xff1e1e23));
    g.fillRect (lane);
    g.setColour (juce::Colour (0xff2f2f36));
    g.drawHorizontalLine ((int) lane.getBottom() - 1, lane.getX(), lane.getRight());

    // The label cell says what the lane is: nothing else here names it, and an
    // empty strip would otherwise read as padding.
    g.setFont (uiFont (fonts::small));
    g.setColour (juce::Colour (0xff6a6a74));
    g.drawText (TRANS ("TEMPO / SIG"), (int) lane.getX() + 8, (int) lane.getY(),
                labelColumnWidth() - 12, (int) lane.getHeight(),
                juce::Justification::centredLeft);
}

void PlaylistComponent::paintRuler (juce::Graphics& g)
{
    const auto ruler = rulerBounds();
    g.setColour (juce::Colour (0xff17171b));
    g.fillRect (ruler);

    // Bars scrolled left of the ruler pass under the corner, not over it.
    g.saveState();
    g.reduceClipRegion (ruler.toNearestInt());

    // The loop range, as a bar with a grab handle at each end. An empty range
    // means "loop the whole song", so there is nothing to draw for it -- and
    // the rack loops its patterns whatever the song's range says.
    if (song.hasLoopRange() && ! rackMode)
    {
        const auto x1 = beatToX (song.getLoopStart());
        const auto x2 = beatToX (song.getLoopEnd());

        g.setColour (palette::strongAccent().withAlpha (0.5f));
        g.fillRect (x1, ruler.getY() + 1.0f, x2 - x1, 5.0f);
        g.setColour (palette::strongAccent());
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
                    juce::roundToInt ((double) labelStep * lengthBeats * pixelsPerBeat), rulerHeight(),
                    juce::Justification::centredLeft);
    });

    // Playhead marker, so the ruler shows where playback is even when the rows
    // are scrolled out of view. Unclipped while its point is on the ruler, so
    // at bar 1 the whole marker shows rather than half of it; once the point
    // has scrolled under the corner, so has the marker.
    g.restoreState();
    const auto playheadX = beatToX (playheadBeats);

    if (playheadX < ruler.getX())
        return;

    juce::Path marker;
    marker.addTriangle (playheadX - 4.0f, ruler.getBottom() - 6.0f,
                        playheadX + 4.0f, ruler.getBottom() - 6.0f,
                        playheadX, ruler.getBottom());
    g.setColour (juce::Colours::orangered);
    g.fillPath (marker);
}

void PlaylistComponent::paintNotePreview (juce::Graphics& g, const model::Pattern& pattern, juce::Rectangle<float> box,
                                          double repeatBeats, double lengthBeats) const
{
    const auto notes = pattern.getNotes();

    if (notes.empty() || repeatBeats <= 0.0)
        return;

    int lowest = 127, highest = 0;

    for (const auto& note : notes)
    {
        lowest = juce::jmin (lowest, note.getPitch());
        highest = juce::jmax (highest, note.getPitch());
    }

    // A floor on the span, so three notes a semitone apart do not
    // fill the box like a chord chart.
    const int span = juce::jmax (12, highest - lowest + 1);
    const auto noteArea = box.reduced (2.0f, 4.0f).withTrimmedTop (16.0f);
    const auto noteHeight = juce::jmax (1.5f, noteArea.getHeight() / (float) span);

    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (box.toNearestInt());
    g.setColour (juce::Colours::black.withAlpha (0.45f));
    const auto wanted = g.getClipBounds().toFloat();

    for (double offset = 0.0; offset < lengthBeats - beatTolerance; offset += repeatBeats)
    {
        const auto end = juce::jmin (offset + repeatBeats, lengthBeats);

        for (const auto& note : notes)
        {
            const auto start = offset + note.getStart();

            if (start >= end - beatTolerance)
                continue;

            const auto x = box.getX() + (float) (start * pixelsPerBeat);
            const auto w = juce::jmax (1.5f, (float) (juce::jmin (note.getLength(), end - start) * pixelsPerBeat) - 1.0f);

            if (x > wanted.getRight() || x + w < wanted.getX())
                continue;

            const auto top = noteArea.getBottom() - (float) (note.getPitch() - lowest + 1) * noteArea.getHeight() / (float) span;
            g.fillRect (x, top, w, noteHeight);
        }
    }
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
        g.setColour (palette::strongAccent().withAlpha (0.06f));
        g.fillRect (x1, gridTop, x2 - x1, (float) getHeight() - gridTop);
        g.setColour (palette::strongAccent().withAlpha (0.3f));
        g.drawVerticalLine ((int) x1, gridTop, (float) getHeight());
        g.drawVerticalLine ((int) x2, gridTop, (float) getHeight());
    }

    // What there is to paint: a playhead moving asks for a strip a few pixels
    // wide, thirty times a second, and a clip outside it need not be drawn.
    const auto wanted = g.getClipBounds().toFloat();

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

            if (! r.expanded (2.0f).intersects (wanted))   // the outline reaches past it
                continue;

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

            const auto patternLength = clip.getPlayedLength (pattern->getLengthBeats());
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

            paintNotePreview (g, *pattern, r, patternLength, clipLength);

            const auto menuRect = controls ? patternMenuBounds (r) : juce::Rectangle<float>();

            // The grip that resizes the clip in bars, under the chevron so
            // the two never draw over each other.
            if (const auto grip = trimHandleBounds (r); controls && ! isTouchUi && ! grip.isEmpty())
            {
                g.setColour (juce::Colours::black.withAlpha (0.3f));
                g.fillRect (grip.withTop (juce::jmax (r.getCentreY(), menuRect.getBottom()) + 1.0f).reduced (1.0f, 3.0f));
            }

            g.setColour (juce::Colours::black.withAlpha (0.7f));
            g.setFont (uiFont (timelineTextHeight));
            const auto nameArea = r.withTrimmedRight (menuRect.isEmpty() ? 0.0f : r.getRight() - menuRect.getX())
                                   .withHeight (18.0f)
                                   .reduced (4.0f, 0.0f).toNearestInt();
            // Beside the chevron on the narrowest clip that has one, the dots
            // would be all there is room for: the first letter says more.
            g.drawText (pattern->getName(), nameArea, juce::Justification::centredLeft, nameArea.getWidth() >= 20);

            // Pattern chevron: click it to play a different pattern of this
            // generator from this clip.
            if (! menuRect.isEmpty())
            {
                g.setColour (juce::Colours::black.withAlpha (0.25f));
                g.fillRoundedRectangle (menuRect, 2.0f);

                juce::Path chevron;
                const auto c = menuRect.getCentre();
                const auto size = isForFinger() ? 1.5f : 1.0f;
                chevron.startNewSubPath (c.x - 3.5f * size, c.y - 1.5f * size);
                chevron.lineTo (c.x, c.y + 2.0f * size);
                chevron.lineTo (c.x + 3.5f * size, c.y - 1.5f * size);
                g.setColour (juce::Colours::black.withAlpha (0.8f));
                g.strokePath (chevron, juce::PathStrokeType (1.4f * size, juce::PathStrokeType::curved,
                                                             juce::PathStrokeType::rounded));
            }

            fadeIfSilenced (r, selected);
        }

        // What is being recorded, as far as it has got. Its waveform is drawn
        // once it is a clip.
        if (take.startBeat && take.generatorId == generator.getId() && playheadBeats > *take.startBeat)
        {
            const auto r = slotBounds (row, *take.startBeat, playheadBeats - *take.startBeat);
            g.setColour (juce::Colour (0xffb8403a));
            g.fillRoundedRectangle (r, 3.0f);
            g.setColour (juce::Colours::white.withAlpha (0.9f));
            g.setFont (uiFont (timelineTextHeight));
            g.drawText (TRANS ("Recording"), r.reduced (4.0f, 0.0f).toNearestInt(), juce::Justification::centredLeft);
        }

        paintRowButton (g, row);

        if (isRowExpanded (row))
            paintAutomationLane (g, row, generator, rowColour);
    }

    // On top of the clip beside it, which is where it is grabbed.
    if (isTouchUi && ! rackMode)
        if (const auto clip = fingerGripClip())
            fingerreach::paintGrip (g, *clip);

    // ghost of the bar the paint tool would fill, so the tool's effect is
    // visible before committing to it
    // On a video track's row it is the flipbook it would make, labelled (on
    // any other visual row, its clip),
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

    if (const auto* flipbook = dragAs<FlipbookDrag>(); flipbook != nullptr && flipbook->row >= 0 && flipbook->row < numRows)
    {
        const auto [lo, hi] = flipbookRange (song.getGenerator (flipbook->row), flipbook->anchor,
                                             xToBeat (lastMousePosition.x), flipbook->dragged);
        if (hi - lo > beatTolerance)
            drawGhost (slotBounds (flipbook->row, lo, hi - lo), song.getGenerator (flipbook->row).showsPictures());
    }
    else if (tool == Tool::paint && mouseIsOver && ! isDragging()
            && hoverRow >= 0 && hoverRow < numRows)
    {
        auto generator = song.getGenerator (hoverRow);

        if (generator.isVisual())
        {
            if (isRangeFree (generator, hoverStartBeats, fineStep()))
            {
                const auto [lo, hi] = flipbookRange (generator, hoverStartBeats, hoverStartBeats, false);
                drawGhost (slotBounds (hoverRow, lo, hi - lo), generator.showsPictures());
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

        g.setColour (palette::strongAccent().withAlpha (0.20f));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (palette::strongAccent());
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
    // NOLINTNEXTLINE(bugprone-swapped-arguments): drawVerticalLine (int x, float top, float bottom), as written.
    g.drawVerticalLine ((int) beatToX (playheadBeats), (float) headerHeight(), (float) getHeight());

    // Rubber band over the grid but under the header, so a band dragged up
    // into the ruler does not paint over it.
    if (const auto* band = dragAs<RubberBandDrag>(); band != nullptr && ! band->band.isEmpty())
    {
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.fillRect (band->band);
        g.setColour (juce::Colours::white.withAlpha (0.5f));
        g.drawRect (band->band, 1.0f);
    }

    // The empty bar a finger is held on.
    if (! heldBar.isEmpty())
    {
        g.setColour (palette::strongAccent().withAlpha (0.20f));
        g.fillRoundedRectangle (heldBar, 3.0f);
        g.setColour (palette::strongAccent());
        g.drawRoundedRectangle (heldBar, 3.0f, 1.4f);
    }

    // While a pattern clip's edge is dragged, the length being set is the
    // pattern's, and every placement that follows it changes too -- possibly
    // far off screen. Each one in view is outlined, and a tag at the grabbed
    // edge says how many there are, so the drag cannot be mistaken for
    // trimming the one clip under the pointer (Cmd+drag does that).
    const auto* edge = dragAs<PatternLengthDrag>();

    if (edge == nullptr && lengthGesture)
        edge = std::get_if<PatternLengthDrag> (&lengthGesture->edge);

    if (edge != nullptr && edge->clip.isValid() && ! edge->followers.empty())
        paintPatternLengthHint (g, *edge);

    // The value under the pointer while an automation point is dragged: the
    // readout is the only place the actual number shows, the curve itself is
    // only a shape.
    if (const auto* held = dragAs<AutoPointDrag>(); held != nullptr && held->point.isValid())
    {
        const model::AutomationPoint point (held->point);
        const auto curveArea = automationCurveBounds (held->row);

        if (! curveArea.isEmpty())
        {
            const auto x = beatToX (point.getBeat());
            const auto y = valueToLaneY (point.getValue(), held->info, curveArea);
            const auto text = held->info.label + ": " + formatAutoValue (point.getValue());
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
    paintHeaderCorner (g);
    paintMarkerLane (g);
    paintRuler (g);
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine ((int) header.getBottom() - 1, 0.0f, (float) getWidth());
}

} // namespace carve::app

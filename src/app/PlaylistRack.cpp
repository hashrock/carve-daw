// The rack: the playlist's Pattern mode, where each row shows the one pattern
// it would play on a loop instead of the arrangement. Drawing it, clicking a
// row's pattern and the menu that picks another.

#include "PlaylistComponent.h"
#include "PlaylistText.h"
#include "model/VisualSampler.h"

#include <algorithm>
#include <cmath>

namespace carve::app
{

using playlisttext::timelineTextHeight;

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
        if (! pattern && ! backingButtonBounds (row).isEmpty())
        {
            paintBackingButton (g, row);
            continue;
        }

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

    paintHeaderCorner (g);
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

    if (! e.mods.isPopupMenu() && beginVolumeDrag (e))
        return;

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

} // namespace carve::app

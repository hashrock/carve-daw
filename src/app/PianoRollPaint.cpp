// Drawing the piano roll: the grid and bar lines, the keyboard or drum map
// down the side, the notes, and the cursor each spot asks for.

#include "PianoRollComponent.h"
#include "PianoRollDrawing.h"
#include "Fonts.h"
#include "base/PerfProbe.h"

#include <algorithm>
#include <cmath>

namespace carve::app
{

namespace
{
    bool isBlackKey (int pitch)
    {
        const int n = pitch % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    }

    using pianoroll::isMultipleOf;
    using pianoroll::noteColour;

    // How a note's velocity is read off its colour.
    //
    // Brightness alone could not do it. The floor is pinned by the grid the
    // note is drawn on -- go much below the grid's own brightness and a quiet
    // note stops being visible at all -- which leaves under a factor of two to
    // spread the whole velocity range over, and real music spends most of its
    // time in the top half of that range. Two shades of the same orange, a few
    // percent apart, is what the velocity lane was added to work around.
    //
    // So saturation carries the difference instead, with brightness only
    // helping: a quiet note is washed out and a loud one is vivid, which reads
    // at a glance and at any size. The velocity lane is still where a value is
    // *edited*; this is only meant to say loud from quiet on the grid.
    juce::Colour noteColourFor (int velocity)
    {
        // Normalised over the velocities a note may actually hold (1..127, as
        // 0 is a note-off), so the quietest possible note sits at the bottom
        // of the ramp rather than a hundredth of the way up it.
        const auto v = juce::jlimit (0.0f, 1.0f,
                                     (float) (velocity - model::Note::quietestVelocity)
                                         / (float) (model::Note::loudestVelocity - model::Note::quietestVelocity));

        // A quiet note is never more vivid or brighter than a loud one, which
        // the floors would make it for a grey or a dark accent.
        const auto loud = noteColour();
        const auto saturation = loud.getSaturation(), brightness = loud.getBrightness();

        return loud.withSaturation (juce::jmap (v, juce::jmin (0.20f, saturation), saturation))
                   .withBrightness (juce::jmap (v, juce::jmin (0.60f, brightness), brightness));
    }
} // namespace

//==============================================================================
void PianoRollComponent::paint (juce::Graphics& g)
{
    carve::perf::Scope perfProbe ("roll.paint");
    g.fillAll (juce::Colour (0xff232327));

    const auto lengthBeats = getLengthBeats();
    const auto gridRight = beatToX (lengthBeats);

    // rows
    for (int pitch = lowestPitch; pitch <= highestPitch; ++pitch)
    {
        const auto y = pitchToY (pitch);

        if (! drumMap.empty())
        {
            // With a drum map the black keys mean nothing -- the rows are
            // sounds, not a scale -- so what is shaded instead is every lane
            // that has nothing on it. What is left lit is what can be played.
            const auto row = drumMap.find (pitch);
            const auto playable = row != drumMap.end() && row->second.assigned;

            if (! playable)
            {
                g.setColour (juce::Colour (0xff18181c));
                g.fillRect ((float) getKeyboardWidth(), y, gridRight - (float) getKeyboardWidth(), (float) getRowHeight());
            }
        }
        else if (isBlackKey (pitch))
        {
            g.setColour (juce::Colour (0xff1c1c20));
            g.fillRect ((float) getKeyboardWidth(), y, gridRight - (float) getKeyboardWidth(), (float) getRowHeight());
        }
        if (pitch % 12 == 0)   // octave line above each C row
        {
            g.setColour (juce::Colour (0xff3a3a40));
            g.drawHorizontalLine ((int) y + getRowHeight(), (float) getKeyboardWidth(), gridRight);
        }
    }

    // Vertical grid, thinned as the zoom closes it up: the sub-grid goes as
    // soon as its lines are a few pixels apart and the beat lines follow, so
    // that what is left never merges into a solid block. Bars survive at every
    // zoom, because they are what the roll is read against.
    const bool drawSubGrid = gridBeats * pixelsPerBeat >= 5.0;
    const bool drawBeats = pixelsPerBeat >= 9.0;

    if (drawSubGrid)
    {
        // Stepped by index rather than by accumulating gridBeats so that a
        // triplet grid does not drift across a long pattern. Whole beats are
        // skipped here because the pass below draws them in their own colour.
        const int numGridLines = (int) std::floor (lengthBeats / gridBeats + 1.0e-9);
        g.setColour (juce::Colour (0xff2c2c31));

        for (int i = 0; i <= numGridLines; ++i)
        {
            const double beat = (double) i * gridBeats;
            if (! isMultipleOf (beat, 1.0))
                g.drawVerticalLine ((int) beatToX (beat), 0.0f, (float) getHeight());
        }
    }

    // Beats and bars are two passes rather than one, because a bar is not a
    // whole number of beats in every signature -- a 7/8 bar is three and a
    // half -- so a bar line does not have to land on one of these. Bars come
    // second so that they win wherever the two do coincide.
    const auto beatsPerBar = getBeatsPerBar();

    if (drawBeats)
    {
        g.setColour (juce::Colour (0xff3a3a40));

        for (int beat = 0; (double) beat <= lengthBeats; ++beat)
            if (! isMultipleOf ((double) beat, beatsPerBar))
                g.drawVerticalLine ((int) beatToX ((double) beat), 0.0f, (float) getHeight());
    }

    g.setColour (juce::Colour (0xff55555e));

    for (int bar = 0; (double) bar * beatsPerBar <= lengthBeats; ++bar)
        g.drawVerticalLine ((int) beatToX ((double) bar * beatsPerBar), 0.0f, (float) getHeight());

    // end of the pattern, which an off-grid length would otherwise not mark
    g.setColour (juce::Colour (0xff6a6a74));
    g.drawVerticalLine ((int) gridRight, 0.0f, (float) getHeight());

    // notes
    if (pattern)
    {
        const auto silentNotes = findSilentNotes();

        for (const auto& note : pattern->getNotes())
        {
            auto r = noteBounds (note).reduced (0.0f, 1.0f);
            const bool selected = isSelected (note.state);
            const bool silent = std::find (silentNotes.begin(), silentNotes.end(), note.state) != silentNotes.end();

            if (silent)
            {
                // Nothing to sing it with: dark, hatched, and outlined in red,
                // so it reads as a hole in the line rather than a note.
                g.setColour (juce::Colour (0xff3a2e31));
                g.fillRoundedRectangle (r, 2.0f);

                {
                    juce::Graphics::ScopedSaveState clip (g);
                    g.reduceClipRegion (r.getSmallestIntegerContainer());
                    g.setColour (juce::Colour (0xffe0604f).withAlpha (0.45f));

                    for (auto x = r.getX() - r.getHeight(); x < r.getRight(); x += 6.0f)
                        g.drawLine (x, r.getBottom(), x + r.getHeight(), r.getY(), 1.0f);
                }

                g.setColour (selected ? juce::Colours::white : juce::Colour (0xffe0604f));
                g.drawRoundedRectangle (r, 2.0f, selected ? 1.6f : 1.2f);
            }
            else
            {
                g.setColour (noteColourFor (note.getVelocity()).brighter (selected ? 0.4f : 0.0f));
                g.fillRoundedRectangle (r, 2.0f);
                g.setColour (selected ? juce::Colours::white : juce::Colours::black.withAlpha (0.4f));
                g.drawRoundedRectangle (r, 2.0f, selected ? 1.6f : 1.0f);
            }

            if (showsPlayModesFlag)
                paintPlayMode (g, note, r);

            // The lyric, or the default one dimmed: a note with nothing typed
            // still sings, and should say what.
            if (showsLyrics && r.getWidth() > 6.0f)
            {
                const auto lyric = shownLyricOf (note);
                g.setFont (uiFont (fonts::small));

                if (silent)
                    g.setColour (juce::Colour (0xffff8a7a).withAlpha (lyric.isNotEmpty() ? 1.0f : 0.6f));
                else
                    g.setColour (palette::inkOn (noteColourFor (note.getVelocity()), juce::Colours::black)
                                     .withAlpha (lyric.isNotEmpty() ? 0.85f : 0.35f));
                g.drawText (lyric.isNotEmpty() ? lyric : voice::lyrics::getDefaultLyric (lyricReading),
                            r.reduced (3.0f, 0.0f), juce::Justification::centredLeft, false);
            }
        }
    }

    if (showsTechniquesFlag)
        paintTechniques (g);

    paintSungPitch (g);

    if (dragMode == DragMode::rubberBand && ! rubberBand.isEmpty())
    {
        g.setColour (noteColour().withAlpha (0.15f));
        g.fillRect (rubberBand);
        g.setColour (noteColour().withAlpha (0.8f));
        g.drawRect (rubberBand, 1.0f);
    }

    if (isTouchUi)
        if (const auto note = noteWithGrip())
            fingerreach::paintGrip (g, noteBounds (*note).reduced (0.0f, 1.0f));

    // The empty cell a finger is held on.
    if (! heldCell.isEmpty())
    {
        g.setColour (noteColour().withAlpha (0.25f));
        g.fillRect (heldCell);
        g.setColour (noteColour());
        g.drawRect (heldCell, 1.5f);
    }

    // playhead, in the playlist's colour, drawn under the keyboard column so
    // it disappears behind it rather than crossing the key names
    if (playheadBeat && *playheadBeat >= 0.0 && *playheadBeat <= lengthBeats)
    {
        g.setColour (juce::Colours::orangered);
        g.drawVerticalLine ((int) beatToX (*playheadBeat), 0.0f, (float) getHeight());
    }

    // keyboard column -- or, for a drum generator, the names of its sounds
    for (int pitch = lowestPitch; pitch <= highestPitch; ++pitch)
    {
        const auto y = pitchToY (pitch);
        const auto row = drumMap.find (pitch);
        const auto named = row != drumMap.end();

        if (named)
        {
            // Lit for a sound that is there, dark for a pad waiting to be
            // filled: the same distinction the shading in the grid makes, so
            // the eye can start at either end.
            g.setColour (row->second.assigned ? juce::Colour (0xffd8d8dc) : juce::Colour (0xff34343a));
            g.fillRect (0.0f, y, (float) getKeyboardWidth() - 2.0f, (float) getRowHeight() - 0.5f);

            g.setColour (row->second.assigned ? juce::Colour (0xff2a2a2e) : juce::Colour (0xff6a6a74));
            g.setFont (uiFont (fonts::small));   // a lane is one row tall; drawFittedText shrinks what will not fit
            g.drawFittedText (row->second.name, 3, (int) y, getKeyboardWidth() - 6, getRowHeight(),
                              juce::Justification::centredLeft, 1, 0.7f);
            continue;
        }

        g.setColour (drumMap.empty() ? (isBlackKey (pitch) ? juce::Colour (0xff2a2a2e)
                                                           : juce::Colour (0xffd8d8dc))
                                     : juce::Colour (0xff232327));   // outside the kit
        g.fillRect (0.0f, y, (float) getKeyboardWidth() - 2.0f, (float) getRowHeight() - 0.5f);

        if (drumMap.empty() && pitch % 12 == 0)
        {
            g.setColour (juce::Colour (0xff707078));
            g.setFont (uiFont (fonts::small));
            g.drawText ("C" + juce::String (pitch / 12 - 1),
                        2, (int) y, getKeyboardWidth() - 8, getRowHeight(), juce::Justification::centredRight);
        }
    }
}

juce::MouseCursor PianoRollComponent::cursorFor (juce::Point<float> position,
                                                 const juce::ModifierKeys& mods) const
{
    // the keyboard column plays rather than edits
    if (position.x < (float) getKeyboardWidth())
        return juce::MouseCursor::PointingHandCursor;

    // an empty editor has nothing to edit
    if (! pattern)
        return juce::MouseCursor::NormalCursor;

    // Over notes sounding together the pen draws nothing; it only puts the
    // pitch back to rest there.
    if (singsPitch() && getEffectiveTool (mods) == Tool::pitch)
        return isInLineGap (xToBeat (position.x)) && ! isEraseGesture (mods) ? juce::MouseCursor::NormalCursor
                                                                                   : juce::MouseCursor::CrosshairCursor;

    if (isEraseGesture (mods))
        return juce::MouseCursor::CrosshairCursor;

    if (auto note = noteAt (position))
        return isOverResizeZone (*note, position) ? juce::MouseCursor::LeftRightResizeCursor
                                                  : juce::MouseCursor::DraggingHandCursor;

    // empty grid: the draw tool would add a note here, the select tool would
    // start a rubber band
    return getEffectiveTool (mods) == Tool::select ? juce::MouseCursor::CrosshairCursor
                                                : juce::MouseCursor::NormalCursor;
}

} // namespace carve::app

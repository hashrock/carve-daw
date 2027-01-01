// What a note carries beyond pitch and length, as the roll sets and shows it
// for the selection: play modes (retrigger, buzz, rolls), tuning, techniques
// and slides, and singing parameters, and the glyphs that mark them on notes.

#include "PianoRollComponent.h"
#include "PlayModeGlyphs.h"
#include "Fonts.h"

#include <algorithm>
#include <cmath>

namespace carve::app
{

void PianoRollComponent::setShowsPlayModes (bool shouldShow)
{
    if (showsPlayModesFlag != shouldShow)
    {
        showsPlayModesFlag = shouldShow;
        repaint();
    }
}

void PianoRollComponent::setShowsTechniques (bool shouldShow)
{
    if (showsTechniquesFlag != shouldShow)
    {
        showsTechniquesFlag = shouldShow;
        repaint();
    }
}

void PianoRollComponent::setTechnique (model::Note::Technique technique)
{
    techniqueBrush = technique;
    applyToSelection ([&] (model::Note& note) { note.setTechnique (technique, &undoManager); });
    repaint();
}

std::optional<model::Note::Technique> PianoRollComponent::getShownTechnique() const
{
    return shownSetting (techniqueBrush, [] (const model::Note& n) { return n.getTechnique(); });
}

void PianoRollComponent::setSlideLength (double beats)
{
    slideLengthBrush = beats;
    applyToSelection ([&] (model::Note& note) { note.setSlideLength (beats, &undoManager); });
    repaint();
}

void PianoRollComponent::setSlideOut (double signedBeats)
{
    slideOutBrush = signedBeats;
    applyToSelection ([&] (model::Note& note) { note.setSlideOut (signedBeats, &undoManager); });
    repaint();
}

std::optional<double> PianoRollComponent::getShownSlideOut() const
{
    const auto shown = shownSetting (juce::roundToInt (slideOutBrush * 1000.0),
                                     [] (const model::Note& n) { return juce::roundToInt (n.getSlideOut() * 1000.0); });

    if (! shown)
        return std::nullopt;

    return *shown / 1000.0;
}

std::optional<double> PianoRollComponent::getShownSlideLength() const
{
    // Compared as the steps they are, not as doubles straight off the tree.
    const auto shown = shownSetting (juce::roundToInt (slideLengthBrush * 1000.0),
                                     [] (const model::Note& n) { return juce::roundToInt (n.getSlideLength() * 1000.0); });

    if (! shown)
        return std::nullopt;

    return *shown / 1000.0;
}

// How each marked note is reached, drawn from the note before it -- the one
// that starts last before it does, which is the note the bass moves from:
// a slide is a line from that note's end into this one's start, a hammer-on
// or pull-off an arc over the join, a forced pluck a tick at the start.
void PianoRollComponent::paintTechniques (juce::Graphics& g) const
{
    if (! pattern)
        return;

    using T = model::Note::Technique;
    const auto notes = pattern->getNotes();
    const auto ink = juce::Colour (0xfff0f0f4);

    const auto mark = juce::Colour (0xff5fc4b8);
    const auto outline = juce::Colour (0xff1d1d22);

    // Slides out: from where the slide leaves, off the end of the note and
    // away, thinning as it goes -- into nothing, not to a note.
    for (const auto& note : notes)
    {
        const auto out = note.getSlideOut();

        if (std::abs (out) < 1.0e-9)
            continue;

        const auto r = noteBounds (note).reduced (0.0f, 1.0f);
        const auto end = note.getStart() + note.getLength();
        const auto leave = std::max (note.getStart(), end - std::abs (out));
        const auto rise = (out > 0.0 ? -1.0f : 1.0f) * juce::jmax (12.0f, 2.5f * r.getHeight());
        const juce::Point<float> from { beatToX (leave), r.getCentreY() }, to { r.getRight() + 6.0f, r.getCentreY() + rise };

        juce::Path line;
        line.startNewSubPath (from);
        line.quadraticTo ({ (from.x + to.x) * 0.5f, from.y }, to);

        g.setColour (outline);
        g.strokePath (line, juce::PathStrokeType (4.0f));
        g.setColour (mark);
        g.strokePath (line, juce::PathStrokeType (2.0f));
        g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre (from));

        const float dashes[] { 2.0f, 2.0f };
        g.setColour (mark.withAlpha (0.6f));
        g.drawDashedLine ({ to, to.translated (5.0f, rise * 0.3f) }, dashes, 2, 1.5f);
    }

    for (const auto& note : notes)
    {
        const auto technique = note.getTechnique();

        if (technique == T::automatic)
            continue;

        const auto r = noteBounds (note).reduced (0.0f, 1.0f);

        if (technique == T::pluck)
        {
            g.setColour (ink);
            g.drawLine (r.getX() + 2.0f, r.getY() - 3.0f, r.getX() + 2.0f, r.getBottom(), 2.0f);
            continue;
        }

        const model::Note* before = nullptr;

        for (const auto& other : notes)
            if (other.getStart() < note.getStart() - 1.0e-9
                 && (before == nullptr || other.getStart() > before->getStart()))
                before = &other;

        // From a little inside the end of the note before (notes that touch
        // would otherwise leave no line to see), into this one's start.
        const auto to = juce::Point<float> (r.getX() + 3.0f, r.getCentreY());
        juce::Point<float> from = to.translated (-16.0f, technique == T::slide ? r.getHeight() : 0.0f);

        if (before != nullptr)
        {
            const auto b = noteBounds (*before);
            from = { juce::jmax (b.getX() + 2.0f, juce::jmin (b.getRight(), to.x) - 16.0f), b.getCentreY() };
        }

        // Teal, outlined dark: the notes themselves are the accent colour.

        // A slide is drawn as the pitch it takes: leaving the note before at
        // its pitch, the slide's length ahead of this note, and arriving at
        // this note's pitch on its beat.
        if (technique == T::slide && before != nullptr)
        {
            const auto length = juce::jmin (note.getSlideLength(), note.getStart() - before->getStart());
            const juce::Point<float> leave { beatToX (note.getStart() - length), noteBounds (*before).getCentreY() },
                                     land { r.getX(), r.getCentreY() };

            juce::Path arrow;
            arrow.addArrow ({ leave, land }, 2.0f, 9.0f, 8.0f);
            g.setColour (outline);
            g.strokePath (arrow, juce::PathStrokeType (2.5f));
            g.setColour (mark);
            g.fillPath (arrow);
            g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre (leave));
            continue;
        }

        if (technique == T::slide)
        {
            g.setColour (outline);
            g.drawLine ({ from, to }, 4.5f);
            g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre (to));
            g.setColour (mark);
            g.drawLine ({ from, to }, 2.0f);
            g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre (to));
        }
        else
        {
            juce::Path arc;
            const auto lift = juce::jmax (8.0f, r.getHeight());
            arc.startNewSubPath (from);
            arc.quadraticTo ({ (from.x + to.x) * 0.5f, juce::jmin (from.y, to.y) - lift }, to);
            g.setColour (outline);
            g.strokePath (arc, juce::PathStrokeType (4.0f));
            g.setColour (mark);
            g.strokePath (arc, juce::PathStrokeType (1.8f));

            g.setFont (uiFont (fonts::small, juce::Font::bold));
            g.drawText (before != nullptr && before->getPitch() > note.getPitch() ? "P" : "H",
                        juce::Rectangle<float> (12.0f, 14.0f).withCentre ({ (from.x + to.x) * 0.5f,
                                                                           juce::jmin (from.y, to.y) - lift * 0.5f - 7.0f }),
                        juce::Justification::centred);
        }
    }
}

template <typename Value, typename Getter>
std::optional<Value> PianoRollComponent::shownSetting (Value brush, Getter get) const
{
    if (selectedNotes.empty())
        return brush;

    const Value first = get (model::Note (selectedNotes.front()));

    for (const auto& state : selectedNotes)
        if (get (model::Note (state)) != first)
            return std::nullopt;

    return first;
}

template <typename Setter>
void PianoRollComponent::applyToSelection (Setter set)
{
    if (! pattern || selectedNotes.empty())
        return;

    undoManager.beginNewTransaction();

    for (const auto& state : selectedNotes)
    {
        model::Note note (state);
        set (note);
    }
}

void PianoRollComponent::setPlayMode (model::Note::PlayMode mode)
{
    applyToSelection ([&] (model::Note& note) { note.setPlayMode (mode, &undoManager); });
}

void PianoRollComponent::setRetrigger (int divisionsPerBeat)
{
    applyToSelection ([&] (model::Note& note) { note.setRetrigger (divisionsPerBeat, &undoManager); });
}

void PianoRollComponent::setBuzzPitch (int midiNote)
{
    applyToSelection ([&] (model::Note& note) { note.setBuzzPitch (midiNote, &undoManager); });
}

void PianoRollComponent::setBuzzRamped (bool ramped)
{
    applyToSelection ([&] (model::Note& note) { note.setBuzzRamped (ramped, &undoManager); });
}

void PianoRollComponent::resetPlayModes()
{
    applyToSelection ([&] (model::Note& note)
    {
        note.setPlayMode (model::Note::PlayMode::forward, &undoManager);
        note.setRetrigger (0, &undoManager);
        note.setBuzzPitch (model::Note::defaultBuzzPitch, &undoManager);
        note.setBuzzRamped (false, &undoManager);
        note.setTune (0, &undoManager);
        note.setRollDynamics (model::Note::RollDynamics::flat, &undoManager);
        note.setRollStep (0, &undoManager);
    });
}

void PianoRollComponent::setTune (int semitones)
{
    applyToSelection ([&] (model::Note& note) { note.setTune (semitones, &undoManager); });
}

void PianoRollComponent::setRollDynamics (model::Note::RollDynamics dynamics)
{
    applyToSelection ([&] (model::Note& note) { note.setRollDynamics (dynamics, &undoManager); });
}

void PianoRollComponent::setRollStep (int semitones)
{
    applyToSelection ([&] (model::Note& note) { note.setRollStep (semitones, &undoManager); });
}

std::optional<int> PianoRollComponent::getShownRollStep() const
{
    return shownSetting (0, [] (const model::Note& n) { return n.getRollStep(); });
}

std::optional<int> PianoRollComponent::getShownTune() const
{
    return shownSetting (0, [] (const model::Note& n) { return n.getTune(); });
}

void PianoRollComponent::setSingParam (model::Note::SingParam param, int value)
{
    if (! pattern)
        return;

    for (const auto& state : selectedNotes)
    {
        model::Note note (state);

        if (note.getSingParam (param) != value)
            note.setSingParam (param, value, &undoManager);
    }
}

std::optional<int> PianoRollComponent::getShownSingParam (model::Note::SingParam param) const
{
    return shownSetting (0, [param] (const model::Note& n) { return n.getSingParam (param); });
}

void PianoRollComponent::setSingColour (const std::optional<juce::String>& name)
{
    applyToSelection ([&] (model::Note& note) { note.setSingColour (name, &undoManager); });
}

std::optional<std::optional<juce::String>> PianoRollComponent::getShownSingColour() const
{
    return shownSetting (std::optional<juce::String>(), [] (const model::Note& n) { return n.getSingColour(); });
}

std::optional<model::Note> PianoRollComponent::getSoleSelectedNote() const
{
    if (selectedNotes.size() != 1)
        return std::nullopt;

    return model::Note (selectedNotes.front());
}

std::optional<model::Note::RollDynamics> PianoRollComponent::getShownRollDynamics() const
{
    return shownSetting (model::Note::RollDynamics::flat, [] (const model::Note& n) { return n.getRollDynamics(); });
}

std::optional<model::Note::PlayMode> PianoRollComponent::getShownPlayMode() const
{
    return shownSetting (model::Note::PlayMode::forward, [] (const model::Note& n) { return n.getPlayMode(); });
}

std::optional<int> PianoRollComponent::getShownRetrigger() const
{
    return shownSetting (0, [] (const model::Note& n) { return n.getRetrigger(); });
}

std::optional<int> PianoRollComponent::getShownBuzzPitch() const
{
    return shownSetting (model::Note::defaultBuzzPitch, [] (const model::Note& n) { return n.getBuzzPitch(); });
}

std::optional<bool> PianoRollComponent::getShownBuzzRamped() const
{
    return shownSetting (false, [] (const model::Note& n) { return n.isBuzzRamped(); });
}

void PianoRollComponent::paintPlayMode (juce::Graphics& g, const model::Note& note, juce::Rectangle<float> r) const
{
    const auto ink = juce::Colours::black.withAlpha (0.7f);

    // The roll's restarts: a tick at each, after the first, which is the
    // note's own start -- rising from the bottom as far as that restart is
    // loud, so a crescendo is a ramp of ticks.
    if (const auto division = note.getRetrigger(); division > 0)
    {
        g.setColour (ink);

        const auto step = 1.0 / division;
        const auto count = juce::jmax (1, (int) std::ceil (note.getLength() / step - 1.0e-9));
        const auto velocity = juce::jmax (1, note.getVelocity());
        const auto full = r.getHeight() - 4.0f;

        for (int index = 1; index < count; ++index)
        {
            const auto x = beatToX (note.getStart() + index * step);
            const auto loudness = (float) model::Note::rollVelocity (velocity, note.getRollDynamics(), index, count) / (float) velocity;

            if (x > r.getX() + 1.0f && x < r.getRight() - 1.0f)
                g.drawVerticalLine ((int) x, r.getBottom() - 2.0f - full * loudness, r.getBottom() - 2.0f);
        }
    }

    // The tune, at the tail where it does not cover the mode's mark, and a
    // roll's climb after it: how far each restart moves on from the last.
    auto signedText = [] (int semitones) { return (semitones > 0 ? "+" : "") + juce::String (semitones); };
    const auto tune = note.getTune();
    const auto climb = note.getRetrigger() > 0 ? note.getRollStep() : 0;
    juce::StringArray tail;

    if (tune != 0)
        tail.add (signedText (tune));

    if (climb != 0)
        tail.add (TRANS ("<n>/hit").replace ("<n>", signedText (climb)));

    if (! tail.isEmpty() && r.getWidth() > (climb != 0 ? 48.0f : 26.0f))
    {
        g.setColour (ink);
        g.setFont (uiFont (fonts::small));
        g.drawText (tail.joinIntoString (" "), r.reduced (3.0f, 0.0f), juce::Justification::centredRight, false);
    }

    const auto mode = note.getPlayMode();

    if (mode == model::Note::PlayMode::forward || r.getWidth() < 8.0f)
        return;

    // A small glyph at the head of the note, in the first restart's span.
    const auto firstSpan = note.getRetrigger() > 0 ? juce::jmin (r.getWidth(), (float) (getPixelsPerBeat() / note.getRetrigger()))
                                                   : r.getWidth();
    auto box = r.withWidth (juce::jmin (firstSpan, 14.0f)).reduced (2.0f, 2.0f);
    box = box.withSizeKeepingCentre (box.getWidth(), juce::jmin (box.getHeight(), 10.0f));

    // A fade is drawn across the whole note -- the level at each moment, the
    // way a clip's fade is -- every other mode as its mark at the head.
    if (mode == model::Note::PlayMode::fadeIn || mode == model::Note::PlayMode::fadeOut)
    {
        const auto wedge = r.reduced (1.0f, 2.0f);
        const bool in = mode == model::Note::PlayMode::fadeIn;
        juce::Path fade;
        fade.startNewSubPath (wedge.getX(), wedge.getBottom());
        fade.lineTo (in ? wedge.getRight() : wedge.getX(), wedge.getY());
        fade.lineTo (wedge.getRight(), wedge.getBottom());
        fade.closeSubPath();
        g.setColour (ink.withMultipliedAlpha (0.25f));
        g.fillPath (fade);
        return;
    }

    playmode::drawGlyph (g, mode, box, note.isBuzzRamped(), ink);

    // A buzz says which note, where there is room for it.
    if (mode == model::Note::PlayMode::buzz && r.getWidth() > 40.0f)
    {
        g.setColour (ink);
        g.setFont (uiFont (fonts::small));
        g.drawText (juce::MidiMessage::getMidiNoteName (note.getBuzzPitch(), true, true, 3),
                    r.withTrimmedLeft (box.getRight() - r.getX() + 3.0f),
                    juce::Justification::centredLeft, false);
    }
}

} // namespace carve::app

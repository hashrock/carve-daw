#include "PhonemeBand.h"

#include "Fonts.h"
#include "model/Singing.h"

namespace carve::app
{

namespace
{
    using SingParam = model::Note::SingParam;

    constexpr float grabSlop = 4.0f;   // px either side of an edge

    const juce::Colour cvColour (0xff8fd6ff);   // the sung pitch's blue
    const juce::Colour vcColour (0xffe0a860);
}

PhonemeBand::PhonemeBand (PianoRollComponent& rollToEdit)
    : roll (rollToEdit)
{
    setOpaque (true);
}

void PhonemeBand::setBankSource (std::function<std::shared_ptr<const voice::Voicebank>()> source)
{
    getBank = std::move (source);
    repaint();
}

void PhonemeBand::setScrollOffset (int offsetX)
{
    if (offsetX != scrollOffset)
    {
        scrollOffset = offsetX;
        repaint();
    }
}

float PhonemeBand::originX() const
{
    return roll.beatToX (0.0) - (float) scrollOffset;
}

float PhonemeBand::xForMs (double noteStartBeat, double ms) const
{
    return roll.beatToX (noteStartBeat + ms / roll.getMsPerBeat()) - (float) scrollOffset;
}

double PhonemeBand::msAtX (double noteStartBeat, float x) const
{
    return (roll.xToBeat (x + (float) scrollOffset) - noteStartBeat) * roll.getMsPerBeat();
}

model::Note::SingParam PhonemeBand::paramOf (Edge edge)
{
    switch (edge)
    {
        case Edge::start:      return SingParam::preutter;
        case Edge::overlap:    return SingParam::overlap;
        case Edge::consonant:  return SingParam::consonant;
    }

    return SingParam::preutter;
}

// What the singer is told about a note (EditSync builds the same from the
// song): its neighbours straight before and after, and every offset.
std::vector<voice::arpasing::NotePhones> PhonemeBand::phonesFor (const voice::Voicebank& bank,
                                                                  const std::vector<model::Note>& ordered) const
{
    if (! bank.isArpasing())
        return {};

    const auto mpb = roll.getMsPerBeat();
    std::vector<voice::arpasing::SungNote> sung;

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& note = ordered[i];
        sung.push_back ({ note.getLyric(), note.getStart() * mpb, note.getLength() * mpb,
                          i > 0 && model::singing::followsOn (ordered[i - 1].getStart(), ordered[i - 1].getLength(), note.getStart()) });
    }

    return voice::arpasing::phonesFor (sung);
}

voice::utau::NoteInput PhonemeBand::inputFor (const std::vector<model::Note>& ordered, size_t i,
                                              const std::vector<voice::arpasing::NotePhones>& phones) const
{
    const auto mpb = roll.getMsPerBeat();
    const auto& note = ordered[i];

    auto timingOf = [] (const model::Note& n)
    {
        return voice::utau::Timing { n.getSingParam (SingParam::consonant), n.getSingParam (SingParam::preutter),
                                     n.getSingParam (SingParam::overlap) };
    };

    voice::utau::NoteInput input;
    input.lyric = note.getLyric();
    input.pitch = note.getPitch();
    input.lengthMs = note.getLength() * mpb;
    input.timing = timingOf (note);

    if (i > 0)
    {
        const auto& previous = ordered[i - 1];

        if (model::singing::followsOn (previous.getStart(), previous.getLength(), note.getStart()))
        {
            input.hasPrevious = true;
            input.previousLyric = previous.getLyric();
            input.previousLengthMs = previous.getLength() * mpb;
        }
    }

    if (i + 1 < ordered.size())
    {
        const auto& next = ordered[i + 1];

        if (model::singing::followsOn (note.getStart(), note.getLength(), next.getStart()))
        {
            input.hasNext = true;
            input.nextLyric = next.getLyric();
            input.nextPitch = next.getPitch();
            input.nextStartMs = (next.getStart() - note.getStart()) * mpb;
            input.nextTiming = timingOf (next);
        }
    }

    if (i < phones.size())
        input.phones = phones[i];

    return input;
}

std::vector<PhonemeBand::Shown> PhonemeBand::layOut() const
{
    std::vector<Shown> shown;
    const auto bank = getBank ? getBank() : nullptr;

    if (bank == nullptr)
        return shown;

    const auto ordered = model::singing::inSingingOrder (roll.getNotes());
    const auto phones = phonesFor (*bank, ordered);

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto layout = voice::utau::layoutNote (*bank, inputFor (ordered, i, phones));
        const auto start = ordered[i].getStart();

        // An English step's alias is its two sounds and the register's
        // suffix from prefix.map ("hh ahA3"): the sounds are what is shown.
        auto labelOf = [english = bank->isArpasing()] (const voice::utau::Part& part)
        {
            auto alias = part.entry.alias;

            if (english)
                for (int length = 3; length >= 2; --length)
                    if (alias.length() > length && juce::CharacterFunctions::isUpperCase (alias[alias.length() - length])
                         && voice::midiNoteFromName (alias.getLastCharacters (length)) >= 0)
                        return alias.dropLastCharacters (length);

            return alias;
        };

        if (layout.main)
            shown.push_back ({ ordered[i], start, false, false, true, *layout.main, labelOf (*layout.main) });

        if (layout.vc)
            shown.push_back ({ ordered[i], start, true, true, false, *layout.vc, labelOf (*layout.vc) });

        for (size_t k = 0; k < layout.more.size(); ++k)
            shown.push_back ({ ordered[i], start, false, k % 2 == 0, false, layout.more[k], labelOf (layout.more[k]) });
    }

    return shown;
}

std::optional<int> PhonemeBand::valueFor (const model::Note& note, Edge edge, double targetMs, int current) const
{
    const auto bank = getBank ? getBank() : nullptr;

    if (bank == nullptr)
        return std::nullopt;

    const auto ordered = model::singing::inSingingOrder (roll.getNotes());
    const auto it = std::find_if (ordered.begin(), ordered.end(),
                                  [&] (const model::Note& n) { return n.state == note.state; });

    if (it == ordered.end())
        return std::nullopt;

    auto input = inputFor (ordered, (size_t) (it - ordered.begin()), phonesFor (*bank, ordered));
    const auto param = paramOf (edge);
    std::optional<int> best;
    double bestDistance = 0.0;

    // Every value the offset can take, laid out: cheap (a few map lookups
    // each), and right whatever the at-most-half rule does to the edge.
    for (int value = model::Note::minSingParam (param); value <= model::Note::maxSingParam (param); ++value)
    {
        switch (param)
        {
            case SingParam::preutter:   input.timing.preutterMs = value; break;
            case SingParam::overlap:    input.timing.overlapMs = value; break;
            case SingParam::consonant:  input.timing.consonant = value; break;
            case SingParam::vibrato:
            case SingParam::portamento: break;
        }

        const auto layout = voice::utau::layoutNote (*bank, input);

        if (! layout.main)
            return std::nullopt;

        const auto& part = *layout.main;
        const auto at = edge == Edge::start   ? part.startMs()
                      : edge == Edge::overlap ? part.startMs() + juce::jmax (0.0, part.overlapMs)
                                              : part.consonantEndMs();
        const auto distance = std::abs (at - targetMs);

        if (! best || distance < bestDistance - 0.25)
        {
            best = value;
            bestDistance = distance;
        }
        else if (distance < bestDistance + 0.25 && std::abs (value - current) < std::abs (*best - current))
        {
            best = value;
            bestDistance = juce::jmin (bestDistance, distance);
        }
    }

    return best;
}

std::optional<PhonemeBand::Grab> PhonemeBand::grabAt (juce::Point<float> position) const
{
    if (position.x < originX())
        return std::nullopt;

    std::optional<Grab> found;
    auto nearest = grabSlop;

    for (const auto& s : layOut())
    {
        if (! s.editable)
            continue;   // a VC is placed by the next note, an English step by its word

        auto consider = [&] (Edge edge, double ms)
        {
            const auto d = std::abs (xForMs (s.noteStartBeat, ms) - position.x);

            if (d <= nearest)
            {
                nearest = d;
                found = Grab { s.note.state, edge };
            }
        };

        consider (Edge::start, s.part.startMs());
        consider (Edge::consonant, s.part.consonantEndMs());

        // The ramp's top sits in the upper half, so it can be told from the
        // start when the overlap is small.
        if (position.y < (float) (getHeight() - 17) * 0.5f + 2.5f)
            consider (Edge::overlap, s.part.startMs() + juce::jmax (0.0, s.part.overlapMs));
    }

    return found;
}

void PhonemeBand::paint (juce::Graphics& g)
{
    const auto width = (float) getWidth();
    const auto height = (float) getHeight();
    const auto origin = originX();

    g.fillAll (juce::Colour (0xff1b1b20));
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine (0, 0.0f, width);

    // The notes' own recordings above; a CVVC bank's VC parts, which
    // overlap them, in a row of their own below.
    const auto cvTop = 5.0f, cvBottom = height - 17.0f;
    const auto vcTop = height - 15.0f, vcBottom = height - 3.0f;
    const auto shown = layOut();

    // Where each note starts: what the sounds are placed around.
    g.setColour (juce::Colour (0xff34343b));

    for (const auto& s : shown)
        if (s.editable)
            if (const auto x = xForMs (s.noteStartBeat, 0.0); x >= origin && x <= width)
                g.drawVerticalLine ((int) x, 1.0f, height);

    g.setFont (uiFont (fonts::small));

    for (const auto& s : shown)
    {
        const auto& part = s.part;
        const auto x0 = xForMs (s.noteStartBeat, part.startMs());
        const auto x1 = xForMs (s.noteStartBeat, juce::jmax (part.startMs(), part.endMs));

        if (x1 < origin || x0 > width)
            continue;

        const auto rampEnd = xForMs (s.noteStartBeat, part.startMs() + juce::jmax (0.0, part.overlapMs));
        const auto fadeStart = xForMs (s.noteStartBeat, part.endMs - juce::jmax (0.0, part.fadeOutMs));
        const auto consonantEnd = juce::jlimit (x0, x1, xForMs (s.noteStartBeat, part.consonantEndMs()));
        const auto colour = s.isVC ? vcColour : cvColour;
        const auto top = s.lower ? vcTop : cvTop, bottom = s.lower ? vcBottom : cvBottom;

        // Its level: in over the overlap, out under the next sound's head.
        juce::Path envelope;
        envelope.startNewSubPath (x0, bottom);
        envelope.lineTo (juce::jmin (rampEnd, x1), top);
        envelope.lineTo (juce::jmax (juce::jmin (rampEnd, x1), fadeStart), top);
        envelope.lineTo (x1, bottom);
        envelope.closeSubPath();

        g.saveState();
        g.reduceClipRegion (juce::Rectangle<float>::leftTopRightBottom (juce::jmax (origin, x0), 0.0f, consonantEnd, height).toNearestInt());
        g.setColour (colour.withAlpha (0.45f));
        g.fillPath (envelope);
        g.restoreState();

        g.saveState();
        g.reduceClipRegion (juce::Rectangle<float>::leftTopRightBottom (juce::jmax (origin, consonantEnd), 0.0f, x1, height).toNearestInt());
        g.setColour (colour.withAlpha (0.2f));
        g.fillPath (envelope);
        g.restoreState();

        g.setColour (colour.withAlpha (0.8f));
        g.strokePath (envelope, juce::PathStrokeType (1.0f));

        // The edges that can be taken hold of, brighter under the pointer.
        if (s.editable)
        {
            auto edgeLine = [&] (Edge edge, float x, float y0, float y1)
            {
                const auto active = (dragging && dragging->note == s.note.state && dragging->edge == edge)
                                    || (! dragging && hovered && hovered->note == s.note.state && hovered->edge == edge);
                g.setColour (active ? juce::Colours::white : colour.withAlpha (0.6f));
                g.drawLine (x, y0, x, y1, active ? 2.0f : 1.0f);
            };

            edgeLine (Edge::consonant, consonantEnd, top, bottom);
            edgeLine (Edge::start, x0, top + (bottom - top) * 0.5f, bottom);

            if (rampEnd > x0 + 1.0f)
                edgeLine (Edge::overlap, rampEnd, top, top + (bottom - top) * 0.5f);
        }

        // The alias it sings, where there is room for it: from the note's
        // start for a note's own recording that starts on it (its lead-in is
        // crowded by the sound before), from its own start for the rest --
        // a VC, an English word's steps.
        const auto fromAnchor = ! s.lower && juce::exactlyEqual (part.anchorMs, 0.0);
        const auto anchorX = juce::jmax (origin, fromAnchor ? xForMs (s.noteStartBeat, part.anchorMs) : x0);

        if (const auto room = (int) (x1 - anchorX) - 4; room > 14)
        {
            g.setColour (juce::Colours::white.withAlpha (s.lower ? 0.75f : 0.9f));
            g.drawText (s.label, juce::Rectangle<float> (anchorX + 3.0f, top, (float) room, bottom - top).toNearestInt(),
                        juce::Justification::centredLeft, true);
        }
    }

    // The keyboard column: what the strip is, and what a drag is doing.
    g.setColour (juce::Colour (0xff1b1b20));
    g.fillRect (0.0f, 1.0f, juce::jmax (0.0f, origin), height - 1.0f);
    g.setColour (juce::Colour (0xff9a9aa2));
    g.setFont (uiFont (fonts::small));

    juce::String label ("Phon"), value;

    if (const auto grab = dragging ? dragging : hovered)
    {
        const model::Note note (grab->note);
        const auto param = paramOf (grab->edge);
        const auto v = note.getSingParam (param);
        label = grab->edge == Edge::start ? "Pre" : grab->edge == Edge::overlap ? "Ovl" : "Cons";
        value = param == SingParam::consonant ? lanes::describe (lanes::Kind::singConsonant, v)
                                              : (v > 0 ? "+" : "") + juce::String (v) + " ms";
    }

    if (origin > 8.0f)
    {
        auto area = juce::Rectangle<float> (4.0f, 0.0f, origin - 8.0f, height);

        if (value.isNotEmpty())
        {
            g.drawText (label, area.removeFromTop (height * 0.5f).toNearestInt(), juce::Justification::bottomLeft, true);
            g.setColour (juce::Colours::white);
            g.drawText (value, area.toNearestInt(), juce::Justification::topLeft, true);
        }
        else
        {
            g.drawText (label, area.toNearestInt(), juce::Justification::centredLeft, true);
        }
    }
}

void PhonemeBand::mouseMove (const juce::MouseEvent& e)
{
    const auto grab = grabAt (e.position);
    const auto changed = grab.has_value() != hovered.has_value()
                         || (grab && (grab->note != hovered->note || grab->edge != hovered->edge));
    hovered = grab;
    setMouseCursor (grab ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);

    if (changed)
        repaint();
}

void PhonemeBand::mouseExit (const juce::MouseEvent&)
{
    if (hovered && ! dragging)
    {
        hovered.reset();
        repaint();
    }
}

void PhonemeBand::mouseDown (const juce::MouseEvent& e)
{
    dragging = grabAt (e.position);

    if (dragging)
        roll.getUndoManager().beginNewTransaction();
}

void PhonemeBand::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging)
        return;

    model::Note note (dragging->note);

    if (! note.state.getParent().isValid())
    {
        dragging.reset();
        return;
    }

    const auto param = paramOf (dragging->edge);
    const auto current = note.getSingParam (param);

    if (const auto value = valueFor (note, dragging->edge, msAtX (note.getStart(), e.position.x), current);
        value && *value != current)
        note.setSingParam (param, *value, &roll.getUndoManager());

    repaint();
}

void PhonemeBand::mouseUp (const juce::MouseEvent& e)
{
    dragging.reset();
    mouseMove (e);
}

void PhonemeBand::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (const auto grab = grabAt (e.position))
    {
        roll.getUndoManager().beginNewTransaction();
        model::Note (grab->note).setSingParam (paramOf (grab->edge), 0, &roll.getUndoManager());
        repaint();
    }
}

} // namespace carve::app

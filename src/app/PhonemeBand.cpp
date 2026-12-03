#include "PhonemeBand.h"

#include "Fonts.h"
#include "PhonemeTimingEditor.h"
#include "model/Singing.h"

namespace carve::app
{

namespace
{
    using SingParam = model::Note::SingParam;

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
    const auto low = model::Note::minSingParam (param), high = model::Note::maxSingParam (param);
    std::vector<double> edgeAt;

    // Every value the offset can take, laid out: cheap (a few map lookups
    // each), and right whatever the at-most-half rule does to the edge.
    for (int value = low; value <= high; ++value)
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
        edgeAt.push_back (edge == Edge::start   ? part.startMs()
                          : edge == Edge::overlap ? part.startMs() + juce::jmax (0.0, part.overlapMs)
                                                  : part.consonantEndMs());
    }

    // Only the values the edge reaches by moving one way from where it is.
    // Past where the at-most-half rule takes hold, a longer preutterance
    // moves the sound's start back later again, so a place before that is
    // reached by two values far apart -- and the nearest of them would leap
    // from one to the other mid-drag, pulling the overlap and the consonant
    // with it. The edge stops at the turn instead.
    const auto at = [&] (int value) { return edgeAt[(size_t) (value - low)]; };
    const auto signOf = [] (double d) { return d > 1.0e-6 ? 1 : d < -1.0e-6 ? -1 : 0; };
    const auto from = juce::jlimit (low, high, current);

    auto runEnd = [&] (int step)
    {
        auto value = from;
        auto direction = 0;

        while (value + step >= low && value + step <= high)
        {
            const auto sign = signOf (at (value + step) - at (value)) * step;

            if (sign != 0 && direction != 0 && sign != direction)
                break;

            direction = direction != 0 ? direction : sign;
            value += step;
        }

        return std::pair { value, direction };
    };

    auto [first, downward] = runEnd (-1);
    auto [last, upward] = runEnd (1);

    // At the turn itself the two sides run opposite ways: the side the
    // target lies towards.
    if (downward != 0 && upward != 0 && downward != upward)
    {
        if (std::abs (at (first) - targetMs) < std::abs (at (last) - targetMs))
            last = from;
        else
            first = from;
    }

    std::optional<int> best;
    double bestDistance = 0.0;

    for (int value = first; value <= last; ++value)
    {
        const auto distance = std::abs (at (value) - targetMs);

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

std::optional<std::pair<juce::ValueTree, juce::Rectangle<float>>> PhonemeBand::soundAt (juce::Point<float> position) const
{
    if (position.x < originX())
        return std::nullopt;

    const auto height = (float) getHeight();
    const auto lowerRow = position.y >= height - 16.0f;
    std::optional<std::pair<juce::ValueTree, juce::Rectangle<float>>> found;

    for (const auto& s : layOut())
    {
        const auto x0 = xForMs (s.noteStartBeat, s.part.startMs());
        const auto x1 = xForMs (s.noteStartBeat, juce::jmax (s.part.startMs(), s.part.endMs));

        if (position.x < x0 || position.x > x1)
            continue;

        const auto area = s.lower ? juce::Rectangle<float>::leftTopRightBottom (x0, height - 15.0f, x1, height - 3.0f)
                                  : juce::Rectangle<float>::leftTopRightBottom (x0, 5.0f, x1, height - 17.0f);

        // The row under the pointer first; the note's own sound wins its
        // lead-in, where the sound before still fades out.
        if (s.lower == lowerRow && (! found || s.editable))
            found = std::pair { s.note.state, area };
        else if (! found)
            found = std::pair { s.note.state, area };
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

        // The note under the pointer: a click opens its timing.
        if (hovered.isValid() && s.note.state == hovered)
        {
            g.setColour (juce::Colours::white.withAlpha (0.9f));
            g.strokePath (envelope, juce::PathStrokeType (1.5f));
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

    if (origin > 8.0f)
        g.drawText ("Phon", juce::Rectangle<float> (4.0f, 0.0f, origin - 8.0f, height).toNearestInt(),
                    juce::Justification::centredLeft, true);
}

void PhonemeBand::mouseMove (const juce::MouseEvent& e)
{
    const auto sound = soundAt (e.position);
    const auto noteUnder = sound ? sound->first : juce::ValueTree();
    setMouseCursor (sound ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);

    if (noteUnder != hovered)
    {
        hovered = noteUnder;
        repaint();
    }
}

void PhonemeBand::mouseExit (const juce::MouseEvent&)
{
    if (hovered.isValid())
    {
        hovered = {};
        repaint();
    }
}

void PhonemeBand::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasDraggedSinceMouseDown() || e.mods.isPopupMenu())
        return;

    const auto sound = soundAt (e.position);

    if (! sound)
        return;

    roll.selectOnly (model::Note (sound->first));

    auto editor = std::make_unique<PhonemeTimingEditor> (*this, roll, sound->first);
    juce::CallOutBox::launchAsynchronously (std::move (editor), localAreaToGlobal (sound->second.toNearestInt()), nullptr);
}

} // namespace carve::app

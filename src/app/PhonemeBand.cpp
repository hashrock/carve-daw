#include "PhonemeBand.h"

#include "Fonts.h"
#include "model/Singing.h"
#include "voice/VocalScore.h"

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

void PhonemeBand::setBankSource (std::function<std::shared_ptr<const voice::Voicebank>()> source, std::function<juce::String()> voiceColour)
{
    getBank = std::move (source);
    getVoiceColour = std::move (voiceColour);
    repaint();
}

void PhonemeBand::setModelledSource (std::function<std::optional<ModelledVoice>()> source)
{
    getModelled = std::move (source);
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

// What the singer is told about a note (the sync builds the same from the
// song): the notes it carries on from and into (model::singing::linksOf),
// and every offset.
std::vector<voice::arpasing::NotePhones> PhonemeBand::phonesFor (const voice::Voicebank& bank,
                                                                  const std::vector<model::Note>& ordered,
                                                                  const std::vector<model::singing::Link>& links) const
{
    if (! bank.singsPhones())
        return {};

    const auto mpb = roll.getMsPerBeat();
    const auto voiceColour = voiceColourNow();
    std::vector<voice::arpasing::SungNote> sung;

    for (const auto& note : ordered)
        sung.push_back ({ note.getLyric(), note.getStart() * mpb, note.getLength() * mpb, false, note.getPitch(),
                         model::singing::colourOf (bank, note, voiceColour) });

    return model::singing::phonesFor (bank, sung, links);
}

voice::utau::NoteInput PhonemeBand::inputFor (const voice::Voicebank& bank, const std::vector<model::Note>& ordered,
                                              const std::vector<model::singing::Link>& links, size_t i,
                                              const std::vector<voice::arpasing::NotePhones>& phones) const
{
    const auto mpb = roll.getMsPerBeat();
    const auto& note = ordered[i];
    const auto voiceColour = voiceColourNow();

    auto timingOf = [] (const model::Note& n)
    {
        return voice::utau::Timing { n.getSingParam (SingParam::consonant), n.getSingParam (SingParam::preutter),
                                     n.getSingParam (SingParam::overlap) };
    };

    voice::utau::NoteInput input;
    input.lyric = note.getLyric();
    input.pitch = note.getPitch();
    input.colour = model::singing::colourOf (bank, note, voiceColour);
    input.lengthMs = note.getLength() * mpb;
    input.timing = timingOf (note);

    if (const auto from = links[i].previous)
    {
        const auto& previous = ordered[*from];
        input.hasPrevious = true;
        input.previousLyric = previous.getLyric();
        input.previousLengthMs = previous.getLength() * mpb;
    }

    if (const auto into = links[i].next)
    {
        const auto& next = ordered[*into];
        input.hasNext = true;
        input.nextLyric = next.getLyric();
        input.nextPitch = next.getPitch();
        input.nextColour = model::singing::colourOf (bank, next, voiceColour);
        input.nextStartMs = (next.getStart() - note.getStart()) * mpb;
        input.nextTiming = timingOf (next);
    }

    if (i < phones.size())
        input.phones = phones[i];

    return input;
}

std::vector<PhonemeBand::Shown> PhonemeBand::layOut() const
{
    if (getModelled)
        if (const auto voice = getModelled())
            return layOutModelled (*voice);

    std::vector<Shown> shown;
    const auto bank = bankNow();

    if (bank == nullptr)
        return shown;

    const auto ordered = model::singing::inSingingOrder (roll.getNotes());
    const auto links = model::singing::linksOf (ordered);
    const auto phones = phonesFor (*bank, ordered, links);

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto layout = voice::utau::layoutNote (*bank, inputFor (*bank, ordered, links, i, phones));
        const auto start = ordered[i].getStart();

        // An English or Korean step's alias is its two sounds and the register's
        // suffix from prefix.map ("hh ahA3"): the sounds are what is shown.
        auto labelOf = [steps = bank->singsPhones()] (const voice::utau::Part& part)
        {
            auto alias = part.entry.alias;

            if (steps)
                for (int length = 3; length >= 2; --length)
                    if (alias.length() > length && juce::CharacterFunctions::isUpperCase (alias[alias.length() - length])
                         && voice::midiNoteFromName (alias.getLastCharacters (length)) >= 0)
                        return alias.dropLastCharacters (length);

            return alias;
        };

        auto add = [&] (const voice::utau::Part& part, bool isVC, bool lower, bool editable)
        {
            Shown s { ordered[i], start, isVC, lower, editable, part, labelOf (part) };
            s.startMs = part.startMs();
            s.endMs = juce::jmax (part.startMs(), part.endMs);
            s.overlapMs = juce::jmax (0.0, part.overlapMs);
            s.fadeOutMs = juce::jmax (0.0, part.fadeOutMs);
            s.consonantEndMs = part.consonantEndMs();

            // From the note's start for a note's own recording that starts
            // on it (its lead-in is crowded by the sound before), from its
            // own start for the rest -- a VC, an English word's steps.
            s.labelMs = ! lower && juce::exactlyEqual (part.anchorMs, 0.0) ? part.anchorMs : s.startMs;
            shown.push_back (std::move (s));
        };

        if (layout.main)
            add (*layout.main, false, false, true);

        if (layout.vc)
            add (*layout.vc, true, true, false);

        for (size_t k = 0; k < layout.more.size(); ++k)
            add (layout.more[k], false, k % 2 == 0, false);
    }

    return shown;
}

// The modelled singer's sounds, as the sync hands it the notes (seconds from
// the pattern's start, at the roll's tempo) and as it plans them.
std::vector<PhonemeBand::Shown> PhonemeBand::layOutModelled (const ModelledVoice& voice) const
{
    std::vector<Shown> shown;
    const auto mpb = roll.getMsPerBeat();
    const auto ordered = model::singing::inSingingOrder (roll.getNotes());
    std::vector<voice::vocal::PartNote> part;

    for (const auto& note : ordered)
        part.push_back ({ note.getStart() * mpb / 1000.0, note.getLength() * mpb / 1000.0, note.getPitch(),
                          note.getVelocity(), note.getLyric().toStdString() });

    // The pressure and the expression move no sound: any centre and strength do.
    const auto spans = voice::vocal::describePart (part, 60.0, 1.0, voice.speed, true);

    for (size_t i = 0; i < ordered.size() && i < spans.size(); ++i)
    {
        bool first = true;

        for (const auto& span : spans[i])
        {
            const auto consonant = span.kind == voice::vocal::PhoneSpan::Kind::consonant;
            Shown s { ordered[i], ordered[i].getStart(), consonant, consonant, false, std::nullopt, {} };
            s.editable = ! consonant && first;
            s.label = voice::vocal::phoneName (span, true);
            s.startMs = (span.start - part[i].start) * 1000.0;
            s.endMs = juce::jmax (s.startMs, (span.end - part[i].start) * 1000.0);
            s.consonantEndMs = consonant ? s.endMs : s.startMs;
            s.labelMs = s.startMs;

            if (! consonant)
                first = false;

            shown.push_back (std::move (s));
        }
    }

    return shown;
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
        const auto x0 = xForMs (s.noteStartBeat, s.startMs);
        const auto x1 = xForMs (s.noteStartBeat, s.endMs);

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
        const auto x0 = xForMs (s.noteStartBeat, s.startMs);
        const auto x1 = xForMs (s.noteStartBeat, s.endMs);

        if (x1 < origin || x0 > width)
            continue;

        const auto rampEnd = xForMs (s.noteStartBeat, s.startMs + s.overlapMs);
        const auto fadeStart = xForMs (s.noteStartBeat, s.endMs - s.fadeOutMs);
        const auto consonantEnd = juce::jlimit (x0, x1, xForMs (s.noteStartBeat, s.consonantEndMs));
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

        // What it sings, where there is room for it.
        const auto anchorX = juce::jmax (origin, xForMs (s.noteStartBeat, s.labelMs));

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
        g.drawText (TRANS ("Phon"), juce::Rectangle<float> (4.0f, 0.0f, origin - 8.0f, height).toNearestInt(),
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

    // Its timing is the roll's sing bar's to change (SingBar), which shows
    // the selection's.
    roll.selectOnly (model::Note (sound->first));
}

} // namespace carve::app

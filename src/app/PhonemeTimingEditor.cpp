#include "PhonemeTimingEditor.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include "Fonts.h"
#include "NoteLanes.h"

namespace carve::app
{

namespace
{
    using SingParam = model::Note::SingParam;
    using Edge = PhonemeBand::Edge;

    constexpr int width = 640, headerHeight = 30, soundsHeight = 40, waveHeight = 96, rowHeight = 24, gap = 6;
    constexpr int labelWidth = 92, valueWidth = 96, padding = 10;
    constexpr float handleSlop = 7.0f;

    const juce::Colour cvColour (0xff8fd6ff);   // the band's
    const juce::Colour vcColour (0xffe0a860);
    const juce::Colour background (0xff222227);
    const juce::Colour shortenedColour (0xffe0a24f);

    constexpr Edge edges[] = { Edge::start, Edge::overlap, Edge::consonant };

    // Whether Details is on: kept from one opening to the next.
    bool detailsShown = false;

    const char* nameOf (Edge edge)
    {
        switch (edge)
        {
            case Edge::start:      return "Timing";
            case Edge::overlap:    return "Overlap";
            case Edge::consonant:  return "Consonant";
        }

        return "";
    }

    juce::String describe (Edge edge, int value)
    {
        switch (edge)
        {
            case Edge::start:
                return value == 0 ? juce::String ("as recorded")
                                  : juce::String (std::abs (value)) + (value > 0 ? " ms earlier" : " ms later");

            case Edge::overlap:
                return value == 0 ? juce::String ("as recorded")
                                  : juce::String (std::abs (value)) + (value > 0 ? " ms more" : " ms less");

            case Edge::consonant:
                return lanes::describe (lanes::Kind::singConsonant, value);
        }

        return {};
    }

    // Where a recording's region ends, as the synthesis reads it
    // (VoiceSynth): the cutoff, and an English step's limit.
    double regionEndMs (const voice::OtoEntry& entry, double fileLengthMs)
    {
        const auto end = entry.cutoffMs < 0.0 ? entry.offsetMs - entry.cutoffMs : fileLengthMs - entry.cutoffMs;
        return entry.endLimitMs > 0.0 ? juce::jmin (end, entry.endLimitMs) : end;
    }
}

PhonemeTimingEditor::PhonemeTimingEditor (PhonemeBand& bandToEdit, PianoRollComponent& rollToEdit, const juce::ValueTree& noteToEdit)
    : band (bandToEdit), roll (rollToEdit), note (noteToEdit)
{
    note.addListener (this);

    resetButton.setTooltip ("Put the note's timing back as the voicebank has it");
    resetButton.onClick = [this] { reset (std::nullopt); };
    addAndMakeVisible (resetButton);

    detailsButton.setTooltip ("Also show Overlap: how far the sound fades in over the one before");
    detailsButton.setClickingTogglesState (true);
    detailsButton.setToggleState (detailsShown, juce::dontSendNotification);
    detailsButton.onClick = [this]
    {
        detailsShown = detailsButton.getToggleState();
        layOutRows();
    };
    addAndMakeVisible (detailsButton);

    // The time on show: the sound before and this note's own, with room to
    // move its edges, the same every time the editor opens on it.
    const auto sounds = placedSounds();

    if (const auto* own = ownOf (sounds))
    {
        // Wide enough for every place a handle can be dragged to: the
        // offsets' whole ranges, as asked, and the sound as it is sung.
        const auto& entry = own->part.entry;
        const auto timing = timingOf();
        auto earliest = own->part.startMs(), latest = own->part.consonantEndMs();

        for (const auto pre : { model::Note::minSingParam (SingParam::preutter), model::Note::maxSingParam (SingParam::preutter) })
            for (const auto consonant : { model::Note::minSingParam (SingParam::consonant), timing.consonant, model::Note::maxSingParam (SingParam::consonant) })
            {
                auto t = timing;
                t.preutterMs = pre;
                t.consonant = consonant;
                const auto e = voice::utau::askedEdges (entry, own->part.anchorMs, t);
                earliest = juce::jmin (earliest, e.startMs);
                const auto widestOverlap = entry.overlapMs * voice::utau::consonantStretchFor (consonant)
                                         + (double) model::Note::maxSingParam (SingParam::overlap);
                latest = juce::jmax (latest, e.consonantEndMs, e.startMs + widestOverlap);
            }

        fromMs = juce::jmin (-250.0, earliest - 30.0);
        toMs = juce::jmax (250.0, latest + 30.0);
        readRecording (own->part.entry);
    }

    layOutRows();
}

PhonemeTimingEditor::~PhonemeTimingEditor()
{
    note.removeListener (this);
}

std::vector<PhonemeTimingEditor::Placed> PhonemeTimingEditor::placedSounds() const
{
    std::vector<Placed> placed;

    if (! note.getParent().isValid())
        return placed;

    const model::Note own (note);
    const auto mpb = roll.getMsPerBeat();

    for (const auto& s : band.layOut())
        placed.push_back ({ s.part, (s.noteStartBeat - own.getStart()) * mpb, s.editable && s.note.state == note, s.lower, s.isVC, s.label });

    return placed;
}

const PhonemeTimingEditor::Placed* PhonemeTimingEditor::ownOf (const std::vector<Placed>& placed) const
{
    for (const auto& p : placed)
        if (p.own)
            return &p;

    return nullptr;
}

juce::Rectangle<float> PhonemeTimingEditor::timeline() const
{
    return getLocalBounds().toFloat().withTrimmedLeft ((float) (padding + labelWidth)).withTrimmedRight ((float) (padding + valueWidth));
}

juce::Rectangle<float> PhonemeTimingEditor::soundsArea() const
{
    return timeline().withY ((float) headerHeight).withHeight ((float) soundsHeight);
}

juce::Rectangle<float> PhonemeTimingEditor::waveArea() const
{
    return timeline().withY ((float) (headerHeight + soundsHeight + gap)).withHeight ((float) waveHeight);
}

std::vector<PhonemeTimingEditor::Edge> PhonemeTimingEditor::shownEdges() const
{
    const model::Note n (note);

    if (detailsShown || (note.getParent().isValid() && n.getSingParam (SingParam::overlap) != 0))
        return { Edge::start, Edge::overlap, Edge::consonant };

    return { Edge::start, Edge::consonant };
}

void PhonemeTimingEditor::layOutRows()
{
    // A CallOutBox follows its content's size.
    setSize (width, headerHeight + soundsHeight + gap + waveHeight + gap + rowHeight * (int) shownEdges().size() + padding);
    repaint();
}

juce::Rectangle<float> PhonemeTimingEditor::rowArea (Edge edge) const
{
    const auto shown = shownEdges();
    const auto index = (int) (std::find (shown.begin(), shown.end(), edge) - shown.begin());
    return timeline().withY ((float) (headerHeight + soundsHeight + gap + waveHeight + gap + rowHeight * index))
                     .withHeight ((float) rowHeight);
}

float PhonemeTimingEditor::xForMs (double ms) const
{
    const auto area = timeline();
    return area.getX() + (float) ((ms - fromMs) / (toMs - fromMs)) * area.getWidth();
}

double PhonemeTimingEditor::msAtX (float x) const
{
    const auto area = timeline();
    return fromMs + (double) ((x - area.getX()) / area.getWidth()) * (toMs - fromMs);
}

voice::utau::Timing PhonemeTimingEditor::timingOf() const
{
    const model::Note n (note);
    return { n.getSingParam (SingParam::consonant), n.getSingParam (SingParam::preutter), n.getSingParam (SingParam::overlap) };
}

voice::utau::AskedEdges PhonemeTimingEditor::askedOf (const voice::utau::Part& part) const
{
    return voice::utau::askedEdges (part.entry, part.anchorMs, timingOf());
}

double PhonemeTimingEditor::askedMs (const voice::utau::AskedEdges& asked, Edge edge)
{
    switch (edge)
    {
        case Edge::start:      return asked.startMs;
        case Edge::overlap:    return asked.overlapEndMs;
        case Edge::consonant:  return asked.consonantEndMs;
    }

    return 0.0;
}

double PhonemeTimingEditor::sungMs (const voice::utau::Part& part, Edge edge)
{
    switch (edge)
    {
        case Edge::start:      return part.startMs();
        case Edge::overlap:    return part.startMs() + juce::jmax (0.0, part.overlapMs);
        case Edge::consonant:  return part.consonantEndMs();
    }

    return 0.0;
}

void PhonemeTimingEditor::readRecording (const voice::OtoEntry& entry)
{
    auto stream = entry.file.createInputStream();

    if (stream == nullptr)
        return;   // WavAudioFormat would read from the null stream

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (stream.release(), true));

    if (reader == nullptr || reader->sampleRate <= 0.0)
        return;

    const auto fileLengthMs = 1000.0 * (double) reader->lengthInSamples / reader->sampleRate;
    const auto endMs = regionEndMs (entry, fileLengthMs);
    const auto start = juce::jlimit ((juce::int64) 0, reader->lengthInSamples, (juce::int64) (entry.offsetMs * 0.001 * reader->sampleRate));
    const auto end = juce::jlimit (start, reader->lengthInSamples, (juce::int64) (endMs * 0.001 * reader->sampleRate));

    juce::AudioBuffer<float> buffer ((int) reader->numChannels, (int) (end - start));
    reader->read (&buffer, 0, buffer.getNumSamples(), start, true, true);

    recording.file = entry.file;
    recording.offsetMs = entry.offsetMs;
    recording.endMs = endMs;
    recording.sampleRate = reader->sampleRate;
    recording.samples.assign ((size_t) buffer.getNumSamples(), 0.0f);

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            recording.samples[(size_t) i] += buffer.getSample (ch, i) / (float) buffer.getNumChannels();
}

void PhonemeTimingEditor::resized()
{
    resetButton.setBounds (getWidth() - padding - 64, 5, 64, 22);
    detailsButton.setBounds (resetButton.getX() - 72, 5, 66, 22);
}

void PhonemeTimingEditor::paint (juce::Graphics& g)
{
    g.fillAll (background);

    const auto sounds = placedSounds();
    const auto* own = ownOf (sounds);
    const model::Note shownNote (note);

    // What is being edited.
    g.setColour (juce::Colours::white);
    g.setFont (uiFont (fonts::normal, juce::Font::bold));
    const auto lyric = shownNote.getLyric().isNotEmpty() ? shownNote.getLyric() : model::Note::getDefaultLyric();
    auto header = juce::Rectangle<int> (padding, 0, width - padding * 2 - 144, headerHeight);
    g.drawText (lyric, header, juce::Justification::centredLeft, true);

    if (own == nullptr)
    {
        g.setColour (juce::Colours::white.withAlpha (0.6f));
        g.setFont (uiFont (fonts::small));
        g.drawText ("The voicebank has no recording for this note", getLocalBounds().withTrimmedTop (headerHeight),
                    juce::Justification::centred, true);
        return;
    }

    g.setColour (juce::Colours::white.withAlpha (0.55f));
    g.setFont (uiFont (fonts::small));
    g.drawText ("sings  " + own->label, header.withTrimmedLeft (juce::GlyphArrangement::getStringWidthInt (uiFont (fonts::normal, juce::Font::bold), lyric) + 14),
                juce::Justification::centredLeft, true);

    // Row names down the left.
    auto nameRow = [&] (juce::Rectangle<float> area, const juce::String& name, bool bright)
    {
        g.setColour (juce::Colours::white.withAlpha (bright ? 0.9f : 0.55f));
        g.drawText (name, juce::Rectangle<float> ((float) padding, area.getY(), (float) labelWidth - 6.0f, area.getHeight()).toNearestInt(),
                    juce::Justification::centredLeft, true);
    };

    nameRow (soundsArea(), "Sounds", false);
    nameRow (waveArea(), "Recording", false);

    const auto clip = timeline();
    const auto noteX = xForMs (0.0);

    // The sounds around the note, as the band draws them, larger: the one
    // before, which this one fades in over, and what follows.
    {
        g.saveState();
        g.reduceClipRegion (soundsArea().toNearestInt());
        const auto area = soundsArea();
        const auto rowH = area.getHeight() * 0.5f - 1.0f;

        for (const auto& p : sounds)
        {
            const auto x0 = xForMs (p.offsetMs + p.part.startMs());
            const auto x1 = xForMs (p.offsetMs + juce::jmax (p.part.startMs(), p.part.endMs));

            if (x1 < clip.getX() || x0 > clip.getRight())
                continue;

            const auto top = area.getY() + (p.lower ? rowH + 2.0f : 0.0f), bottom = top + rowH;
            const auto rampEnd = xForMs (p.offsetMs + p.part.startMs() + juce::jmax (0.0, p.part.overlapMs));
            const auto fadeStart = xForMs (p.offsetMs + p.part.endMs - juce::jmax (0.0, p.part.fadeOutMs));
            const auto colour = p.isVC ? vcColour : cvColour;

            juce::Path envelope;
            envelope.startNewSubPath (x0, bottom);
            envelope.lineTo (juce::jmin (rampEnd, x1), top);
            envelope.lineTo (juce::jmax (juce::jmin (rampEnd, x1), fadeStart), top);
            envelope.lineTo (x1, bottom);
            envelope.closeSubPath();

            g.setColour (colour.withAlpha (p.own ? 0.5f : 0.18f));
            g.fillPath (envelope);
            g.setColour (colour.withAlpha (p.own ? 1.0f : 0.5f));
            g.strokePath (envelope, juce::PathStrokeType (p.own ? 1.5f : 1.0f));

            g.setColour (juce::Colours::white.withAlpha (p.own ? 0.95f : 0.6f));
            g.drawText (p.label, juce::Rectangle<float> (juce::jmax (clip.getX(), x0) + 4.0f, top, juce::jmax (0.0f, x1 - x0 - 6.0f), rowH).toNearestInt(),
                        juce::Justification::centredLeft, true);
        }

        g.restoreState();
    }

    // The note's own recording, where the synthesis places it: entered later
    // when its preutterance was shortened, its consonant stretched by the
    // consonant velocity, its vowel as recorded.
    {
        const auto area = waveArea();
        g.setColour (juce::Colour (0xff1a1a1e));
        g.fillRoundedRectangle (area, 3.0f);

        const auto& part = own->part;
        const auto consonantEndX = xForMs (part.consonantEndMs());
        const auto startX = xForMs (part.startMs());

        g.setColour (cvColour.withAlpha (0.12f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (juce::jmax (area.getX(), startX), area.getY(),
                                                                juce::jlimit (area.getX(), area.getRight(), consonantEndX), area.getBottom()));

        if (! recording.samples.empty() && recording.file == part.entry.file)
        {
            const auto skipMs = juce::jmax (0.0, (part.askedPreutterMs - part.preutterMs) / part.stretch);
            const auto consonantMs = part.entry.consonantMs;

            // Output time to the recording's (ms from its offset).
            auto recordingMsAt = [&] (double outMs)
            {
                const auto into = outMs - part.startMs();
                const auto consonantOut = juce::jmax (0.0, consonantMs - skipMs) * part.stretch;
                return into < consonantOut ? skipMs + into / part.stretch : consonantMs + (into - consonantOut);
            };

            float peak = 1.0e-4f;

            for (auto s : recording.samples)
                peak = juce::jmax (peak, std::abs (s));

            const auto mid = area.getCentreY(), half = area.getHeight() * 0.46f / peak;
            const auto lastMs = 1000.0 * (double) recording.samples.size() / recording.sampleRate;
            g.setColour (cvColour.withAlpha (0.85f));

            for (auto x = juce::jmax (area.getX(), startX); x < juce::jmin (area.getRight(), xForMs (part.endMs)); x += 1.0f)
            {
                const auto a = recordingMsAt (msAtX (x)), b = recordingMsAt (msAtX (x + 1.0f));

                if (a >= lastMs)
                    break;

                const auto i0 = (size_t) juce::jmax (0.0, a * 0.001 * recording.sampleRate);
                const auto i1 = juce::jmin (recording.samples.size(), juce::jmax (i0 + 1, (size_t) (b * 0.001 * recording.sampleRate)));
                auto lo = 0.0f, hi = 0.0f;

                for (auto i = i0; i < i1; ++i)
                {
                    lo = juce::jmin (lo, recording.samples[i]);
                    hi = juce::jmax (hi, recording.samples[i]);
                }

                g.drawVerticalLine ((int) x, mid - hi * half, mid - lo * half + 1.0f);
            }
        }

        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.drawText ("consonant", juce::Rectangle<float> (juce::jmax (area.getX(), startX) + 4.0f, area.getY() + 2.0f, 80.0f, 14.0f).toNearestInt(),
                    juce::Justification::topLeft, false);

        if (consonantEndX + 50.0f < area.getRight())
            g.drawText ("vowel", juce::Rectangle<float> (consonantEndX + 4.0f, area.getY() + 2.0f, 60.0f, 14.0f).toNearestInt(),
                        juce::Justification::topLeft, false);
    }

    // The note's start: what everything is placed around.
    {
        const juce::Line<float> line (noteX, soundsArea().getY(), noteX, rowArea (Edge::consonant).getBottom());
        const float dashes[] = { 3.0f, 3.0f };
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        g.drawDashedLine (line, dashes, 2, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.5f));
        g.drawText ("note", juce::Rectangle<float> (noteX + 3.0f, waveArea().getBottom() - 15.0f, 40.0f, 14.0f).toNearestInt(),
                    juce::Justification::bottomLeft, false);
    }

    // A row an edge: a guide from where it is sung up to the waveform, a
    // handle where the note asks for it, and its value.
    const auto asked = askedOf (own->part);

    if (std::abs (asked.startMs - own->part.startMs()) > 0.5 || std::abs (asked.overlapEndMs - sungMs (own->part, Edge::overlap)) > 0.5)
    {
        g.setColour (shortenedColour);
        g.setFont (uiFont (fonts::small));
        g.drawText ("Squeezed: the note before is short",
                    juce::Rectangle<int> (padding, 0, width - padding * 2 - 148, headerHeight), juce::Justification::centredRight, true);
    }

    for (const auto edge : shownEdges())
    {
        const auto area = rowArea (edge);
        const auto active = dragging == edge || (! dragging && hovered == edge);
        const auto x = juce::jlimit (area.getX(), area.getRight(), xForMs (askedMs (asked, edge)));
        const auto sungX = juce::jlimit (area.getX(), area.getRight(), xForMs (sungMs (own->part, edge)));
        const auto param = PhonemeBand::paramOf (edge);
        const auto value = shownNote.getSingParam (param);

        nameRow (area, nameOf (edge), active);

        g.setColour (juce::Colour (0xff2c2c33));
        g.fillRoundedRectangle (area.reduced (0.0f, 9.0f), 2.0f);

        // Shortened by the rule: where the edge is sung, joined to the handle.
        if (std::abs (sungX - x) > 1.5f)
        {
            g.setColour (shortenedColour.withAlpha (0.55f));
            g.fillRect (juce::Rectangle<float>::leftTopRightBottom (juce::jmin (x, sungX), area.getCentreY() - 1.0f,
                                                                    juce::jmax (x, sungX), area.getCentreY() + 1.0f));
            g.setColour (shortenedColour);
            g.drawRoundedRectangle (juce::Rectangle<float> (8.0f, 12.0f).withCentre ({ sungX, area.getCentreY() }), 2.0f, 1.2f);
        }

        g.setColour ((active ? juce::Colours::white : cvColour).withAlpha (active ? 0.6f : 0.25f));
        g.drawVerticalLine ((int) sungX, waveArea().getY(), area.getY() + 4.0f);

        const auto handle = juce::Rectangle<float> (12.0f, 16.0f).withCentre ({ x, area.getCentreY() });
        g.setColour (active ? juce::Colours::white : (value != 0 ? cvColour : cvColour.withAlpha (0.7f)));
        g.fillRoundedRectangle (handle, 3.0f);

        const auto text = describe (edge, value);
        g.setColour (juce::Colours::white.withAlpha (value != 0 ? 0.95f : 0.45f));
        g.drawText (text, juce::Rectangle<float> (area.getRight() + 8.0f, area.getY(), (float) valueWidth - 8.0f, area.getHeight()).toNearestInt(),
                    juce::Justification::centredLeft, true);
    }
}

std::optional<PhonemeTimingEditor::Edge> PhonemeTimingEditor::edgeAt (juce::Point<float> position) const
{
    const auto sounds = placedSounds();
    const auto* own = ownOf (sounds);

    if (own == nullptr)
        return std::nullopt;

    for (const auto edge : shownEdges())
    {
        const auto area = rowArea (edge);

        if (position.y >= area.getY() && position.y < area.getBottom() && position.x >= area.getX() - handleSlop
            && position.x <= area.getRight() + handleSlop)
            return edge;   // anywhere along its row: the handle jumps to the pointer
    }

    return std::nullopt;
}

void PhonemeTimingEditor::edit (Edge edge, double targetMs)
{
    model::Note n (note);
    const auto sounds = placedSounds();
    const auto* own = ownOf (sounds);

    if (own == nullptr)
        return;

    const auto param = PhonemeBand::paramOf (edge);
    const auto low = model::Note::minSingParam (param), high = model::Note::maxSingParam (param);
    const auto current = n.getSingParam (param);
    const auto& entry = own->part.entry;
    const auto timing = timingOf();
    const auto stretch = voice::utau::consonantStretchFor (timing.consonant);
    auto value = current;

    // The offset that puts the edge, as asked, under the pointer: the other
    // two offsets stay as they are.
    switch (edge)
    {
        case Edge::start:
            value = juce::roundToInt ((own->part.anchorMs - targetMs) - entry.preutterMs * stretch);
            break;

        case Edge::overlap:
            value = juce::roundToInt ((targetMs - askedOf (own->part).startMs) - entry.overlapMs * stretch);
            break;

        case Edge::consonant:
        {
            // The stretch moves the start too (the preutterance is stretched
            // with it): the value whose end lands nearest.
            auto bestDistance = std::numeric_limits<double>::max();

            for (int v = low; v <= high; ++v)
            {
                auto t = timing;
                t.consonant = v;
                const auto distance = std::abs (voice::utau::askedEdges (entry, own->part.anchorMs, t).consonantEndMs - targetMs);

                if (distance < bestDistance - 1.0e-6 || (distance < bestDistance + 1.0e-6 && std::abs (v - current) < std::abs (value - current)))
                {
                    bestDistance = juce::jmin (bestDistance, distance);
                    value = v;
                }
            }

            break;
        }
    }

    value = juce::jlimit (low, high, value);

    if (value != current)
    {
        n.setSingParam (param, value, &roll.getUndoManager());
        band.repaint();
    }

    repaint();
}

void PhonemeTimingEditor::reset (std::optional<Edge> only)
{
    if (! note.getParent().isValid())
        return;

    model::Note n (note);
    roll.getUndoManager().beginNewTransaction();

    for (const auto edge : edges)
        if (! only || *only == edge)
            n.setSingParam (PhonemeBand::paramOf (edge), 0, &roll.getUndoManager());

    band.repaint();
    repaint();
}

void PhonemeTimingEditor::mouseMove (const juce::MouseEvent& e)
{
    const auto edge = edgeAt (e.position);

    if (edge != hovered)
    {
        hovered = edge;
        setMouseCursor (edge ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void PhonemeTimingEditor::mouseExit (const juce::MouseEvent&)
{
    if (hovered && ! dragging)
    {
        hovered.reset();
        repaint();
    }
}

void PhonemeTimingEditor::mouseDown (const juce::MouseEvent& e)
{
    dragging = edgeAt (e.position);
    grabOffsetMs = 0.0;

    if (! dragging)
        return;

    roll.getUndoManager().beginNewTransaction();
    const auto sounds = placedSounds();

    // Taken by the handle, it moves with the pointer from there; anywhere
    // else along its row, it comes to the pointer.
    if (const auto* own = ownOf (sounds))
    {
        const auto handleMs = askedMs (askedOf (own->part), *dragging);

        if (std::abs (xForMs (handleMs) - e.position.x) <= handleSlop)
        {
            grabOffsetMs = handleMs - msAtX (e.position.x);
            return;
        }
    }

    edit (*dragging, msAtX (e.position.x));
}

void PhonemeTimingEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging)
        edit (*dragging, msAtX (e.position.x) + grabOffsetMs);
}

void PhonemeTimingEditor::mouseUp (const juce::MouseEvent& e)
{
    dragging.reset();
    mouseMove (e);
}

void PhonemeTimingEditor::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (const auto edge = edgeAt (e.position))
        reset (edge);
}

} // namespace carve::app

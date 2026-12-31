#include "SingerSwap.h"

#include <algorithm>
#include <cmath>

#include "voice/VocalScore.h"
#include "voice/Voicebank.h"

namespace carve::model::singing
{

using voice::lyrics::Reading;

namespace
{
    // ー, the wave dashes typed for it, and romaji's "-".
    bool isLongMark (juce::juce_wchar c)  { return c == 0x30fc || c == 0x301c || c == 0xff5e || c == '-'; }

    bool singsSomething (const juce::String& lyric)  { return ! voice::vocal::parseLyrics (lyric.toStdString()).empty(); }

    // What one new note sings, and how many of the old one's shares it lasts.
    struct Part
    {
        juce::String lyric;
        int shares = 1;
    };

    std::vector<Part> partsOf (const juce::String& lyric)
    {
        std::vector<Part> parts;
        juce::String run;

        auto flush = [&]
        {
            for (const auto& unit : voice::lyrics::split (run, Reading::voicebank))
                if (singsSomething (unit))   // the modelled singer passed over the rest
                    parts.push_back ({ unit });

            run.clear();
        };

        for (auto c : lyric)
        {
            if (! isLongMark (c))
            {
                run += juce::String::charToString (c);
                continue;
            }

            flush();

            if (! parts.empty())
                ++parts.back().shares;
        }

        flush();
        return parts;
    }

    void giveEachMoraANote (Pattern pattern, juce::UndoManager* um)
    {
        const auto notes = inSingingOrder (pattern.getNotes());
        const auto links = linksOf (notes);
        std::vector<juce::String> endsOn (notes.size());   // the last thing each note sings, for a ー after it

        for (size_t i = 0; i < notes.size(); ++i)
        {
            auto note = notes[i];
            const auto lyric = note.getLyric();
            endsOn[i] = lyric.isEmpty() ? Note::getDefaultLyric() : lyric;

            if (lyric.isEmpty())
                continue;

            const auto parts = partsOf (lyric);

            if (parts.empty())
            {
                if (isLongMark (lyric[0]) && links[i].previous)   // with no parts, there is nothing else in it to sing
                {
                    // split writes a ー after a syllable as that one's vowel.
                    const auto held = voice::lyrics::split (endsOn[*links[i].previous] + juce::String::charToString (0x30fc),
                                                            Reading::voicebank);
                    endsOn[i] = held.back();
                    note.setLyric (held.back(), um);
                }

                continue;
            }

            endsOn[i] = parts.back().lyric;

            // One mora, however it is spelled: a voicebank reads it too.
            if (parts.size() == 1 && parts[0].shares == 1)
                continue;

            int shares = 0;

            for (const auto& part : parts)
                shares += part.shares;

            const auto start = note.getStart(), share = note.getLength() / shares;
            int at = parts[0].shares;

            for (size_t k = 1; k < parts.size(); ++k)
            {
                auto added = pattern.addNote (start + at * share, parts[k].shares * share, note.getPitch(), note.getVelocity(), um);
                added.copyExtrasFrom (note.state, um);
                added.setLyric (parts[k].lyric, um);
                at += parts[k].shares;
            }

            note.setLength (parts[0].shares * share, um);
            note.setLyric (parts[0].lyric, um);
        }
    }

    void dropConnectedAliases (const Pattern& pattern, juce::UndoManager* um)
    {
        for (auto note : pattern.getNotes())
            if (const auto lyric = note.getLyric(); lyric.containsChar (' '))
                if (const auto sung = lyric.fromLastOccurrenceOf (" ", false, false); singsSomething (sung))
                    note.setLyric (sung, um);
    }
}

void refitLyrics (Pattern pattern, Reading from, Reading to, juce::UndoManager* um)
{
    if (from == Reading::modelled && to == Reading::voicebank)
        giveEachMoraANote (std::move (pattern), um);
    else if (from == Reading::voicebank && to == Reading::modelled)
        dropConnectedAliases (pattern, um);
}

std::optional<LineVoice> lineVoiceOf (const Generator& generator)
{
    if (! generator.getTypeInfo().drawsSungPitch)
        return std::nullopt;

    LineVoice voice;

    // The modelled singer's knobs are its plugin's (VocalModelKernel's
    // parameters, which a test holds these to).
    if (const auto reading = generator.getTypeInfo().lyricReading; reading != Reading::voicebank)
    {
        const auto knobs = generator.getInternalState ("carveVocalModel");
        voice.modelled = ModelledVoice { juce::jlimit (0.0, 2.0, (double) knobs.getProperty ("strength", 1.0)),
                                         juce::jlimit (0.5, 2.0, (double) knobs.getProperty ("speed", 1.0)),
                                         reading == Reading::english };
        return voice;
    }

    const auto style = generator.getVoiceStyle();
    voice.vibrato = style.vibrato;
    voice.vibratoRate = style.vibratoRate;
    voice.portamentoMs = style.portamento;
    voice.snap = style.snap;
    voice.overshoot = style.overshoot;
    voice.scoop = style.scoop;
    return voice;
}

void refitDrawnPitch (Pattern pattern, const std::vector<LineSegment>& before, const LineVoice& voice, double msPerBeat,
                      juce::UndoManager* um)
{
    constexpr auto controller = Pattern::Controller::singPitch;
    constexpr double spacing = 1.0 / 64.0;       // as the pitch tool draws
    constexpr float resting = 1.0e-4f;           // Pattern::removeControllerIfResting's
    constexpr double apart = 0.002;              // semitones: under this the two lines are one

    const auto drawn = pattern.getControllerPoints (controller);

    if (std::all_of (drawn.begin(), drawn.end(), [] (const auto& p) { return std::abs (p.value) < resting; }))
        return;

    const auto notes = inSingingOrder (pattern.getNotes());
    const auto after = lineSegments (notes, voice, msPerBeat);
    const auto chords = polyphonicSpans (notes);

    // How much further from the new line than from the old one a pitch is;
    // 0 where either has none.
    auto shiftAt = [&] (double beat)
    {
        if (std::any_of (chords.begin(), chords.end(), [beat] (const BeatSpan& s) { return beat >= s.start && beat <= s.end; }))
            return 0.0;

        const auto was = linePitchAt (before, beat, msPerBeat, false), is = linePitchAt (after, beat, msPerBeat, false);
        const auto shift = was && is ? *was - *is : 0.0;
        return std::abs (shift) < apart ? 0.0 : shift;
    };

    std::vector<Pattern::ControllerPoint> points;
    const auto end = juce::jmax (pattern.getLengthBeats(), drawn.back().beat);
    auto rests = [&] (size_t i) { return std::abs (drawn[i].value) < resting; };

    auto add = [&] (double beat, float value)
    {
        points.push_back ({ beat, Pattern::clampValue (controller, value) });
    };

    for (size_t i = 0; i < drawn.size(); ++i)
    {
        const auto from = drawn[i].beat, to = i + 1 < drawn.size() ? drawn[i + 1].beat : end;

        // At rest on one side, or a pin beside a stroke: the edge of what was
        // drawn. One the curve only passes through rest at is part of it.
        const bool edge = rests (i)
                           && (i == 0 || i + 1 == drawn.size() || rests (i - 1) || rests (i + 1)
                                || from - drawn[i - 1].beat <= Pattern::spanPinBeats * 1.5
                                || to - from <= Pattern::spanPinBeats * 1.5);
        add (from, edge ? drawn[i].value : drawn[i].value + (float) shiftAt (from));

        if (rests (i) && (i + 1 == drawn.size() || rests (i + 1)))
            continue;

        // Between the points, wherever the two lines part.
        for (auto beat = std::floor (from / spacing + 1.0) * spacing; beat < to - 1.0e-6; beat += spacing)
            if (beat > from + 1.0e-6
                 && (shiftAt (beat - spacing) != 0.0 || shiftAt (beat) != 0.0 || shiftAt (beat + spacing) != 0.0))
                add (beat, Pattern::valueOn (drawn, beat) + (float) shiftAt (beat));
    }

    const auto same = [] (const auto& a, const auto& b) { return a.beat == b.beat && a.value == b.value; };

    if (! std::equal (points.begin(), points.end(), drawn.begin(), drawn.end(), same))
        pattern.replaceControllerPoints (controller, 0.0, end, points, um);
}

std::optional<juce::File> findVoicebankFor (const std::vector<juce::File>& folders, std::optional<Reading> from)
{
    for (const auto& folder : folders)
    {
        juce::String error;
        const auto bank = voice::Voicebank::loadShared (folder, error);

        if (bank == nullptr)
            continue;

        if (! from || (*from == Reading::english ? bank->isArpasing() : ! bank->singsPhones()))
            return folder;
    }

    return std::nullopt;
}

} // namespace carve::model::singing

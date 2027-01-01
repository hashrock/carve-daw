#include "UstImport.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "voice/Voicebank.h"

namespace carve::voice::ust
{

namespace
{
    constexpr double ticksPerBeat = 480.0;   // UTAU's, whatever the file
    constexpr double pointSpacingBeats = 1.0 / 64.0;

    // A note (or rest) longer than ten thousand bars of 4/4 is a broken
    // number, not a note: held to that, so the song's length stays a number
    // too. Nothing UTAU writes comes near it.
    constexpr double maxLengthTicks = ticksPerBeat * 4.0 * 10000.0;

    // At most this many points drawn for one note's pitch: every
    // pointSpacingBeats for 64 beats, more thinly for a note longer than that.
    // Without it, a note thousands of bars long was millions of points, and
    // the import never finished.
    constexpr int maxPointsPerNote = 4096;

    // "inf", "nan" and a number too big for a double: not numbers UTAU
    // writes, and nothing downstream can place a note at infinity.
    double finiteOrZero (double value)
    {
        return std::isfinite (value) ? value : 0.0;
    }

    bool isRest (const juce::String& lyric)
    {
        const auto trimmed = lyric.trim();
        return trimmed.isEmpty() || trimmed.equalsIgnoreCase ("R");
    }

    // "1,2,,4": empty entries are 0, as UTAU writes them.
    std::vector<double> numbersIn (const juce::String& text)
    {
        std::vector<double> numbers;

        if (text.trim().isEmpty())
            return numbers;

        for (const auto& item : juce::StringArray::fromTokens (text, ",", {}))
            numbers.push_back (finiteOrZero (item.trim().getDoubleValue()));

        return numbers;
    }

    std::optional<double> numberIfSet (const std::map<juce::String, juce::String>& keys, const char* key)
    {
        const auto it = keys.find (key);

        if (it == keys.end() || it->second.trim().isEmpty())
            return std::nullopt;

        if (const auto value = it->second.trim().getDoubleValue(); std::isfinite (value))
            return value;

        return std::nullopt;
    }

    // UTAU sings nothing past 1000, and a file that says 50000 (they turn up)
    // means nothing by it: the tempo before it stays.
    bool isTempo (double bpm)  { return bpm > 0.0 && bpm <= 1000.0; }

    juce::String valueOf (const std::map<juce::String, juce::String>& keys, const char* key)
    {
        const auto it = keys.find (key);
        return it != keys.end() ? it->second : juce::String();
    }

    // Whether a note is sung straight after the one before it.
    bool followsOnAt (const std::vector<ImportedUst::Note>& notes, size_t index)
    {
        return index > 0 && index < notes.size()
            && model::singing::followsOn (notes[index - 1].start, notes[index - 1].length, notes[index].start);
    }

    // What is after v4 may be missing, the % too (empty, or a number in
    // UTAU-Synth's files, which go on past v5 with points of their own: those
    // are not looked at). Fewer than that is none.
    std::optional<ImportedUst::Envelope> envelopeIn (const juce::String& text)
    {
        const auto numbers = numbersIn (text);

        if (numbers.size() < 7)
            return std::nullopt;

        const auto ms = [&numbers] (size_t i) { return i < numbers.size() ? juce::jmax (0.0, numbers[i]) : 0.0; };
        const auto gain = [&numbers] (size_t i) { return juce::jmax (0.0, numbers[i] / 100.0); };

        ImportedUst::Envelope e;
        e.p1 = ms (0);
        e.p2 = ms (1);
        e.p3 = ms (2);
        e.v1 = gain (3);
        e.v2 = gain (4);
        e.v3 = gain (5);
        e.v4 = gain (6);
        e.p4 = ms (8);
        e.p5 = ms (9);

        if (numbers.size() > 10)
            e.v5 = gain (10);

        return e;
    }

    // The old Mode1 pitch: PitchBend is cents from the note's own pitch, one
    // every five ticks from PBStart (ms), without the vibrato. All 0 says
    // nothing.
    std::vector<ImportedUst::PitchPoint> mode1Points (const std::map<juce::String, juce::String>& keys, double bpm)
    {
        auto cents = numbersIn (valueOf (keys, "PitchBend"));
        cents.resize (juce::jmin (cents.size(), (size_t) maxPointsPerNote));

        std::vector<ImportedUst::PitchPoint> points;

        if (std::all_of (cents.begin(), cents.end(), [] (double c) { return juce::exactlyEqual (c, 0.0); }))
            return points;

        cents.push_back (0.0);   // what is not said
        const auto from = numberIfSet (keys, "PBStart").value_or (0.0);
        const auto step = 5.0 / ticksPerBeat * 60000.0 / bpm;
        const auto msAt = [from, step] (size_t i) { return from + (double) i * step; };

        // At rest before the note's start, the note before is still sung.
        size_t first = 0;

        while (juce::exactlyEqual (cents[first], 0.0) && msAt (first) < 0.0)
            ++first;

        // Only where the line bends: a level stretch is two points.
        for (auto i = first; i < cents.size(); ++i)
            if (i == first || i + 1 == cents.size()
                || ! juce::exactlyEqual (cents[i] - cents[i - 1], cents[i + 1] - cents[i]))
                points.push_back ({ msAt (i), cents[i] / 100.0, 's' });

        return points;
    }

    // Half a dB: tools leave 96 or 101 on every note they write, and nobody
    // hears it.
    constexpr double fullTolerance = 0.05;
    bool isFull (double gain)  { return std::abs (gain - 1.0) <= fullTolerance; }

    double fadeInMsOf (const ImportedUst::Envelope& e)   { return isFull (e.v1) ? e.p1 : e.p1 + e.p2; }
    double fadeOutMsOf (const ImportedUst::Envelope& e)  { return isFull (e.v4) ? e.p4 : e.p4 + e.p3; }

    // Leaves the notes only the envelopes that do more than fade a level note
    // in and out as the singer does by itself, and says of those which of their
    // ends are fades of their own. One is not when it is
    //
    //   - UTAU's own (0,5,35,0,100,100,0), or as short;
    //   - as long as the overlap the note, or the one after it, asks for; or
    //   - as long as the fade it meets on the note next to it: what UTAU's
    //     crossfade buttons (P2P3, P1P4) write, from the oto.ini's overlaps.
    void keepDrawnEnvelopes (std::vector<ImportedUst::Note>& notes)
    {
        constexpr double plainFadeMs = 35.0, toleranceMs = 1.0;

        const auto isCrossfade = [] (double ms, const std::optional<double>& overlapMs, const std::optional<double>& metMs)
        {
            return ms <= juce::jmax (plainFadeMs, overlapMs.value_or (0.0)) + toleranceMs
                || (metMs && std::abs (ms - *metMs) <= toleranceMs);
        };

        for (size_t i = 0; i < notes.size(); ++i)
        {
            if (! notes[i].envelope)
                continue;

            auto& e = *notes[i].envelope;
            std::optional<double> fadeOutBefore, fadeInAfter, overlapAfter;

            if (followsOnAt (notes, i) && notes[i - 1].envelope)
                fadeOutBefore = fadeOutMsOf (*notes[i - 1].envelope);

            if (followsOnAt (notes, i + 1))
            {
                overlapAfter = notes[i + 1].overlapMs;

                if (notes[i + 1].envelope)
                    fadeInAfter = fadeInMsOf (*notes[i + 1].envelope);
            }

            // An end louder than the recording is no fade, however short.
            e.drawsFadeIn = e.v1 > 1.0 + fullTolerance || ! isCrossfade (fadeInMsOf (e), notes[i].overlapMs, fadeOutBefore);
            e.drawsFadeOut = e.v4 > 1.0 + fullTolerance || ! isCrossfade (fadeOutMsOf (e), overlapAfter, fadeInAfter);
        }

        // Once every note has been compared with the ones beside it.
        for (auto& note : notes)
            if (const auto& e = note.envelope; e && ! e->drawsFadeIn && ! e->drawsFadeOut
                                                 && isFull (e->v2) && isFull (e->v3) && isFull (e->v5.value_or (1.0)))
                note.envelope.reset();
    }

    // How the line leaves a point for the next (t from 0 to 1), as UTAU's
    // PBM letters name them: OpenUtau reads them the same way.
    double eased (char shape, double t)
    {
        constexpr auto pi = juce::MathConstants<double>::pi;

        switch (shape)
        {
            case 's':  return t;
            case 'r':  return std::sin (t * pi / 2.0);
            case 'j':  return 1.0 - std::cos (t * pi / 2.0);
            default:   return 0.5 - 0.5 * std::cos (t * pi);
        }
    }
}

//==============================================================================
double ImportedUst::msAt (double beat) const
{
    double ms = 0.0, at = 0.0, bpm = getTempo();

    for (const auto& [changeBeat, changeBpm] : tempos)
    {
        if (changeBeat >= beat)
            break;

        ms += (changeBeat - at) * 60000.0 / bpm;
        at = changeBeat;
        bpm = changeBpm;
    }

    return ms + (beat - at) * 60000.0 / bpm;
}

double ImportedUst::beatAt (double ms) const
{
    double msSoFar = 0.0, at = 0.0, bpm = getTempo();

    for (const auto& [changeBeat, changeBpm] : tempos)
    {
        const auto changeMs = msSoFar + (changeBeat - at) * 60000.0 / bpm;

        if (changeMs >= ms)
            break;

        msSoFar = changeMs;
        at = changeBeat;
        bpm = changeBpm;
    }

    return at + (ms - msSoFar) * bpm / 60000.0;
}

double ImportedUst::deviationAt (double beat) const
{
    if (pitchDeviation.empty() || beat < pitchDeviation.front().first || beat > pitchDeviation.back().first)
        return 0.0;

    const auto after = std::upper_bound (pitchDeviation.begin(), pitchDeviation.end(), beat,
                                         [] (double b, const auto& point) { return b < point.first; });

    if (after == pitchDeviation.end())
        return pitchDeviation.back().second;

    const auto before = std::prev (after);
    const auto t = (beat - before->first) / (after->first - before->first);
    return before->second + (after->second - before->second) * t;
}

ImportedUst withTempos (const ImportedUst& ust, const std::vector<std::pair<double, double>>& tempos)
{
    auto result = ust;

    if (tempos.empty() || tempos == ust.tempos)
        return result;

    result.tempos = tempos;
    auto moved = [&ust, &result] (double beat) { return juce::jmax (0.0, result.beatAt (ust.msAt (beat))); };

    for (size_t i = 0; i < ust.notes.size(); ++i)
    {
        const auto& note = ust.notes[i];
        result.notes[i].start = moved (note.start);
        result.notes[i].length = moved (note.start + note.length) - result.notes[i].start;
    }

    for (auto& point : result.pitchDeviation)
        point.first = moved (point.first);

    for (auto& point : result.dynamics)
        point.first = moved (point.first);

    result.lengthBeats = moved (ust.lengthBeats);
    return result;
}

double pitchOffsetAt (const ImportedUst::Note& note, double ms)
{
    const auto& points = note.pitchPoints;

    if (points.empty())
        return 0.0;

    if (ms <= points.front().ms)
        return points.front().semitones;

    for (size_t i = 0; i + 1 < points.size(); ++i)
    {
        const auto& a = points[i];
        const auto& b = points[i + 1];

        if (ms < b.ms)
        {
            const auto t = b.ms > a.ms ? (ms - a.ms) / (b.ms - a.ms) : 1.0;
            return a.semitones + (b.semitones - a.semitones) * eased (a.shape, t);
        }
    }

    return points.back().semitones;
}

double vibratoAt (const ImportedUst::Note& note, double lengthMs, double ms)
{
    if (! note.vibrato)
        return 0.0;

    const auto& v = *note.vibrato;
    const auto vibratoMs = lengthMs * juce::jlimit (0.0, 100.0, v.lengthPercent) / 100.0;
    const auto t = ms - (lengthMs - vibratoMs);

    if (vibratoMs <= 0.0 || t < 0.0 || ms > lengthMs || v.cycleMs <= 0.0)
        return 0.0;

    const auto fadeInMs = vibratoMs * juce::jlimit (0.0, 100.0, v.fadeInPercent) / 100.0;
    const auto fadeOutMs = vibratoMs * juce::jlimit (0.0, 100.0, v.fadeOutPercent) / 100.0;
    auto envelope = 1.0;

    if (fadeInMs > 0.0 && t < fadeInMs)
        envelope = t / fadeInMs;

    if (fadeOutMs > 0.0 && vibratoMs - t < fadeOutMs)
        envelope = juce::jmin (envelope, (vibratoMs - t) / fadeOutMs);

    const auto phase = juce::MathConstants<double>::twoPi * (t / v.cycleMs + v.phasePercent / 100.0);
    return v.depthCents / 100.0 * envelope * (std::sin (phase) + v.heightPercent / 100.0);
}

//==============================================================================
std::optional<ImportedUst> parse (const juce::String& text)
{
    // Sections in file order, each its key=value lines.
    std::vector<std::pair<juce::String, std::map<juce::String, juce::String>>> sections;

    for (const auto& rawLine : juce::StringArray::fromLines (text))
    {
        const auto line = rawLine.trim();

        if (line.startsWithChar ('[') && line.endsWithChar (']'))
        {
            sections.push_back ({ line.substring (1, line.length() - 1), {} });
            continue;
        }

        if (sections.empty() || ! line.containsChar ('='))
            continue;

        sections.back().second[line.upToFirstOccurrenceOf ("=", false, false).trim()]
            = line.fromFirstOccurrenceOf ("=", false, false);
    }

    ImportedUst ust;
    double tick = 0.0;
    double tempo = 120.0;
    ust.tempos.push_back ({ 0.0, tempo });

    // Whether a note sits straight after the one before (no rest between):
    // its pitch's first point starts from that note's pitch, as UTAU draws it.
    std::optional<int> pitchBefore;

    for (const auto& [name, keys] : sections)
    {
        if (name == "#SETTING")
        {
            if (const auto t = numberIfSet (keys, "Tempo"); t && isTempo (*t))
                ust.tempos.front().second = tempo = model::TempoChange::clampBpm (*t);

            ust.name = valueOf (keys, "ProjectName").trim();
            ust.singer = valueOf (keys, "VoiceDir").trim();
            continue;
        }

        // Notes are [#0000], [#0001]...; [#PREV], [#NEXT], [#INSERT],
        // [#DELETE] and [#TRACKEND] are not notes.
        if (! name.startsWithChar ('#') || ! name.substring (1).containsOnly ("0123456789") || name.length() < 2)
            continue;

        const auto ticks = juce::jmin (maxLengthTicks, numberIfSet (keys, "Length").value_or (0.0));
        const auto start = tick / ticksPerBeat;
        tick += juce::jmax (0.0, ticks);

        if (const auto t = numberIfSet (keys, "Tempo"); t && isTempo (*t)
             && std::abs (model::TempoChange::clampBpm (*t) - tempo) > 1.0e-6)
        {
            tempo = model::TempoChange::clampBpm (*t);

            if (start <= 1.0e-9)
                ust.tempos.front().second = tempo;
            else
                ust.tempos.push_back ({ start, tempo });
        }

        const auto lyric = valueOf (keys, "Lyric").trim();

        if (isRest (lyric) || ticks <= 0.0)
        {
            ++ust.numRests;
            pitchBefore.reset();
            continue;
        }

        ImportedUst::Note note;
        note.start = start;
        note.length = ticks / ticksPerBeat;
        note.pitch = (int) juce::jlimit (0.0, 127.0, numberIfSet (keys, "NoteNum").value_or (60.0));
        note.lyric = lyric;
        note.velocity = model::Note::clampVelocity (juce::roundToInt (numberIfSet (keys, "Intensity").value_or (100.0)));
        note.consonant = juce::jlimit (-100, 100, juce::roundToInt (100.0 - numberIfSet (keys, "Velocity").value_or (100.0)));
        note.preutterMs = numberIfSet (keys, "PreUtterance");
        note.overlapMs = numberIfSet (keys, "VoiceOverlap");

        // Mode2: PBS is the first point ("ms;tenths"), PBW the widths to the
        // next ones, PBY their heights (tenths of a semitone), PBM their
        // shapes.
        if (const auto pbs = valueOf (keys, "PBS").trim(); pbs.isNotEmpty())
        {
            const auto firstMs = finiteOrZero (pbs.upToFirstOccurrenceOf (";", false, false).getDoubleValue());
            auto firstY = pbs.containsChar (';') ? finiteOrZero (pbs.fromFirstOccurrenceOf (";", false, false).getDoubleValue()) / 10.0 : 0.0;

            if (pitchBefore)
                firstY = (double) (*pitchBefore - note.pitch);

            const auto widths = numbersIn (valueOf (keys, "PBW"));
            const auto heights = numbersIn (valueOf (keys, "PBY"));
            const auto shapes = juce::StringArray::fromTokens (valueOf (keys, "PBM"), ",", {});

            auto shapeAt = [&shapes] (size_t i) -> char
            {
                const auto s = i < (size_t) shapes.size() ? shapes[(int) i].trim() : juce::String();
                return s.isEmpty() ? (char) 0 : (char) s[0];
            };

            double ms = firstMs;
            note.pitchPoints.push_back ({ ms, firstY, shapeAt (0) });

            for (size_t i = 0; i < widths.size(); ++i)
            {
                // Widths each a number, and still too many of them to add up
                // to one: the line ends at the last point that is.
                if (! std::isfinite (ms + widths[i]))
                    break;

                ms += widths[i];
                note.pitchPoints.push_back ({ ms, i < heights.size() ? heights[i] / 10.0 : 0.0, shapeAt (i + 1) });
            }
        }

        if (note.pitchPoints.empty())
            note.pitchPoints = mode1Points (keys, tempo);

        if (const auto vbr = numbersIn (valueOf (keys, "VBR")); vbr.size() >= 3 && vbr[0] > 0.0 && vbr[2] > 0.0)
        {
            ImportedUst::Vibrato v;
            v.lengthPercent = vbr[0];
            v.cycleMs = vbr[1];
            v.depthCents = vbr[2];
            v.fadeInPercent = vbr.size() > 3 ? vbr[3] : 0.0;
            v.fadeOutPercent = vbr.size() > 4 ? vbr[4] : 0.0;
            v.phasePercent = vbr.size() > 5 ? vbr[5] : 0.0;
            v.heightPercent = vbr.size() > 6 ? vbr[6] : 0.0;
            note.vibrato = v;
        }

        if (valueOf (keys, "Flags").trim().isNotEmpty())
            ++ust.numWithFlags;

        // UTAU spelled it "Moduration" for years; either way, 0 is none.
        if (std::abs (numberIfSet (keys, "Modulation").value_or (numberIfSet (keys, "Moduration").value_or (0.0))) > 1.0e-9)
            ++ust.numWithModulation;

        // One past the offsets' range is there to sing another part of the
        // recording, which moving the note's sound does not do.
        if (const auto startPoint = numberIfSet (keys, "StartPoint").value_or (0.0);
            std::abs (startPoint) <= model::Note::maxSingParam (model::Note::SingParam::preutter))
            note.startPointMs = startPoint;
        else
            ++ust.numWithStartPoint;

        note.envelope = envelopeIn (valueOf (keys, "Envelope"));
        ust.notes.push_back (note);
        pitchBefore = note.pitch;
    }

    if (ust.notes.empty())
        return std::nullopt;

    keepDrawnEnvelopes (ust.notes);
    ust.lengthBeats = tick / ticksPerBeat;
    return ust;
}

std::optional<ImportedUst> readFile (const juce::File& file)
{
    juce::MemoryBlock data;

    if (! file.loadFileAsData (data))
        return std::nullopt;

    auto ust = parse (decodeVoicebankText (data));

    if (ust && ust->name.isEmpty())
        ust->name = file.getFileNameWithoutExtension();

    return ust;
}

//==============================================================================
namespace
{
    // The note's preutterance and overlap offsets, and whether it has any.
    //
    // A UST's own stand in for the oto.ini's, and UTAU stretches them with the
    // consonant velocity as it would the oto.ini's; Carve's are offsets added
    // after that stretch, and so are a .ustx's.
    //
    // Its StartPoint skips that much of the stretched sound and leaves the
    // preutterance as it is (when UTAU itself shortens a preutterance, it adds
    // what it took to the StartPoint, for the consonant to stay put). Here a
    // longer preutterance brings the consonant forward by as much, and with the
    // overlap as much longer too, the crossfade ends where it did. A note whose
    // own preutterance cannot be read yet has neither: UTAU's users shorten the
    // one by the other, and half of that is worse than none.
    bool writeTiming (const ImportedUst& ust, size_t index, model::Note& note, const OtoTiming& otoTiming, juce::UndoManager* um)
    {
        using SingParam = model::Note::SingParam;
        const auto& u = ust.notes[index];
        const auto statesTiming = u.preutterMs || u.overlapMs;
        const auto startPoint = statesTiming ? 0.0 : u.startPointMs;
        auto preutter = u.preutterDelta + startPoint, overlap = u.overlapDelta + startPoint;

        if (otoTiming && statesTiming)
        {
            const auto follows = index > 0 && model::singing::followsOn (ust.notes[index - 1].start, ust.notes[index - 1].length, u.start);

            if (const auto oto = otoTiming (u.lyric, follows ? ust.notes[index - 1].lyric : juce::String(), u.pitch))
            {
                const auto stretch = std::pow (2.0, u.consonant / 100.0);
                preutter += u.startPointMs;
                overlap += u.startPointMs;

                if (u.preutterMs)
                    preutter += (*u.preutterMs - oto->first) * stretch;

                if (u.overlapMs)
                    overlap += (*u.overlapMs - oto->second) * stretch;
            }
        }

        auto write = [&note, um] (double ms, SingParam param)
        {
            const auto low = (double) model::Note::minSingParam (param), high = (double) model::Note::maxSingParam (param);
            note.setSingParam (param, juce::roundToInt (juce::jlimit (low, high, ms)), um);
            return note.getSingParam (param) != 0;
        };

        const auto wrotePreutter = write (preutter, SingParam::preutter);
        const auto wroteOverlap = write (overlap, SingParam::overlap);
        return wrotePreutter || wroteOverlap;
    }

    // An envelope over a sound this long: ms from its start, and gains. A time
    // past the others gives way to them, and an end that is the singer's own
    // crossfade stays at the level it fades from or to.
    using Gains = std::vector<std::pair<double, double>>;

    Gains gainsOf (const ImportedUst::Envelope& e, double lengthMs)
    {
        const auto first = juce::jmin (e.p1, lengthMs);
        const auto second = juce::jmin (first + e.p2, lengthMs);
        const auto fourth = juce::jmax (second, lengthMs - e.p4);
        const auto third = juce::jmax (second, fourth - e.p3);

        Gains gains;

        if (e.drawsFadeIn)
            gains.insert (gains.end(), { { 0.0, 0.0 }, { first, e.v1 } });
        else
            gains.push_back ({ 0.0, e.v2 });

        gains.push_back ({ second, e.v2 });

        if (e.v5)
            gains.push_back ({ juce::jmin (second + e.p5, third), *e.v5 });

        gains.push_back ({ third, e.v3 });

        if (e.drawsFadeOut)
            gains.insert (gains.end(), { { fourth, e.v4 }, { lengthMs, 0.0 } });
        else
            gains.push_back ({ lengthMs, e.v3 });

        return gains;
    }

    double gainAt (const Gains& gains, double ms)
    {
        const auto after = std::upper_bound (gains.begin(), gains.end(), ms, [] (double t, const auto& point) { return t < point.first; });

        if (after == gains.begin() || after == gains.end())
            return after == gains.begin() ? gains.front().second : gains.back().second;

        const auto& a = *std::prev (after);
        return a.second + (after->second - a.second) * (ms - a.first) / (after->first - a.first);
    }

    // The notes' envelopes as one line of dynamics (beats and dB).
    //
    // Two notes sound at once where they overlap, and there is one line for
    // both. The singer fades one into the other there, so each note's envelope
    // is drawn from where the sound before it is gone to where the next one
    // comes in, and the line goes straight from the one to the other between.
    std::vector<std::pair<double, double>> dynamicsOfEnvelopes (const ImportedUst& ust, const OtoTiming& otoTiming)
    {
        const auto& notes = ust.notes;
        std::vector<std::pair<double, double>> line;

        if (std::none_of (notes.begin(), notes.end(), [] (const auto& note) { return note.envelope.has_value(); }))
            return line;

        // Where a note's sound starts, and how long it overlaps the one before:
        // the file's own, or the oto.ini's, as voice::utau::layoutNote has them.
        struct Head
        {
            double startMs = 0.0, overlapMs = 0.0;
        };

        std::vector<Head> heads;

        for (size_t i = 0; i < notes.size(); ++i)
        {
            const auto& note = notes[i];
            const auto follows = followsOnAt (notes, i);
            auto preutter = note.preutterMs.value_or (0.0), overlap = note.overlapMs.value_or (0.0);

            if (otoTiming && ! (note.preutterMs && note.overlapMs))
                if (const auto oto = otoTiming (note.lyric, follows ? notes[i - 1].lyric : juce::String(), note.pitch))
                {
                    preutter = note.preutterMs.value_or (oto->first);
                    overlap = note.overlapMs.value_or (oto->second);
                }

            const auto stretch = std::pow (2.0, juce::jlimit (-100, 100, note.consonant) / 100.0);
            preutter = juce::jmax (0.0, preutter * stretch);
            overlap *= stretch;
            const auto startMs = ust.msAt (note.start);

            // UTAU's rule: at most half of the note before is taken.
            if (follows)
                if (const auto taken = preutter - overlap, allowed = (startMs - ust.msAt (notes[i - 1].start)) * 0.5; taken > allowed && taken > 0.0)
                {
                    preutter *= allowed / taken;
                    overlap *= allowed / taken;
                }

            heads.push_back ({ startMs - preutter, follows ? juce::jmax (0.0, overlap) : 0.0 });
        }

        // One after another whatever the numbers: a jump is two points a tick
        // apart. What is before the pattern leaves only what it comes to there.
        const auto put = [&line] (double beat, double db)
        {
            if (beat <= 0.0 && (line.empty() || line.back().first <= 0.0))
                line.clear();
            else if (! line.empty())
                beat = juce::jmax (beat, line.back().first + 1.0 / ticksPerBeat);

            line.emplace_back (juce::jmax (0.0, beat), db);
        };

        constexpr double floorDb = model::Pattern::minDynamicsDb;
        const auto dbOf = [] (double gain) { return juce::jmin ((double) model::Pattern::maxDynamicsDb, juce::Decibels::gainToDecibels (gain, floorDb)); };

        for (size_t i = 0; i < notes.size(); ++i)
        {
            const auto follows = followsOnAt (notes, i), followed = followsOnAt (notes, i + 1);
            const auto startMs = heads[i].startMs;
            const auto endMs = followed ? heads[i + 1].startMs + heads[i + 1].overlapMs : ust.msAt (notes[i].start + notes[i].length);
            const auto lengthMs = juce::jmax (1.0, endMs - startMs);
            const auto from = juce::jmin (heads[i].overlapMs, lengthMs);
            const auto to = juce::jmax (from, lengthMs - (followed ? heads[i + 1].overlapMs : 0.0));
            const auto beatOf = [&ust, startMs] (double ms) { return ust.beatAt (startMs + ms); };

            if (! notes[i].envelope)
            {
                // At rest, where the line would otherwise go on to or from a
                // note beside it.
                if (follows && notes[i - 1].envelope)
                    put (beatOf (from), 0.0);

                if (followed && notes[i + 1].envelope)
                    put (beatOf (to), 0.0);

                continue;
            }

            if (! follows)
                if (const auto rest = beatOf (from) - pointSpacingBeats; rest > (line.empty() ? 0.0 : line.back().first))
                    put (rest, 0.0);

            const auto gains = gainsOf (*notes[i].envelope, lengthMs);
            Gains drawn { { from, gainAt (gains, from) } };

            for (const auto& point : gains)
                if (point.first > from && point.first < to)
                    drawn.push_back (point);

            if (to > from)
                drawn.push_back ({ to, gainAt (gains, to) });

            put (beatOf (from), dbOf (drawn.front().second));

            // UTAU goes from one gain to the next in a straight line, and the
            // dynamics from one dB to the next: a point every few dB keeps the
            // two together, and one where it leaves or meets the lowest.
            for (size_t k = 1; k < drawn.size(); ++k)
            {
                constexpr double stepDb = 3.0;
                const auto [aMs, aGain] = drawn[k - 1];
                const auto [bMs, bGain] = drawn[k];
                const auto aDb = dbOf (aGain), bDb = dbOf (bGain);
                const auto steps = (int) std::ceil (std::abs (bDb - aDb) / stepDb);

                for (int step = 0; step < steps; ++step)
                {
                    const auto db = aDb + (bDb - aDb) * step / steps;
                    const auto t = (juce::Decibels::decibelsToGain (db, -100.0) - aGain) / (bGain - aGain);

                    if (t > 0.0 && t < 1.0)
                        put (beatOf (aMs + (bMs - aMs) * t), db);
                }

                // Down to nothing, the lowest is met on the way there.
                if (bGain < aGain && bDb <= floorDb)
                    if (const auto t = (juce::Decibels::decibelsToGain (floorDb, -100.0) - aGain) / (bGain - aGain); t > 0.0 && t < 1.0)
                        put (beatOf (aMs + (bMs - aMs) * t), floorDb);

                put (beatOf (bMs), bDb);
            }

            if (! followed)
                put (beatOf (to) + pointSpacingBeats, 0.0);
        }

        return line;
    }
}

OtoTiming otoTimingOf (const juce::File& folder, const juce::String& voiceColour)
{
    juce::String error;
    const auto bank = folder.isDirectory() ? Voicebank::loadShared (folder, error) : nullptr;

    if (bank == nullptr)
        return {};

    return [bank, colour = bank->colourNamed (voiceColour)] (const juce::String& lyric, const juce::String& previousLyric, int pitch) -> std::optional<std::pair<double, double>>
    {
        if (const auto* entry = bank->resolve (lyric, previousLyric, pitch, colour))
            return std::pair { entry->preutterMs, entry->overlapMs };

        return std::nullopt;
    };
}

bool needsOtoTiming (const ImportedUst& ust)
{
    return std::any_of (ust.notes.begin(), ust.notes.end(),
                        [] (const auto& n) { return n.preutterMs.has_value() || n.overlapMs.has_value(); });
}

int applyTiming (const ImportedUst& ust, model::Pattern& pattern, const OtoTiming& otoTiming, juce::UndoManager* um)
{
    // By start and pitch: what tells a chord's notes apart, and what a moved
    // note no longer answers to.
    std::map<std::pair<juce::int64, int>, model::Note> placed;
    auto keyOf = [] (double start, int pitch) { return std::pair ((juce::int64) std::llround (start * 960.0), pitch); };

    for (const auto& note : pattern.getNotes())
        placed.emplace (keyOf (note.getStart(), note.getPitch()), note);

    int written = 0;

    for (size_t i = 0; i < ust.notes.size(); ++i)
    {
        const auto& u = ust.notes[i];

        if (! u.preutterMs && ! u.overlapMs)
            continue;

        if (const auto found = placed.find (keyOf (u.start, u.pitch)); found != placed.end() && found->second.getLyric() == u.lyric)
            if (writeTiming (ust, i, found->second, otoTiming, um))
                ++written;
    }

    return written;
}

ApplyResult applyToPattern (const ImportedUst& ust, model::Pattern& pattern, const ApplyOptions& options,
                            juce::UndoManager* um)
{
    using model::Note;
    using Controller = model::Pattern::Controller;

    ApplyResult result;
    pattern.clearNotes (um);
    pattern.removeControllerPoints (Controller::singPitch, 0.0, juce::jmax (pattern.getLengthBeats(), ust.lengthBeats) + 1.0, um);

    const auto bar = juce::jmax (0.25, options.beatsPerBar);
    const auto barsNeeded = juce::jmax (1.0, std::ceil ((ust.lengthBeats - 1.0e-9) / bar));

    if (const auto length = barsNeeded * bar; length > pattern.getLengthBeats() + 1.0e-9)
        pattern.setLengthBeats (length, um);

    // The notes, in the UST's order -- which is singing order: a UST is one
    // line, one note after another.
    for (size_t i = 0; i < ust.notes.size(); ++i)
    {
        const auto& u = ust.notes[i];
        auto note = pattern.addNote (u.start, u.length, u.pitch, u.velocity, um);
        note.setLyric (u.lyric, um);
        note.setSingParam (Note::SingParam::consonant, u.consonant, um);

        if (u.colour.isNotEmpty())
            note.setSingColour (u.colour, um);

        // Its vibrato is drawn into the pitch below, exactly as UTAU shapes
        // it; the voice's own is kept off it so the two do not stack.
        if (u.vibrato)
        {
            note.setSingParam (Note::SingParam::vibrato, Note::minSingParam (Note::SingParam::vibrato), um);
            ++result.numWithVibrato;
        }

        if (writeTiming (ust, i, note, options.otoTiming, um))
            ++result.numWithTiming;

        ++result.numNotes;
    }

    // The pitch: where a note has a line of its own (its points, its
    // vibrato), what that line is away from the singer's own.
    const auto ordered = model::singing::inSingingOrder (pattern.getNotes());
    const auto segments = model::singing::lineSegments (ordered, options.voice, options.songMsPerBeat);
    std::vector<model::Pattern::ControllerPoint> points;

    auto hasLine = [&ust] (const ImportedUst::Note& note)
    {
        return ! note.pitchPoints.empty() || note.vibrato
                || (! ust.pitchDeviation.empty() && note.start <= ust.pitchDeviation.back().first
                     && note.start + note.length >= ust.pitchDeviation.front().first);
    };

    for (size_t i = 0; i < ust.notes.size(); ++i)
    {
        const auto& u = ust.notes[i];

        if (! hasLine (u))
            continue;

        ++result.numWithPitch;

        const auto noteStartMs = ust.msAt (u.start);
        const auto lengthMs = ust.msAt (u.start + u.length) - noteStartMs;

        // From its first point (which may reach back into the note before)
        // to where the next note's own line starts, or its own end.
        auto from = u.start;

        if (! u.pitchPoints.empty())
            from = juce::jmin (from, ust.beatAt (noteStartMs + u.pitchPoints.front().ms));

        auto to = u.start + u.length;

        if (i + 1 < ust.notes.size())
        {
            const auto& next = ust.notes[i + 1];

            if (model::singing::followsOn (u.start, u.length, next.start))
            {
                to = next.start;

                if (! next.pitchPoints.empty())
                    to = juce::jmin (to, ust.beatAt (ust.msAt (next.start) + next.pitchPoints.front().ms));
            }
        }

        if (! points.empty() && from < points.back().beat)
            from = points.back().beat + pointSpacingBeats;

        from = juce::jmax (0.0, from);

        if (to <= from)
            continue;

        auto valueAt = [&] (double beat)
        {
            const auto own = model::singing::linePitchAt (segments, beat, options.songMsPerBeat, false);

            if (! own)
                return 0.0f;

            const auto ms = ust.msAt (beat) - noteStartMs;
            const auto line = (u.pitchPoints.empty() ? *own : u.pitch + pitchOffsetAt (u, ms)) + vibratoAt (u, lengthMs, ms)
                            + ust.deviationAt (beat);
            return model::Pattern::clampValue (Controller::singPitch, (float) (line - *own));
        };

        // Back to the singer's own line either side, where the next note
        // with nothing drawn takes over.
        if (points.empty() || points.back().beat < from - 2.0 * pointSpacingBeats)
            points.push_back ({ juce::jmax (0.0, from - pointSpacingBeats), 0.0f });

        // Evenly spaced, and on each of the UST's own points too, so a turn
        // sharper than the spacing still comes out where it was put.
        std::vector<double> beats;
        const auto spacing = juce::jmax (pointSpacingBeats, (to - from) / maxPointsPerNote);

        // Counted rather than stepped: far enough out, a beat plus the
        // spacing is the same beat, and a loop adding one to the other never
        // ends.
        for (int k = 0; k < maxPointsPerNote; ++k)
        {
            const auto beat = from + k * spacing;

            if (beat >= to - 1.0e-9)
                break;

            beats.push_back (beat);
        }

        for (const auto& p : u.pitchPoints)
            if (const auto beat = ust.beatAt (noteStartMs + p.ms); beat > from && beat < to - 1.0e-9)
                beats.push_back (beat);

        std::sort (beats.begin(), beats.end());

        for (const auto beat : beats)
            if (points.empty() || beat > points.back().beat + 1.0e-6)
                points.push_back ({ beat, valueAt (beat) });

        points.push_back ({ to, valueAt (to - 1.0e-6) });

        const auto nextDrawn = i + 1 < ust.notes.size()
                               && hasLine (ust.notes[i + 1])
                               && model::singing::followsOn (u.start, u.length, ust.notes[i + 1].start);

        if (! nextDrawn)
            points.push_back ({ to + pointSpacingBeats, 0.0f });
    }

    if (! points.empty())
        pattern.replaceControllerPoints (Controller::singPitch, 0.0, pattern.getLengthBeats(), points, um);

    pattern.removeControllerIfResting (Controller::singPitch, um);

    // The dynamics: a .ustx's curve point for point, both being straight lines
    // in dB, or a .ust's envelopes. No file has the two.
    if (const auto drawn = ust.dynamics.empty() ? dynamicsOfEnvelopes (ust, options.otoTiming) : ust.dynamics; ! drawn.empty())
    {
        std::vector<model::Pattern::ControllerPoint> dynamics;

        for (const auto& [beat, db] : drawn)
            dynamics.push_back ({ beat, model::Pattern::clampValue (Controller::singDynamics, (float) db) });

        // What is past the pattern's end is not written; the line on its way
        // there still is.
        const auto end = pattern.getLengthBeats();

        if (dynamics.front().beat < end && dynamics.back().beat > end)
        {
            const auto past = std::find_if (dynamics.begin(), dynamics.end(), [end] (const auto& point) { return point.beat >= end; });
            const auto atEnd = model::Pattern::valueOn (dynamics, end);
            dynamics.erase (past, dynamics.end());
            dynamics.push_back ({ end, atEnd });
        }

        pattern.replaceControllerPoints (Controller::singDynamics, 0.0, end, dynamics, um);
        pattern.removeControllerIfResting (Controller::singDynamics, um);
        result.hasDynamics = pattern.hasControllerPoints (Controller::singDynamics);
    }

    return result;
}

} // namespace carve::voice::ust

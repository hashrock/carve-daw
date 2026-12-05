#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "SongModel.h"
#include "voice/SungPitch.h"

// How a singing generator reads a pattern: in what order its notes are sung,
// and which of them carry straight on from the one before. One definition,
// because two places need the same answer -- the sync, which picks each
// note's recording by it, and the piano roll, which marks the notes nothing
// was recorded for. Had they each had their own, the roll would one day mark
// a note the singer sings, or miss one it cannot.
namespace carve::model::singing
{

// A note carries straight on from the one before when it starts where that
// one ends, or before. A gap of a 64th or more is a breath, and the note
// after it starts a phrase.
inline constexpr double joinBeats = 1.0 / 16.0;

inline bool followsOn (double previousStart, double previousLength, double start)
{
    return previousStart < start && previousStart + previousLength >= start - joinBeats;
}

// In the order they are sung: by start, a chord bottom up.
inline std::vector<Note> inSingingOrder (std::vector<Note> notes)
{
    std::stable_sort (notes.begin(), notes.end(), [] (const Note& a, const Note& b)
    {
        return std::make_tuple (a.getStart(), a.getPitch()) < std::make_tuple (b.getStart(), b.getPitch());
    });

    return notes;
}

// The lyric a note follows on from, or empty when it starts a phrase -- what
// Voicebank::resolve takes as its second argument. `ordered` is
// inSingingOrder's, and `index` the note's place in it.
inline juce::String previousLyricOf (const std::vector<Note>& ordered, size_t index)
{
    if (index == 0 || index >= ordered.size())
        return {};

    const auto& previous = ordered[index - 1];
    const auto& note = ordered[index];

    if (! followsOn (previous.getStart(), previous.getLength(), note.getStart()))
        return {};

    const auto lyric = previous.getLyric();
    return lyric.isNotEmpty() ? lyric : Note::getDefaultLyric();
}

//==============================================================================
// Where more than one note sounds at once.
//
// Notes that overlap are not by that alone a chord. A note followed on by the
// next one is cut where that one starts: the singer ends its sound under the
// next one's head (voice::utau::layoutNote, given hasNext by the sync), so
// overlapping notes that start apart are sung one after the other, legato.
// Only where that chain breaks -- notes starting together -- does a note keep
// sounding under a later one. Those stretches are what this finds.

// A stretch of beats, start to end.
struct BeatSpan
{
    double start = 0.0, end = 0.0;

    bool operator== (const BeatSpan&) const = default;
};

// Each note's own sound, in beats, as the singer sings it: from its start to
// its end, or to the next note's start where that one follows on. The
// consonant sung ahead of a start and the crossfade into the next note are
// the hand-over of one line, not two notes at once, and are left out.
// `ordered` is inSingingOrder's; the spans are in the same order.
inline std::vector<BeatSpan> soundingSpans (const std::vector<Note>& ordered)
{
    std::vector<BeatSpan> spans;
    spans.reserve (ordered.size());

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& note = ordered[i];
        auto end = note.getStart() + note.getLength();

        if (i + 1 < ordered.size() && followsOn (note.getStart(), note.getLength(), ordered[i + 1].getStart()))
            end = ordered[i + 1].getStart();

        spans.push_back ({ note.getStart(), end });
    }

    return spans;
}

// Where two or more notes sound at once, in beat order, touching stretches
// joined. There the singer sings several lines and the drawn pitch moves all
// of them alike: no one line is the sung pitch.
inline std::vector<BeatSpan> polyphonicSpans (const std::vector<Note>& ordered)
{
    constexpr double epsilon = 1.0e-9;

    // A sweep: +1 where a sound starts, -1 where one ends, an end before a
    // start at the same beat (one note handing over to the next is not two).
    std::vector<std::pair<double, int>> edges;

    for (const auto& span : soundingSpans (ordered))
    {
        if (span.end - span.start <= epsilon)
            continue;

        edges.push_back ({ span.start, 1 });
        edges.push_back ({ span.end, -1 });
    }

    std::sort (edges.begin(), edges.end());

    std::vector<BeatSpan> spans;
    int sounding = 0;
    double from = 0.0;

    for (const auto& [beat, delta] : edges)
    {
        const auto before = sounding;
        sounding += delta;

        if (before < 2 && sounding >= 2)
        {
            from = beat;
        }
        else if (before >= 2 && sounding < 2 && beat - from > epsilon)
        {
            if (! spans.empty() && from <= spans.back().end + epsilon)
                spans.back().end = beat;
            else
                spans.push_back ({ from, beat });
        }
    }

    return spans;
}

// The parts of [from, to] clear of `spans` (in beat order) and of `margin`
// either side of each. A single beat (from == to) comes back as itself when it
// is clear of them, and not at all when it is not.
inline std::vector<BeatSpan> outsideSpans (double from, double to, const std::vector<BeatSpan>& spans, double margin = 0.0)
{
    if (from > to)
        std::swap (from, to);

    auto blocked = [&] (const BeatSpan& span, double beat)
    {
        return beat >= span.start - margin && beat <= span.end + margin;
    };

    if (juce::exactlyEqual (from, to))
    {
        if (std::any_of (spans.begin(), spans.end(), [&] (const BeatSpan& s) { return blocked (s, from); }))
            return {};

        return { { from, from } };
    }

    std::vector<BeatSpan> pieces;
    auto at = from;

    for (const auto& span : spans)
    {
        const auto lo = span.start - margin, hi = span.end + margin;

        if (hi < at)
            continue;

        if (lo > to)
            break;

        if (lo > at)
            pieces.push_back ({ at, lo });

        at = juce::jmax (at, hi);
    }

    if (at < to)
        pieces.push_back ({ at, to });

    return pieces;
}

//==============================================================================
// The line a UTAU singer sings a part at by itself, note by note: what the
// piano roll draws, what a drawn pitch (Pattern::Controller::singPitch) is
// measured from, and what a UST's pitch is turned into a drawn one against.

// What the voice does to the pitch (the Inst tab's Vibrato, its Rate,
// Portamento, Snap, Overshoot and Scoop: Generator::VoiceStyle).
struct LineVoice
{
    double vibrato = 0.0, vibratoRate = 5.5, portamentoMs = 40.0;
    double snap = 0.0;
    double overshoot = 0.0, scoop = 0.0;
};

// The stretch of time one note's line governs: from the start of its glide
// in to the start of the next one's, in beats.
struct LineSegment
{
    double from, to;
    double start;    // the note's own start
    voice::sung::Shape shape;
};

// `ordered` is inSingingOrder's. msPerBeat turns the glide's milliseconds
// into beats.
inline std::vector<LineSegment> lineSegments (const std::vector<Note>& ordered, const LineVoice& voice, double msPerBeat)
{
    std::vector<LineSegment> segments;
    segments.reserve (ordered.size());

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& note = ordered[i];
        voice::sung::Shape shape;
        shape.midi = note.getPitch();
        shape.glideMs = juce::jlimit (0.0, 200.0, voice.portamentoMs + note.getSingParam (Note::SingParam::portamento));
        shape.vibrato = juce::jlimit (0.0, 100.0, voice.vibrato + note.getSingParam (Note::SingParam::vibrato));
        shape.vibratoHz = voice.vibratoRate;
        shape.snap = voice.snap;
        shape.overshoot = voice.overshoot;
        shape.scoop = voice.scoop;
        shape.lengthMs = note.getLength() * msPerBeat;

        if (i > 0)
            shape.beforeMidi = ordered[i - 1].getPitch();

        if (i + 1 < ordered.size())
            shape.afterMidi = ordered[i + 1].getPitch();

        double leadBeats = 0.0;

        if (i > 0 && followsOn (ordered[i - 1].getStart(), ordered[i - 1].getLength(), note.getStart()))
        {
            shape.fromMidi = ordered[i - 1].getPitch();
            leadBeats = voice::sung::leadMsOf (shape) / msPerBeat;
        }

        segments.push_back ({ note.getStart() - leadBeats, note.getStart() + note.getLength(), note.getStart(), shape });
    }

    // Where the next note's line takes over, for what in a note depends on
    // it (the vibrato evened into a step up, and faded out).
    for (size_t i = 0; i + 1 < segments.size(); ++i)
        if (segments[i + 1].shape.fromMidi)
            segments[i].shape.handoverMs = (segments[i + 1].from - segments[i].start) * msPerBeat;

    // A note's line gives way where the next one's glide begins.
    for (size_t i = 0; i + 1 < segments.size(); ++i)
        segments[i].to = juce::jmax (segments[i].from, juce::jmin (segments[i].to, segments[i + 1].from));

    return segments;
}

// The line's pitch at a beat (MIDI, with a fraction), or nothing where no
// note sings. A note's own end still counts as the note.
inline std::optional<double> linePitchAt (const std::vector<LineSegment>& segments, double beat, double msPerBeat,
                                          bool withVibrato)
{
    auto it = std::upper_bound (segments.begin(), segments.end(), beat,
                                [] (double b, const LineSegment& s) { return b < s.to; });

    if ((it == segments.end() || beat < it->from) && it != segments.begin() && beat <= std::prev (it)->to + 1.0e-9)
        it = std::prev (it);

    if (it == segments.end() || beat < it->from)
        return std::nullopt;

    const auto ms = (beat - it->start) * msPerBeat;
    return withVibrato ? voice::sung::pitchAt (it->shape, ms) : voice::sung::glidedPitchAt (it->shape, ms);
}

//==============================================================================
// The drawn pitch (Pattern::Controller::singPitch) and chords.

// Where the line is not drawn and the pitch tool draws nothing: where several
// notes sound at once (`chords`, polyphonicSpans'), and the glide into each
// note that starts in one. That glide runs from whichever note the singing
// order put before -- the top of the chord before, or a tune's last note
// into the bass under it -- and plunges across voices; a line there would
// be as meaningless as one inside the chord. In beat order, touching ones
// joined.
inline std::vector<BeatSpan> lineGaps (const std::vector<LineSegment>& segments, const std::vector<BeatSpan>& chords)
{
    constexpr double epsilon = 1.0e-9;
    auto gaps = chords;

    for (const auto& segment : segments)
    {
        const auto inChord = std::any_of (chords.begin(), chords.end(), [&] (const BeatSpan& c)
        {
            return segment.start >= c.start - epsilon && segment.start < c.end - epsilon;
        });

        if (inChord && segment.from < segment.start - epsilon)
            gaps.push_back ({ segment.from, segment.start });
    }

    std::sort (gaps.begin(), gaps.end(), [] (const BeatSpan& a, const BeatSpan& b) { return a.start < b.start; });

    std::vector<BeatSpan> joined;

    for (const auto& gap : gaps)
    {
        if (! joined.empty() && gap.start <= joined.back().end + epsilon)
            joined.back().end = juce::jmax (joined.back().end, gap.end);
        else
            joined.push_back (gap);
    }

    return joined;
}

// Whether the drawn pitch bends anything within a span: the curve is straight
// between its points, so its ends and the points between them say. Under a
// hundredth of a semitone is not heard (the singer rounds it to the cent).
inline bool drawnPitchWithin (const std::vector<Pattern::ControllerPoint>& points, const BeatSpan& span)
{
    constexpr float heard = 0.005f;

    if (std::abs (Pattern::valueOn (points, span.start)) >= heard || std::abs (Pattern::valueOn (points, span.end)) >= heard)
        return true;

    return std::any_of (points.begin(), points.end(), [&] (const Pattern::ControllerPoint& p)
    {
        return p.beat > span.start && p.beat < span.end && std::abs (p.value) >= heard;
    });
}

// A stroke of the pitch tool from `from` to `to`: `valueAt` gives the drawn
// pitch at a beat, written a point every 1/64 of a beat (a sung line moves
// faster than a wheel). Within `untouched` -- where several notes sound at
// once and no line is the one drawn against -- the curve stays exactly as it
// was: the stroke stops short of each such span by the pin
// replaceControllerSpan puts beyond its ends, so the pin lands on the span's
// edge holding what the curve had there.
inline void drawPitchStroke (Pattern& pattern, double from, double to, const std::vector<BeatSpan>& untouched,
                             const std::function<float (double beat)>& valueAt, juce::UndoManager* um)
{
    constexpr double spacing = 1.0 / 64.0;
    constexpr auto controller = Pattern::Controller::singPitch;

    for (const auto& piece : outsideSpans (from, to, untouched, Pattern::spanPinBeats))
    {
        const auto a = piece.start, b = piece.end;
        std::vector<Pattern::ControllerPoint> points { { a, valueAt (a) } };

        for (auto beat = std::floor (a / spacing + 1.0) * spacing; beat < b - 1.0e-9; beat += spacing)
            points.push_back ({ beat, valueAt (beat) });

        if (b > a)
            points.push_back ({ b, valueAt (b) });

        pattern.replaceControllerSpan (controller, a, b, points, um);
    }
}

} // namespace carve::model::singing

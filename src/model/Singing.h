#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "SongModel.h"
#include "voice/Arpasing.h"
#include "voice/SungPitch.h"
#include "voice/UtauLayout.h"
#include "voice/VocalScore.h"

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

//==============================================================================
// Which notes a note carries on from and into.
//
// The notes are sung as one line, in singing order -- but for a chord's.
// Notes starting together are a chord, and only its top note is on the line:
// the line carries on from the note before into the top, and from the top
// into the note after. The rest of the chord are each sung on their own,
// starting from silence and ending into it, under the line. So a chord into a
// chord joins top to top, a tune into a chord joins the tune to the top, and
// a chord into a tune leaves from the top. Notes that start apart, however
// much they overlap -- a strum, notes held under a later one -- are each on
// the line, and sung one after the other.
//
// This is the one place that says so. The sync (the glide into the next
// note and the cut under its head, the lyric a VCV recording is chosen by,
// the notes either side a scoop or an overshoot looks at), the phoneme band,
// the roll's sung line and its marking of notes nothing is recorded for all
// take their neighbours from here. A part in which no two notes start
// together is all line, and every note's neighbours are the ones either side
// of it in singing order.
struct Link
{
    bool onLine = true;                      // the top of its chord, or in no chord at all
    std::optional<size_t> previous, next;    // the note it carries on from, and into (followsOn)
    std::optional<size_t> before, after;     // the line's notes either side, carried on or not
};

// `count` notes in singing order, read through startOf (i) and lengthOf (i)
// -- so the sync can ask of its notes as placed in a clip, cut at its end.
template <typename StartOf, typename LengthOf>
std::vector<Link> linksOf (size_t count, StartOf&& startOf, LengthOf&& lengthOf)
{
    std::vector<Link> links (count);
    std::optional<size_t> last;   // the line's note before

    for (size_t i = 0; i < count; ++i)
    {
        // A chord goes bottom up: all of it but its last note is under the line.
        if (i + 1 < count && juce::exactlyEqual (startOf (i + 1), startOf (i)))
        {
            links[i].onLine = false;
            continue;
        }

        if (last)
        {
            links[i].before = last;
            links[*last].after = i;

            if (followsOn (startOf (*last), lengthOf (*last), startOf (i)))
            {
                links[i].previous = last;
                links[*last].next = i;
            }
        }

        last = i;
    }

    return links;
}

// `ordered` is inSingingOrder's.
inline std::vector<Link> linksOf (const std::vector<Note>& ordered)
{
    return linksOf (ordered.size(), [&] (size_t i) { return ordered[i].getStart(); },
                    [&] (size_t i) { return ordered[i].getLength(); });
}

// The lyric a note follows on from, or empty when it starts a phrase -- what
// Voicebank::resolve takes as its second argument. `ordered` is
// inSingingOrder's, `links` linksOf it, and `index` the note's place in it.
inline juce::String previousLyricOf (const std::vector<Note>& ordered, const std::vector<Link>& links, size_t index)
{
    if (index >= ordered.size() || index >= links.size() || ! links[index].previous)
        return {};

    const auto lyric = ordered[*links[index].previous].getLyric();
    return lyric.isNotEmpty() ? lyric : Note::getDefaultLyric();
}

inline juce::String previousLyricOf (const std::vector<Note>& ordered, size_t index)
{
    return previousLyricOf (ordered, linksOf (ordered), index);
}

// What each note sings, given `sung` in singing order, `links` for the same
// notes, and `phonesOf`, which places a phrase's recordings. The line's words
// are placed together; a note under the line is a word on its own. Each
// note's followsOn is taken from `links`.
template <typename PhonesOf>
std::vector<voice::arpasing::NotePhones> placePhones (const std::vector<voice::arpasing::SungNote>& sung,
                                                      const std::vector<Link>& links, PhonesOf&& phonesOf)
{
    std::vector<voice::arpasing::NotePhones> phones (sung.size());
    std::vector<voice::arpasing::SungNote> line;
    std::vector<size_t> where;

    for (size_t i = 0; i < sung.size() && i < links.size(); ++i)
    {
        auto note = sung[i];
        note.followsOn = links[i].previous.has_value();

        if (links[i].onLine)
        {
            line.push_back (note);
            where.push_back (i);
        }
        else if (auto alone = phonesOf (std::vector<voice::arpasing::SungNote> { note }); ! alone.empty())
        {
            phones[i] = std::move (alone.front());
        }
    }

    const auto placed = phonesOf (line);

    for (size_t k = 0; k < where.size() && k < placed.size(); ++k)
        phones[where[k]] = placed[k];

    return phones;
}

// An English (ARPAsing) bank's, as voice::arpasing::phonesFor places them.
inline std::vector<voice::arpasing::NotePhones> arpasingPhonesFor (const std::vector<voice::arpasing::SungNote>& sung,
                                                                   const std::vector<Link>& links)
{
    return placePhones (sung, links, [] (const auto& notes) { return voice::arpasing::phonesFor (notes); });
}

// Whichever way the bank sings (voice::utau::phonesFor): for one that
// singsPhones().
inline std::vector<voice::arpasing::NotePhones> phonesFor (const voice::Voicebank& bank,
                                                           const std::vector<voice::arpasing::SungNote>& sung,
                                                           const std::vector<Link>& links)
{
    return placePhones (sung, links, [&bank] (const auto& notes) { return voice::utau::phonesFor (bank, notes); });
}

// The voice colour a note is sung in, as the bank numbers them: its own, or
// the generator's.
inline int colourOf (const voice::Voicebank& bank, const Note& note, const juce::String& generatorsColour)
{
    return bank.colourNamed (note.getSingColour().value_or (generatorsColour));
}

//==============================================================================
// Where more than one note sounds at once.
//
// Notes that overlap are not by that alone a chord. A note followed on by the
// next one on the line (linksOf) is cut where that one starts: the singer
// ends its sound under the next one's head (voice::utau::layoutNote, given
// hasNext by the sync), so overlapping notes that start apart are sung one
// after the other, legato. Only notes off the line -- a chord's under its
// top -- and a line note whose chain breaks keep sounding under a later
// one. Those stretches are what this finds.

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
    const auto links = linksOf (ordered);
    std::vector<BeatSpan> spans;
    spans.reserve (ordered.size());

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& note = ordered[i];
        auto end = note.getStart() + note.getLength();

        if (links[i].next)
            end = ordered[*links[i].next].getStart();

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
// The line a singer sings a part at by itself, note by note: what the
// piano roll draws, what a drawn pitch (Pattern::Controller::singPitch) is
// measured from, and what a UST's pitch is turned into a drawn one against.

// The modelled singer plans its pitch itself, out of the whole phrase: its
// Expression and Speed knobs, and which language it reads.
struct ModelledVoice
{
    double strength = 1.0, speed = 1.0;
    bool english = false;
};

// What the voice does to the pitch: a UTAU singer's (the Inst tab's Vibrato,
// its Rate, Portamento, Snap, Overshoot and Scoop: Generator::VoiceStyle), or
// all of it the modelled one's.
struct LineVoice
{
    double vibrato = 0.0, vibratoRate = 5.5, portamentoMs = 40.0;
    double snap = 0.0;
    double overshoot = 0.0, scoop = 0.0;
    std::optional<ModelledVoice> modelled {};
};

// A generator's, as its settings are now; nothing for one whose pitch cannot
// be drawn.
std::optional<LineVoice> lineVoiceOf (const Generator&);

// The stretch of time one note's line governs: from the start of its glide
// in to the start of the next one's, in beats.
struct LineSegment
{
    double from, to;
    double start;    // the note's own start
    voice::sung::Shape shape;

    // The modelled singer's line, one for the whole part, and where on its
    // clock this note starts; the shape is then only the note's own pitch.
    std::shared_ptr<const voice::vocal::PitchLine> modelled {};
    double startSeconds = 0.0;

    // The pitch `ms` after the note's start. The modelled singer's vibrato is
    // never in it: where in its swing that is, only the playing decides.
    double pitchAt (double ms, bool withVibrato) const
    {
        if (modelled != nullptr)
            return modelled->at (startSeconds + ms * 0.001).value_or (shape.midi);

        return withVibrato ? voice::sung::pitchAt (shape, ms) : voice::sung::glidedPitchAt (shape, ms);
    }
};

// `ordered` is inSingingOrder's. msPerBeat turns the glide's milliseconds
// into beats. One segment for each note on the line (linksOf), in order: a
// chord's notes under its top have no line of their own -- they sound where
// several notes do, where no line is drawn (polyphonicSpans).
inline std::vector<LineSegment> lineSegments (const std::vector<Note>& ordered, const LineVoice& voice, double msPerBeat)
{
    const auto links = linksOf (ordered);
    std::vector<LineSegment> segments;
    segments.reserve (ordered.size());

    std::shared_ptr<const voice::vocal::PitchLine> modelled;

    if (voice.modelled)
    {
        std::vector<voice::vocal::PartNote> part;

        for (const auto& note : ordered)
            part.push_back ({ note.getStart() * msPerBeat * 0.001, note.getLength() * msPerBeat * 0.001, note.getPitch(),
                              note.getVelocity(), note.getLyric().toStdString() });

        modelled = std::make_shared<const voice::vocal::PitchLine> (part, voice.modelled->strength, voice.modelled->speed,
                                                                    voice.modelled->english);
    }

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& link = links[i];

        if (! link.onLine)
            continue;

        const auto& note = ordered[i];
        voice::sung::Shape shape;
        shape.midi = note.getPitch();

        // Its line needs no hand-over: it is the same one either side.
        if (modelled != nullptr)
        {
            segments.push_back ({ note.getStart(), note.getStart() + note.getLength(), note.getStart(), shape,
                                  modelled->sings (i) ? modelled : nullptr, note.getStart() * msPerBeat * 0.001 });
            continue;
        }

        shape.glideMs = juce::jlimit (0.0, 200.0, voice.portamentoMs + note.getSingParam (Note::SingParam::portamento));
        shape.vibrato = juce::jlimit (0.0, 100.0, voice.vibrato + note.getSingParam (Note::SingParam::vibrato));
        shape.vibratoHz = voice.vibratoRate;
        shape.snap = voice.snap;
        shape.overshoot = voice.overshoot;
        shape.scoop = voice.scoop;
        shape.lengthMs = note.getLength() * msPerBeat;

        if (link.before)
            shape.beforeMidi = ordered[*link.before].getPitch();

        if (link.after)
            shape.afterMidi = ordered[*link.after].getPitch();

        double leadBeats = 0.0;

        if (link.previous)
        {
            shape.fromMidi = ordered[*link.previous].getPitch();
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

    return it->pitchAt ((beat - it->start) * msPerBeat, withVibrato);
}

//==============================================================================
// The drawn pitch (Pattern::Controller::singPitch) and chords.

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

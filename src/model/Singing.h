#pragma once

#include <algorithm>
#include <optional>
#include <tuple>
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
// The line a UTAU singer sings a part at by itself, note by note: what the
// piano roll draws, what a drawn pitch (Pattern::Controller::singPitch) is
// measured from, and what a UST's pitch is turned into a drawn one against.

// What the voice does to the pitch (the Inst tab's Vibrato, its Rate,
// Portamento, Snap, Overshoot, Scoop and Fall: Generator::VoiceStyle).
struct LineVoice
{
    double vibrato = 0.0, vibratoRate = 5.5, portamentoMs = 40.0;
    double snap = 0.0;
    double overshoot = 0.0, scoop = 0.0, fall = 0.0;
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
        shape.fall = voice.fall;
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
    // it (the vibrato evened into a step up; no fall).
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

} // namespace carve::model::singing

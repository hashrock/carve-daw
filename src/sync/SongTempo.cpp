#include "SongTempo.h"
#include "TempoMap.h"

#include <algorithm>

namespace carve::sync
{

namespace
{
    // The range tracktion's tempo settings kept the song's first tempo in,
    // which old songs were played by (a later change was never clamped).
    double clampedBpm (double bpm)
    {
        return juce::jlimit (20.0, 300.0, bpm);
    }
}

TempoSequence tempoSequenceOf (const model::Song& song)
{
    // The first tempo, which every other is inserted after.
    std::vector<TempoSequence::TempoChange> tempos { { 0.0, clampedBpm (song.getTempo()) } };
    std::vector<TempoSequence::TempoChange> later;
    for (const auto& change : song.getTempoChanges())
    {
        if (change.getStartBeat() <= 0.0)
            tempos.front().bpm = clampedBpm (change.getBpm());
        else
            later.push_back ({ change.getStartBeat(), change.getBpm() });
    }
    // Each goes after the last that starts at or before it.
    std::stable_sort (later.begin(), later.end(), [] (const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
    tempos.insert (tempos.end(), later.begin(), later.end());

    const auto first = song.getTimeSigAt (0.0);
    std::vector<TempoSequence::TimeSigChange> signatures { { 0.0, first.numerator, first.denominator } };
    for (const auto& change : song.getTimeSigChanges())
    {
        if (change.getStartBeat() <= 0.0)
            continue;

        // Through the time the sequence so far gives the beat, back to the
        // nearest whole beat: where tracktion's Edit put a signature, which
        // old songs were played by.
        const TempoSequence sofar (tempos, signatures);
        const auto beat = (double) juce::roundToInt (sofar.toBeats (sofar.toSeconds (change.getStartBeat())));

        // The one in force there; a change on its very beat rewrites it.
        auto at = signatures.size();
        while (at > 1 && signatures[at - 1].startBeat > beat)
            --at;
        const auto signature = change.getSignature();
        if (juce::exactlyEqual (signatures[at - 1].startBeat, beat))
        {
            signatures[at - 1].numerator = signature.numerator;
            signatures[at - 1].denominator = signature.denominator;
            continue;
        }
        signatures.insert (signatures.begin() + (std::ptrdiff_t) at, { beat, signature.numerator, signature.denominator });
    }

    return TempoSequence (tempos, signatures);
}

double songLengthSeconds (const model::Song& song)
{
    return tempoSequenceOf (song).toSeconds (song.getLengthBeats());
}

struct TempoMap::Impl
{
    TempoSequence sequence;
};

TempoMap::TempoMap (const model::Song& song) : impl (std::make_unique<Impl> (Impl { tempoSequenceOf (song) })) {}
TempoMap::~TempoMap() = default;

double TempoMap::secondsAt (double beat) const
{
    return impl->sequence.toSeconds (beat);
}

double TempoMap::beatAt (double seconds) const
{
    return impl->sequence.toBeats (seconds);
}

double TempoMap::bpmAt (double beat) const
{
    return impl->sequence.bpmAt (impl->sequence.toSeconds (beat));
}

} // namespace carve::sync

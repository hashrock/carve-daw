#include "SongTempo.h"
#include "TempoMap.h"

#include <algorithm>

namespace carve::sync
{

namespace
{
    namespace tempo = tracktion::tempo;

    // tracktion's TempoSetting::set: a tempo written to the first setting
    // is kept within its range (one inserted is not).
    double clampedBpm (double bpm)
    {
        return juce::jlimit (tracktion::TempoSetting::minBPM, tracktion::TempoSetting::maxBPM, bpm);
    }

    // tracktion counts a beat by the time signature's denominator unless
    // the engine says otherwise (EngineBehaviour), and Carve's does not.
    constexpr auto lengthOfOneBeat = tempo::LengthOfOneBeat::dependsOnTimeSignature;
}

tempo::Sequence tempoSequenceOf (const model::Song& song)
{
    // The Edit's first tempo, which every other is inserted after: its
    // curve is the 1.0 an Edit starts with, and syncTempoSequence only ever
    // changes its tempo.
    std::vector<tempo::TempoChange> tempos { { tracktion::BeatPosition(), clampedBpm (song.getTempo()), 1.0f } };
    std::vector<tempo::TempoChange> later;
    for (const auto& change : song.getTempoChanges())
    {
        if (change.getStartBeat() <= 0.0)
            tempos.front().bpm = clampedBpm (change.getBpm());
        else
            later.push_back ({ tracktion::BeatPosition::fromBeats (change.getStartBeat()), change.getBpm(), 1.0f });
    }
    // insertTempo puts each after the last that starts at or before it.
    std::stable_sort (later.begin(), later.end(), [] (const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
    tempos.insert (tempos.end(), later.begin(), later.end());

    const auto first = song.getTimeSigAt (0.0);
    std::vector<tempo::TimeSigChange> signatures { { tracktion::BeatPosition(), first.numerator, first.denominator, false } };
    for (const auto& change : song.getTimeSigChanges())
    {
        if (change.getStartBeat() <= 0.0)
            continue;

        // insertTimeSig (BeatPosition): through the time the sequence so
        // far gives the beat, back to the nearest whole beat.
        const tempo::Sequence sofar (tempos, signatures, lengthOfOneBeat);
        const auto beat = tracktion::roundToNearestBeat (
            sofar.toBeats (sofar.toTime (tracktion::BeatPosition::fromBeats (change.getStartBeat()))));

        // The one in force there; a change on its very beat rewrites it.
        auto at = signatures.size();
        while (at > 1 && signatures[at - 1].startBeat > beat)
            --at;
        const auto signature = change.getSignature();
        if (signatures[at - 1].startBeat == beat)
        {
            signatures[at - 1].numerator = signature.numerator;
            signatures[at - 1].denominator = signature.denominator;
            continue;
        }
        auto inserted = signatures[at - 1];
        inserted.startBeat = beat;
        inserted.numerator = signature.numerator;
        inserted.denominator = signature.denominator;
        signatures.insert (signatures.begin() + (std::ptrdiff_t) at, inserted);
    }

    return tempo::Sequence (std::move (tempos), std::move (signatures), lengthOfOneBeat);
}

double songLengthSeconds (const model::Song& song)
{
    return tempoSequenceOf (song).toTime (tracktion::BeatPosition::fromBeats (song.getLengthBeats())).inSeconds();
}

struct TempoMap::Impl
{
    tracktion::tempo::Sequence sequence;
};

TempoMap::TempoMap (const model::Song& song) : impl (std::make_unique<Impl> (Impl { tempoSequenceOf (song) })) {}
TempoMap::~TempoMap() = default;

double TempoMap::secondsAt (double beat) const
{
    return impl->sequence.toTime (tracktion::BeatPosition::fromBeats (beat)).inSeconds();
}

double TempoMap::beatAt (double seconds) const
{
    return impl->sequence.toBeats (tracktion::TimePosition::fromSeconds (seconds)).inBeats();
}

double TempoMap::bpmAt (double beat) const
{
    return impl->sequence.getBpmAt (impl->sequence.toTime (tracktion::BeatPosition::fromBeats (beat)));
}

} // namespace carve::sync

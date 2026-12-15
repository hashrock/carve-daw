#include "SongTempo.h"
#include "TempoMap.h"

#include <algorithm>

namespace carve::sync
{

TempoSequence tempoSequenceOf (const model::Song& song)
{
    // The first tempo, which every other is inserted after. As the model has
    // it, which is what carve-core is handed (CoreSong.cpp).
    std::vector<TempoSequence::TempoChange> tempos { { 0.0, song.getTempo() } };
    std::vector<TempoSequence::TempoChange> later;
    for (const auto& change : song.getTempoChanges())
    {
        if (change.getStartBeat() <= 0.0)
            tempos.front().bpm = change.getBpm();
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

        // On its own beat, which need not be a whole one: the second bar of
        // 9/8 starts at 4.5. They come in order; two on one beat are the last.
        const auto signature = change.getSignature();
        if (juce::exactlyEqual (signatures.back().startBeat, change.getStartBeat()))
            signatures.pop_back();
        signatures.push_back ({ change.getStartBeat(), signature.numerator, signature.denominator });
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

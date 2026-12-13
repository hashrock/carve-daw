// TEMPORARY: compares sync::TempoSequence with the tracktion sequence it replaces.
#include <tracktion_engine/tracktion_engine.h>
#include <catch2/catch_test_macros.hpp>
#include <random>
#include "sync/SongTempo.h"

namespace carve::sync::old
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

}
using namespace carve;
TEST_CASE ("TempoSequence matches tracktion's", "[tempo-legacy]")
{
    std::mt19937 rng (1234);
    auto uni = [&] (double a, double b) { return std::uniform_real_distribution<double> (a, b) (rng); };
    long checked = 0;
    for (int round = 0; round < 3000; ++round)
    {
        auto song = model::Song::create ("T");
        juce::UndoManager um;
        song.setTempo (uni (10, 400), &um);
        const int nt = (int) uni (0, 6);
        for (int i = 0; i < nt; ++i)
            song.addTempoChange (std::floor (uni (0, 64) * (round % 3 == 0 ? 1 : 4)) / (round % 3 == 0 ? 1 : 4), uni (20, 300), &um);
        const int ns = (int) uni (0, 5);
        for (int i = 0; i < ns; ++i)
            song.addTimeSigChange (std::floor (uni (0, 64)), { (int) uni (1, 13), 1 << (int) uni (0, 4) }, &um);
        const auto a = sync::old::tempoSequenceOf (song);
        const auto b = sync::tempoSequenceOf (song);
        auto pa = tracktion::tempo::Sequence::Position (a);
        auto pb = sync::TempoSequence::Position (b);
        for (int k = 0; k < 200; ++k)
        {
            const double beat = k < 100 ? uni (-4, 80) : std::floor (uni (0, 80) * 4) / 4;
            const double sec = uni (-1, 60);
            REQUIRE (a.toTime (tracktion::BeatPosition::fromBeats (beat)).inSeconds() == b.toSeconds (beat));
            REQUIRE (a.toBeats (tracktion::TimePosition::fromSeconds (sec)).inBeats() == b.toBeats (sec));
            REQUIRE (a.getBpmAt (tracktion::TimePosition::fromSeconds (sec)) == b.bpmAt (sec));
            const double t = k % 3 == 0 ? uni (0, 60) : k * 0.05;
            pa.set (tracktion::TimePosition::fromSeconds (t));
            pb.set (t);
            REQUIRE (pa.getTempo() == pb.getTempo());
            REQUIRE (pa.getTimeSignature().numerator == pb.getTimeSignature().numerator);
            REQUIRE (pa.getTimeSignature().denominator == pb.getTimeSignature().denominator);
            REQUIRE (pa.getPPQTime() == pb.getPpqTime());
            REQUIRE (pa.getPPQTimeOfBarStart() == pb.getPpqTimeOfBarStart());
            ++checked;
        }
    }
    INFO (checked);
    CHECK (checked > 0);
}

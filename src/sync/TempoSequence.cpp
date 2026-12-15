#include "TempoSequence.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace carve::sync
{

// Every product is made apart from the sum it goes into, as tracktion's
// operators made them: a compiler may fuse a multiply and an add written in
// one expression into one instruction, which rounds once where two steps
// round twice, and a time would then differ in its last bit from the one
// tracktion gave. Written as separate statements or calls, they are not.

static double beatsIn (double seconds, const auto& section)  { return seconds * section.beatsPerSecond; }
static double secondsIn (double beats, const auto& section)  { return section.secondsPerBeat * beats; }

// A bar in quarter notes, as model::TimeSignature::getBeatsPerBar has it.
static double beatsPerBar (const auto& section)  { return section.numerator * 4.0 / section.denominator; }

TempoSequence::TempoSequence (const std::vector<TempoChange>& tempos, const std::vector<TimeSigChange>& timeSigs)
{
    assert (! tempos.empty() && ! timeSigs.empty());

    std::vector<double> beatsWithChanges;
    beatsWithChanges.reserve (tempos.size() + timeSigs.size() + 1);
    for (const auto& tempo : tempos)
        beatsWithChanges.push_back (tempo.startBeat);
    for (const auto& timeSig : timeSigs)
        beatsWithChanges.push_back (timeSig.startBeat);
    beatsWithChanges.push_back (0.0);   // where tracktion's one key change was
    std::sort (beatsWithChanges.begin(), beatsWithChanges.end());
    beatsWithChanges.erase (std::unique (beatsWithChanges.begin(), beatsWithChanges.end()), beatsWithChanges.end());

    double time = 0.0;
    double beatNum = 0.0;
    size_t tempoIdx = 0;
    size_t timeSigIdx = 0;
    auto currTempo = tempos[tempoIdx++];
    auto currTimeSig = timeSigs[timeSigIdx++];

    for (size_t i = 0; i < beatsWithChanges.size(); ++i)
    {
        const auto currentBeat = beatsWithChanges[i];

        while (tempoIdx < tempos.size() && tempos[tempoIdx].startBeat == currentBeat)
            currTempo = tempos[tempoIdx++];

        const bool newSignature = timeSigIdx < timeSigs.size() && timeSigs[timeSigIdx].startBeat == currentBeat;
        if (newSignature)
            currTimeSig = timeSigs[timeSigIdx++];

        // A tempo that another follows went through tracktion's curve code,
        // which for a step hands back the tempo it starts with as a float.
        const bool nextTempoValid = tempoIdx < tempos.size();
        const double bpm = nextTempoValid ? (double) (float) currTempo.bpm : currTempo.bpm;

        const double numBeats = (i < beatsWithChanges.size() - 1) ? beatsWithChanges[i + 1] - currentBeat
                                                                  : 1.0e6;

        Section it;
        it.bpm = bpm;
        it.numerator = currTimeSig.numerator;
        it.denominator = currTimeSig.denominator;
        it.startTime = time;
        it.startBeat = beatNum;
        it.secondsPerBeat = 60.0 / bpm;
        it.beatsPerSecond = 1.0 / it.secondsPerBeat;
        it.timeOfFirstBar = time;

        // A signature starts a bar where it starts, cutting the one before it
        // short if it must (as Song::toBarsAndBeats counts). A tempo changes
        // nothing about the bars: the next line is where it was going to be.
        if (! sections.empty() && ! newSignature)
        {
            const auto& prev = sections.back();
            const auto lastKnownBar = prev.startBeat + prev.beatsUntilFirstBar;
            const auto barsSince = std::ceil ((it.startBeat - lastKnownBar) / beatsPerBar (prev) - 1.0e-5);
            it.beatsUntilFirstBar = lastKnownBar + barsSince * beatsPerBar (prev) - it.startBeat;
            const auto untilFirstBar = it.beatsUntilFirstBar * it.secondsPerBeat;
            it.timeOfFirstBar = time + untilFirstBar;
        }

        sections.push_back (it);

        const auto sectionLength = numBeats * it.secondsPerBeat;
        time = time + sectionLength;
        beatNum = beatNum + numBeats;
    }
}

double TempoSequence::toBeats (double seconds) const
{
    for (auto i = sections.size(); --i > 0;)
    {
        const auto& it = sections[i];
        if (it.startTime <= seconds)
            return it.startBeat + beatsIn (seconds - it.startTime, it);
    }

    const auto& it = sections[0];
    return it.startBeat + beatsIn (seconds - it.startTime, it);
}

double TempoSequence::toSeconds (double beat) const
{
    for (auto i = sections.size(); i-- > 0;)
    {
        const auto& it = sections[i];
        if (beat - it.startBeat >= 0.0)
            return it.startTime + secondsIn (beat - it.startBeat, it);
    }

    const auto& it = sections[0];
    return it.startTime + secondsIn (beat - it.startBeat, it);
}

double TempoSequence::bpmAt (double seconds) const
{
    for (auto i = sections.size(); i-- > 0;)
        if (sections[i].startTime <= seconds || i == 0)
            return sections[i].bpm;

    return 120.0;
}

std::vector<std::pair<double, double>> TempoSequence::tempoSteps() const
{
    std::vector<std::pair<double, double>> steps;
    steps.reserve (sections.size());
    for (const auto& it : sections)
        steps.emplace_back (it.startTime, it.bpm);
    return steps;
}

double TempoSequence::beatsPerSecondAt (double seconds) const
{
    for (auto i = sections.size(); i-- > 0;)
        if (sections[i].startTime <= seconds || i == 0)
            return sections[i].beatsPerSecond;

    return 2.0;
}

void TempoSequence::Position::set (double seconds)
{
    const auto maxIndex = sequence.sections.size() - 1;

    if (seconds >= time)
    {
        while (index < maxIndex && sequence.sections[index + 1].startTime <= seconds)
            ++index;
    }
    else
    {
        while (index > 0 && sequence.sections[index].startTime > seconds)
            --index;
    }

    time = seconds;
}

double TempoSequence::Position::getTempo() const
{
    return sequence.sections[index].bpm;
}

TempoSequence::TimeSignature TempoSequence::Position::getTimeSignature() const
{
    const auto& it = sequence.sections[index];
    return { it.numerator, it.denominator };
}

double TempoSequence::Position::getPpqTime() const
{
    const auto& it = sequence.sections[index];
    const auto beatsSinceStart = (time - it.startTime) * it.beatsPerSecond;
    return it.startBeat + beatsSinceStart;
}

double TempoSequence::Position::getPpqTimeOfBarStart() const
{
    for (int i = int (index) + 1; --i >= 0;)
    {
        const auto& it = sequence.sections[(size_t) i];
        const auto beatsSinceFirstBar = (time - it.timeOfFirstBar) * it.beatsPerSecond;

        if (beatsSinceFirstBar >= -it.beatsUntilFirstBar || i == 0)
        {
            const double lastBarSinceFirstBar = beatsPerBar (it) * std::floor (beatsSinceFirstBar / beatsPerBar (it));
            return it.startBeat + (it.beatsUntilFirstBar + lastBarSinceFirstBar);
        }
    }

    return 0.0;
}

} // namespace carve::sync

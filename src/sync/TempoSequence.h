#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace carve::sync
{

// A song's tempo and time signature changes, laid out as sections that turn
// beats into seconds and back. Tempo changes are steps (a new tempo starts on
// its beat), and a beat is a quarter note whatever the signature: what the
// model counts in (Song::secondsFromBeats, TimeSignature::getBeatsPerBar) and
// what carve-core plays by. A signature says only where the bar lines are.
// (Under tracktion a beat was the signature's denominator, which left a song
// in x/8 half its length in an export, and a singer's sounds out of place.)
//
// This replaced tracktion's tempo::Sequence, and does the same arithmetic in
// the same order -- including the float its curve code rounded a tempo that
// another follows through -- so every time a song is placed at comes out
// bit-for-bit as it did, and so do the renders. Change it only knowing that
// moves notes by a sample here and there in old songs.
class TempoSequence
{
public:
    struct TempoChange
    {
        double startBeat = 0.0;
        double bpm = 120.0;
    };

    struct TimeSigChange
    {
        double startBeat = 0.0;
        int numerator = 4;
        int denominator = 4;
    };

    struct TimeSignature
    {
        int numerator = 4;
        int denominator = 4;
    };

    // Both start with a change at beat 0, and are in order of beat.
    TempoSequence (const std::vector<TempoChange>& tempos, const std::vector<TimeSigChange>& timeSigs);

    double toSeconds (double beat) const;
    double toBeats (double seconds) const;
    double bpmAt (double seconds) const;
    double beatsPerSecondAt (double seconds) const;

    // Each section's start in seconds and its tempo, in order: what
    // Position::getTempo reads at a time (the last section starting at or
    // before it, or the first). For carve-core, which looks the tempo up
    // the same way (carve-core/src/native.rs).
    std::vector<std::pair<double, double>> tempoSteps() const;

    // Walks the sections from where it last was, for a caller that moves
    // through time block by block. Holds a reference to its sequence.
    class Position
    {
    public:
        explicit Position (const TempoSequence& s) : sequence (s) {}

        void set (double seconds);

        double getTempo() const;
        TimeSignature getTimeSignature() const;
        double getPpqTime() const;            // quarter notes since the song's start
        double getPpqTimeOfBarStart() const;  // the same, for the bar this is in

    private:
        const TempoSequence& sequence;
        size_t index = 0;
        double time = 0.0;
    };

private:
    struct Section
    {
        double bpm = 0.0;
        double startTime = 0.0;
        double startBeat = 0.0;
        double secondsPerBeat = 0.0;
        double beatsPerSecond = 0.0;
        double timeOfFirstBar = 0.0;
        double beatsUntilFirstBar = 0.0;
        int numerator = 4;
        int denominator = 4;
    };

    std::vector<Section> sections;
};

// A time as a sample count at `sampleRate`, rounded half away from zero: the
// rounding every time a song was placed at went through under tracktion.
inline std::int64_t toSamples (double seconds, double sampleRate)
{
    return static_cast<std::int64_t> ((seconds * sampleRate) + (seconds >= 0.0 ? 0.5 : -0.5));
}

} // namespace carve::sync

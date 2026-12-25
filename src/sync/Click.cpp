#include "Click.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace carve::sync
{

namespace
{
    constexpr double secondsAhead = 700.0;   // longer than any take (AudioRecording::longestSeconds)
    constexpr double clickSeconds = 0.04;
    constexpr float level = 0.35f;

    double clickLength (model::TimeSignature sig)  { return 4.0 / juce::jmax (1, sig.denominator); }
} // namespace

double Click::countInSeconds (const model::Song& song, const TempoMap& tempo, double fromBeat, int bars)
{
    return bars * song.getTimeSigAt (fromBeat).getBeatsPerBar() * 60.0 / tempo.bpmAt (fromBeat);
}

Click::Beats Click::beatsOf (const model::Song& song, const TempoMap& tempo, double fromBeat, double rate, bool metronome, int countInBars)
{
    Beats beats;
    const auto at = [rate] (double seconds) { return (std::int64_t) std::llround (seconds * rate); };

    if (countInBars > 0)
    {
        const auto sig = song.getTimeSigAt (fromBeat);
        const auto each = clickLength (sig) * 60.0 / tempo.bpmAt (fromBeat);
        for (int i = 0; i < sig.numerator * countInBars; ++i)
            beats.count.push_back ({ at (i * each), i % sig.numerator == 0 });
    }

    if (metronome)
    {
        // Bars are counted from the start or from the last change of signature.
        double beat = 0.0;
        int inBar = 0;
        const auto until = tempo.secondsAt (fromBeat) + secondsAhead;
        for (;;)
        {
            if (song.findTimeSigChangeAt (beat))
                inBar = 0;
            const auto seconds = tempo.secondsAt (beat);
            if (seconds > until)
                break;
            const auto sig = song.getTimeSigAt (beat);
            beats.song.push_back ({ at (seconds), inBar == 0 });
            inBar = (inBar + 1) % juce::jmax (1, sig.numerator);
            beat += clickLength (sig);
        }
    }

    return beats;
}

void Click::process (float* left, float* right, int numSamples, std::int64_t songEnd, std::int64_t counting) noexcept
{
    const auto before = std::exchange (lastSongEnd, songEnd);
    if (beats == nullptr)
    {
        counted = -1;
        age = -1;
        return;
    }

    // The count runs by itself once begun: the player lets the song go early
    // by as much as the song is heard late.
    if (counting > 0 && counted < 0)
        counted = 0;
    if (songEnd < 0 && counting == 0)
        counted = -1;   // stopped

    if (counted >= 0)
    {
        clicksBetween (beats->count, counted, counted + numSamples, 0, left, right, numSamples);
        counted += numSamples;
        if (counting == 0 && (beats->count.empty() || counted > beats->count.back().sample))
            counted = -1;
        else if (songEnd < 0)
            return;
    }

    if (songEnd >= 0 && (before < 0 || songEnd > before))
    {
        // As much of the block as the song moved in it: from where it was
        // held, or, sent elsewhere, the whole block.
        const auto moved = before >= 0 ? std::min<std::int64_t> (songEnd - before, numSamples) : numSamples;
        clicksBetween (beats->song, songEnd - moved, songEnd, numSamples - (int) moved, left, right, numSamples);
    }
    else
        render (left, right, 0, numSamples);
}

// Sounds what is left of the last click and the beats in from..to, `from`
// being `offset` into the block.
void Click::clicksBetween (const std::vector<Beat>& in, std::int64_t from, std::int64_t to, int offset,
                           float* left, float* right, int numSamples) noexcept
{
    int done = 0;
    auto next = std::lower_bound (in.begin(), in.end(), from, [] (const Beat& b, std::int64_t s) { return b.sample < s; });
    for (; next != in.end() && next->sample < to; ++next)
    {
        const auto at = juce::jlimit (0, numSamples, offset + (int) (next->sample - from));
        render (left, right, done, at);
        done = at;
        age = 0;
        ageIsBar = next->isBar;
    }
    render (left, right, done, numSamples);
}

void Click::render (float* left, float* right, int from, int to) noexcept
{
    const auto length = (int) (clickSeconds * rate);
    for (int i = from; i < to && age >= 0; ++i)
    {
        const auto t = (double) age / rate;
        const auto x = level * (float) (std::sin (2.0 * std::numbers::pi * (ageIsBar ? 1760.0 : 1175.0) * t) * std::exp (-t * 110.0));
        left[i] += x;
        if (right != nullptr)
            right[i] += x;
        if (++age >= length)
            age = -1;
    }
}

} // namespace carve::sync

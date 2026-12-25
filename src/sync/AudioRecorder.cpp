#include "AudioRecorder.h"

#include <algorithm>
#include <cmath>

#include "base/RealtimeScope.h"

namespace carve::sync
{

namespace
{
    constexpr double ringSeconds = 5.0;
    constexpr double headerEverySeconds = 2.0;
    constexpr int bitsPerSample = 24;
} // namespace

//==============================================================================
// One take: the ring between the audio thread and the disk, and what places
// it in the song.
class AudioRecorder::Writing final : private juce::Thread
{
public:
    Writing (const Setup& s, std::unique_ptr<juce::AudioFormatWriter> w)
        : juce::Thread ("Audio take"), setup (s), writer (std::move (w)),
          fifo ((int) (s.rate * ringSeconds)),
          ring (s.numChannels, fifo.getTotalSize())
    {
        // Fetched once, here: getWritePointer also writes a flag of the
        // buffer's, which the writer reads.
        for (int ch = 0; ch < ring.getNumChannels(); ++ch)
            into[(size_t) ch] = ring.getWritePointer (ch);
        startThread();
    }

    ~Writing() override  { stop(); }

    // Writes what is left. Not while the audio thread can still push.
    void stop()
    {
        signalThreadShouldExit();
        notify();
        stopThread (-1);
    }

    //==========================================================================
    // The audio thread's.

    // `heard`: where in the song, in seconds, the output is at this block's
    // first sample (sameBlock), or negative.
    void push (const float* const* inputs, int numInputs, int numSamples, double hostTimeNs, double heard) noexcept
    {
        const auto at = taken.load (std::memory_order_relaxed);

        if (hostTimeNs >= 0.0 && numStamps < (int) stamps.size())
            stamps[(size_t) numStamps++] = { hostTimeNs, (double) at };
        if (heard >= 0.0 && ! anchor)
            anchor = Anchor { heard, (double) at };

        taken.store (at + numSamples, std::memory_order_relaxed);

        // No room: this block will be silence in the file, so that what comes
        // after it stays where it was played.
        if (fifo.getFreeSpace() < numSamples)
        {
            lost.fetch_add (numSamples, std::memory_order_release);
            return;
        }
        // What was lost comes before this block in the file. The writer has
        // to have dealt with one gap before another can be told of.
        if (const auto gap = lost.load (std::memory_order_acquire); gap > gapsTold)
        {
            if (gapLength.load (std::memory_order_acquire) != 0)
            {
                lost.fetch_add (numSamples, std::memory_order_release);
                return;
            }
            gapAt = pushed;
            gapLength.store (gap - gapsTold, std::memory_order_release);
            gapsTold = gap;
        }

        const auto scope = fifo.write (numSamples);
        for (int ch = 0; ch < ring.getNumChannels(); ++ch)
        {
            // A mono input into a stereo take is heard on both sides.
            const auto* from = numInputs > 0 ? inputs[std::min (ch, numInputs - 1)] : nullptr;
            const auto copy = [&] (int to, int offset, int num)
            {
                if (num <= 0)
                    return;
                if (from != nullptr)
                    juce::FloatVectorOperations::copy (into[(size_t) ch] + to, from + offset, num);
                else
                    juce::FloatVectorOperations::clear (into[(size_t) ch] + to, num);
            };
            copy (scope.startIndex1, 0, scope.blockSize1);
            copy (scope.startIndex2, scope.blockSize1, scope.blockSize2);
        }
        pushed += numSamples;
    }

    // The song is at `seconds` as a sample stamped `hostTimeNs` goes out.
    void songAt (double seconds, double hostTimeNs) noexcept
    {
        if (! hostAnchor)
            hostAnchor = HostAnchor { seconds, hostTimeNs };
    }

    //==========================================================================
    // Any thread's.
    std::int64_t getNumTaken() const  { return taken.load (std::memory_order_relaxed); }
    bool hasFailed() const            { return failed.load(); }

    // After stop().
    Take getTake() const
    {
        Take t;
        t.file = setup.file;
        t.seconds = (double) written / setup.rate;
        t.lostSeconds = (double) lost.load() / setup.rate;
        t.clipped = clipped;
        t.complete = ! failed.load();
        t.songAtStart = songAtStart();
        return t;
    }

    const Setup setup;

private:
    struct Anchor      { double song, sample; };
    struct HostAnchor  { double song, hostTimeNs; };
    struct Stamp       { double hostTimeNs, sample; };

    std::optional<double> songAtStart() const
    {
        if (setup.alignment == Alignment::sameBlock)
        {
            if (! anchor)
                return {};
            return anchor->song - anchor->sample / setup.rate - setup.latencySeconds;
        }

        if (! hostAnchor || numStamps == 0)
            return {};

        // When the first sample came in: a stamp may be off by half a
        // millisecond (a USB microphone's are), their mean is not. From the
        // first, so that nothing is lost of numbers this large.
        double sum = 0.0;
        for (int i = 0; i < numStamps; ++i)
            sum += (stamps[(size_t) i].hostTimeNs - stamps[0].hostTimeNs) - stamps[(size_t) i].sample * 1.0e9 / setup.rate;
        const auto sinceFirstStamp = sum / numStamps;
        const auto ns = (stamps[0].hostTimeNs - hostAnchor->hostTimeNs) + sinceFirstStamp;
        return hostAnchor->song + ns * 1.0e-9 - setup.latencySeconds;
    }

    void run() override
    {
        const auto headerEvery = (std::int64_t) (headerEverySeconds * setup.rate);
        auto headerAt = headerEvery;

        while (! threadShouldExit())
        {
            drain();
            if (written >= headerAt)
            {
                writer->flush();
                headerAt = written + headerEvery;
            }
            wait (20);
        }

        drain();
        // Lost with nothing after it to say so.
        if (const auto left = lost.load() - silenced; left > 0)
            writeSilence (left);
        writer.reset();   // the header, for good
    }

    void drain()
    {
        for (;;)
        {
            auto num = fifo.getNumReady();
            const auto gap = gapLength.load (std::memory_order_acquire);

            if (gap != 0 && gapAt == read)
            {
                writeSilence (gap);
                gapLength.store (0, std::memory_order_release);
                continue;
            }
            if (gap != 0)
                num = (int) std::min<std::int64_t> (num, gapAt - read);
            if (num <= 0)
                return;

            const auto scope = fifo.read (num);
            write (scope.startIndex1, scope.blockSize1);
            write (scope.startIndex2, scope.blockSize2);
            read += num;
        }
    }

    void write (int start, int num)
    {
        if (num <= 0)
            return;
        clipped = clipped || ring.getMagnitude (start, num) >= 0.9999f;
        if (! failed.load() && ! writer->writeFromAudioSampleBuffer (ring, start, num))
            failed = true;
        if (! failed.load())
            written += num;
    }

    void writeSilence (std::int64_t num)
    {
        juce::AudioBuffer<float> silence (ring.getNumChannels(), 4096);
        silence.clear();
        silenced += num;
        while (num > 0 && ! failed.load())
        {
            const auto now = (int) std::min<std::int64_t> (num, silence.getNumSamples());
            if (! writer->writeFromAudioSampleBuffer (silence, 0, now))
                failed = true;
            else
                written += now;
            num -= now;
        }
    }

    std::unique_ptr<juce::AudioFormatWriter> writer;
    juce::AbstractFifo fifo;
    juce::AudioBuffer<float> ring;
    std::array<float*, 2> into {};

    // The audio thread's, read once it has stopped pushing.
    std::array<Stamp, 256> stamps {};
    int numStamps = 0;
    std::optional<Anchor> anchor;
    std::optional<HostAnchor> hostAnchor;
    std::int64_t pushed = 0, gapsTold = 0;

    std::atomic<std::int64_t> taken { 0 }, lost { 0 };
    // One gap at a time, from the audio thread to the writer: gapAt is
    // written before gapLength says there is one.
    std::int64_t gapAt = 0;
    std::atomic<std::int64_t> gapLength { 0 };

    // The writer's.
    std::int64_t read = 0, written = 0, silenced = 0;
    bool clipped = false;
    std::atomic<bool> failed { false };
};

//==============================================================================
AudioRecorder::AudioRecorder() = default;
AudioRecorder::~AudioRecorder() = default;

juce::Result AudioRecorder::start (const Setup& setup)
{
    jassert (writing == nullptr && setup.rate > 0.0 && setup.numChannels > 0 && setup.numChannels <= 2);

    if (const auto made = setup.file.getParentDirectory().createDirectory(); made.failed())
        return made;

    std::unique_ptr<juce::OutputStream> out = setup.file.createOutputStream();
    if (out == nullptr)
        return juce::Result::fail ("Cannot write " + setup.file.getFullPathName());

    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions {}
                                                .withSampleRate (setup.rate)
                                                .withNumChannels (setup.numChannels)
                                                .withBitsPerSample (bitsPerSample));
    if (writer == nullptr)
        return juce::Result::fail ("Cannot record at " + juce::String (setup.rate) + " Hz");

    auto next = std::make_unique<Writing> (setup, std::move (writer));
    replace (std::move (next));
    return juce::Result::ok();
}

std::unique_ptr<AudioRecorder::Writing> AudioRecorder::replace (std::unique_ptr<Writing> next)
{
    const juce::SpinLock::ScopedLockType input (inputLock), played (playedLock);
    return std::exchange (writing, std::move (next));
}

double AudioRecorder::getSeconds() const
{
    return writing != nullptr ? (double) writing->getNumTaken() / writing->setup.rate : 0.0;
}

bool AudioRecorder::hasFailed() const
{
    return writing != nullptr && writing->hasFailed();
}

std::optional<AudioRecorder::Take> AudioRecorder::finish()
{
    const auto done = replace (nullptr);
    if (done == nullptr)
        return {};
    done->stop();
    return done->getTake();
}

float AudioRecorder::takePeak (int channel)
{
    return peaks[(size_t) juce::jlimit (0, 1, channel)].exchange (0.0f);
}

void AudioRecorder::note (const float* const* inputs, int numInputs, int numSamples) noexcept
{
    for (int ch = 0; ch < std::min (2, numInputs); ++ch)
    {
        if (inputs[ch] == nullptr)
            continue;
        const auto range = juce::FloatVectorOperations::findMinAndMax (inputs[ch], numSamples);
        const auto peak = std::max (std::abs (range.getStart()), std::abs (range.getEnd()));
        auto& held = peaks[(size_t) ch];
        auto was = held.load (std::memory_order_relaxed);
        while (peak > was && ! held.compare_exchange_weak (was, peak)) {}
    }
}

void AudioRecorder::input (const float* const* inputs, int numInputs, int numSamples, double hostTimeNs) noexcept
{
    CARVE_REALTIME_SCOPE;
    note (inputs, numInputs, numSamples);
    const juce::SpinLock::ScopedTryLockType tl (inputLock);
    if (tl.isLocked() && writing != nullptr)
        writing->push (inputs, numInputs, numSamples, hostTimeNs, -1.0);
}

void AudioRecorder::blockPlayed (const Block& b) noexcept
{
    CARVE_REALTIME_SCOPE;
    const bool bothWays = b.numInputs > 0 && b.inputs != nullptr;
    if (bothWays)
        note (b.inputs, b.numInputs, b.numSamples);

    const juce::SpinLock::ScopedTryLockType tl (playedLock);
    if (! tl.isLocked() || writing == nullptr)
    {
        lastSongEnd = b.songEnd;
        return;
    }

    // Only a block the song ran straight through says where it is: held at a
    // start until its first sound arrives, or sent elsewhere, it does not.
    const bool running = b.songEnd >= 0 && lastSongEnd >= 0 && b.songEnd - lastSongEnd == b.numSamples;
    lastSongEnd = b.songEnd;
    const auto songAtBlock = running ? (double) (b.songEnd - b.numSamples) / b.rate : -1.0;

    if (writing->setup.alignment == Alignment::sameBlock)
    {
        if (bothWays)
            writing->push (b.inputs, b.numInputs, b.numSamples, -1.0, songAtBlock);
    }
    else if (running && b.hostTimeNs >= 0.0)
        writing->songAt (songAtBlock, b.hostTimeNs);
}

//==============================================================================
std::optional<TakePlacement> placeTake (const AudioRecorder::Take& take, double startSeconds, double manualOffsetSeconds)
{
    if (! take.songAtStart)
        return {};

    const auto fileStart = *take.songAtStart + manualOffsetSeconds;
    TakePlacement p;
    p.startSeconds = std::max (startSeconds, fileStart);
    p.offsetSeconds = p.startSeconds - fileStart;
    p.lengthSeconds = take.seconds - p.offsetSeconds;
    if (p.lengthSeconds < model::AudioClip::minLengthSeconds - 1.0e-6)   // rounding
        return {};
    return p;
}

} // namespace carve::sync

#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "LiveShared.h"
#include "ReferencePlayerKernel.h"

namespace carve::plugins
{

// What a soloed reference track plays: the last plugin but one on the master,
// after the master's effects and the mastering chain, so the reference
// replaces the mix entirely. Nothing soloed (A), it passes the mix through
// and measures its loudness; a reference soloed (B), it plays that track's
// clips at the song's position instead, so the two can be flipped between
// mid-phrase. Matched, the reference is played at the mix's loudness --
// integrated LUFS, BS.1770 -- since the louder of two things always sounds
// better and the comparison is meant to be about everything else.
//
// It is not part of the song: carve-core plays it at the master's end while
// the app listens (sync::Listening::monitors), and the app tells this which
// clips to play. Never in a render -- an export is the mix, whatever is
// soloed.
//
// The playing is ReferencePlayerKernel's, from the Shared LiveShared keeps
// under `key`, which carve-core plays from too. This keeps what is not the
// audio thread's: the files, read on a thread of its own and handed to the
// kernel through that Shared.
class ReferencePlayer
{
public:
    explicit ReferencePlayer (const juce::String& key);
    ~ReferencePlayer();

    using Clip = ReferencePlayerKernel::Clip;
    using Spectrum = ReferencePlayerKernel::Spectrum;

    // What to play. Files are read on a thread of their own and kept while
    // any clip uses them; until the new set is ready the old one plays.
    // timeShift moves the song's clock, for Pattern mode: that loops from
    // zero, and plays the reference from its first clip.
    void setClips (std::vector<Clip>, float trimDb, bool levelMatched, double timeShiftSeconds);

    // The rate the files are brought to: the device's, which carve-core
    // plays at. Nothing is read until it is known.
    void setPlaybackRate (double);

    // B (true) or A.
    void setListening (bool shouldPlayReference)  { getShared().listening.store (shouldPlayReference, std::memory_order_relaxed); }
    bool isListening() const                      { return getShared().listening.load (std::memory_order_relaxed); }

    enum class Status { none, loading, ready, failed };
    Status getStatus() const  { return status.load (std::memory_order_relaxed); }

    // Integrated loudness of the reference as placed, and of the mix as
    // played since playback last started (or before, if nothing has been
    // played since). -inf for not known.
    double getReferenceLufs() const  { return referenceLufs.load (std::memory_order_relaxed); }
    double getMixLufs() const        { return getShared().mixLufs.load (std::memory_order_relaxed); }

    // The gain the reference is played at now, in dB.
    double getReferenceGainDb() const  { return getShared().appliedGainDb.load (std::memory_order_relaxed); }

    // The reference's long-term average spectrum, for the analyzer to lay
    // over the mix's (add getReferenceGainDb for as played). Null until one
    // is loaded.
    std::shared_ptr<const Spectrum> getReferenceSpectrum() const;

private:
    using Audio = ReferencePlayerKernel::Audio;
    using Program = ReferencePlayerKernel::Program;

    struct Loader : juce::Thread
    {
        explicit Loader (ReferencePlayer& p) : juce::Thread ("Carve Reference Loader"), owner (p) {}
        void run() override;
        ReferencePlayer& owner;
    };

    ReferencePlayerKernel::Shared& getShared() const  { return *shared; }
    void buildIfStale();
    std::shared_ptr<const Audio> readFile (const juce::File&, double rate);

    // Message-thread side, under requestLock.
    juce::CriticalSection requestLock;
    std::vector<Clip> wantedClips;
    double wantedRate = 0.0;

    std::atomic<Status> status { Status::none };
    std::atomic<double> referenceLufs { -INFINITY };

    std::shared_ptr<ReferencePlayerKernel::Shared> shared;

    // Loader thread only: every file read, until no program uses it.
    juce::AudioFormatManager formats;
    std::map<juce::String, std::shared_ptr<const Audio>> files;

    Loader loader { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReferencePlayer)
};

} // namespace carve::plugins

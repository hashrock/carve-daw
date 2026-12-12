#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <memory>
#include <utility>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "WavetableDsp.h"

// The Wavetable synth as a host drives it, whichever host that is: MIDI in,
// a block of audio out. WavetablePlugin (src/plugins) runs one inside
// tracktion; the stand-alone host (src/devhost) runs one on its own.
namespace carve::kernels::wt
{

//==============================================================================
// The synth with the MIDI a host sends it: notes, the sustain pedal, pitch
// bend, the mod wheel, all-notes-off. One audio thread drives it.
class Engine
{
public:
    void prepare (double sampleRate)                           { synth.prepare (sampleRate); }

    // Not on the audio thread: as a new engine, prepared.
    void reset (double sampleRate)
    {
        synth.reset (sampleRate);
        volume = 1.0f;
        sustained.reset();
        sustainDown = false;
    }
    void setTables (const Table* a, const Table* b) noexcept   { synth.setTables (a, b); }

    // Per block, before rendering it. Its volume is applied by render().
    void setSettings (const Settings& s) noexcept
    {
        synth.setSettings (s);
        volume = s.volume;
    }

    void handle (const juce::MidiMessage&);
    void allNotesOff();

    // Writes numSamples (does not add). With no right channel the two are
    // mixed into the left.
    void render (float* left, float* right, int numSamples);

    // Renders a block with its MIDI, each message at its sample offset.
    void render (float* left, float* right, int numSamples, const juce::MidiBuffer&);

    int getVoiceCount() const noexcept          { return synth.getVoiceCount(); }
    float getLivePosition (int osc) const noexcept { return synth.getLivePosition (osc); }

private:
    Synth synth;
    float volume = 1.0f;

    // Notes let go of while the sustain pedal is down.
    std::bitset<128> sustained;
    bool sustainDown = false;
};

//==============================================================================
// The two tables an engine plays, handed from the thread that loads them (the
// message thread) to the audio thread. publish() any time; the audio thread
// takes the newest with pickUp() at the start of a block. A replaced table is
// held a while longer so the audio thread is never the one to let go of the
// last reference.
//
// A template so the same hand-over serves carve-core's tables (Rust, see
// RustWavetableEngine.h) as well as wt::Table.
template <typename TableType>
class TableExchangeOf
{
public:
    // Message thread.
    void publish (int osc, std::shared_ptr<const TableType> table)
    {
        std::shared_ptr<const TableType> old;

        {
            const juce::SpinLock::ScopedLockType sl (lock);
            old = std::exchange (published[(size_t) (osc & 1)], std::move (table));
        }

        const auto now = juce::Time::getMillisecondCounter();

        if (old != nullptr)
            retired.emplace_back (std::move (old), now);

        // Gone once nobody else -- the audio thread included -- holds one.
        retired.erase (std::remove_if (retired.begin(), retired.end(), [now] (const auto& r)
        {
            return r.first.use_count() == 1 && now - r.second > 500;
        }), retired.end());
    }

    std::shared_ptr<const TableType> get (int osc) const
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        return published[(size_t) (osc & 1)];
    }

    // Audio thread: the newest tables, or the ones it had if the message
    // thread is publishing right now.
    std::pair<const TableType*, const TableType*> pickUp() noexcept
    {
        {
            const juce::SpinLock::ScopedTryLockType sl (lock);

            if (sl.isLocked())
                for (size_t o = 0; o < 2; ++o)
                    if (live[o] != published[o])
                        live[o] = published[o];
        }

        return { live[0].get(), live[1].get() };
    }

    // Audio thread, while it is not running (prepare): take the newest, blocking.
    void pickUpNow()
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        live = published;
    }

private:
    mutable juce::SpinLock lock;
    std::array<std::shared_ptr<const TableType>, 2> published, live;
    std::vector<std::pair<std::shared_ptr<const TableType>, juce::uint32>> retired;
};

using TableExchange = TableExchangeOf<Table>;

} // namespace carve::kernels::wt

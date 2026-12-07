#pragma once

#include <array>
#include <bitset>
#include <memory>
#include <utility>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "WavetableDsp.h"

// The Wavetable synth as a host drives it, whichever host that is: MIDI in,
// a block of audio out. WavetablePlugin (src/plugins) runs one inside
// tracktion; the stand-alone host and the renderer (src/devhost) run one on
// their own.
namespace carve::kernels::wt
{

//==============================================================================
// The synth with the MIDI a host sends it: notes, the sustain pedal, pitch
// bend, the mod wheel, all-notes-off. One audio thread drives it.
class Engine
{
public:
    void prepare (double sampleRate)                           { synth.prepare (sampleRate); }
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
class TableExchange
{
public:
    // Message thread.
    void publish (int osc, std::shared_ptr<const Table>);
    std::shared_ptr<const Table> get (int osc) const;

    // Audio thread: the newest tables, or the ones it had if the message
    // thread is publishing right now.
    std::pair<const Table*, const Table*> pickUp() noexcept;

    // Audio thread, while it is not running (prepare): take the newest, blocking.
    void pickUpNow();

private:
    mutable juce::SpinLock lock;
    std::array<std::shared_ptr<const Table>, 2> published, live;
    std::vector<std::pair<std::shared_ptr<const Table>, juce::uint32>> retired;
};

} // namespace carve::kernels::wt

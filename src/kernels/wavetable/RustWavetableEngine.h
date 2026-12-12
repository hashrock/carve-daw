#pragma once

#include <array>
#include <atomic>
#include <memory>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_data_structures/juce_data_structures.h>

#include <carve_wavetable.h>

#include "WavetableDsp.h"

// The Wavetable synth from carve-core (Rust, carve-core/), with the
// interface of wt::Engine, so WavetablePlugin can play either. Built only with
// CARVE_RUST_WAVETABLE (CMakeLists.txt): an experiment in moving the engine
// to Rust one generator at a time. carve-core's port is bit-exact with the C++
// built without FMA contraction (its reference/wavetable/).
//
// The parameters, state, presets and editor stay the C++ kernel's; only the
// sound comes from Rust. The plugin turns the state into wt::Settings as
// before, and this hands them over as a plain struct.
namespace carve::kernels::wt::rust
{

// A carve-core table, shared as a wt::Table is: whoever holds the last
// reference frees it, so the audio thread must never be that one
// (kernels::Exchange sees to it).
using RustTable = CarveWtTable;

// The table the state says the osc plays, built by carve-core from the same
// source the C++ loadTable uses (the imported frames, or the factory index),
// and a wt::Table viewing its frames for the editor to draw. Only carve-core
// builds anything: the view borrows the frames and keeps the table alive.
// Message thread: building a table takes a while.
struct LoadedTable
{
    std::shared_ptr<const RustTable> synth;
    std::shared_ptr<const Table> view;
};

LoadedTable loadTable (const juce::ValueTree& state, int osc);

// A view of `synth`'s frames, named as the state names the osc's table: for
// an editor showing a table something else loaded (the one playing).
std::shared_ptr<const Table> viewTable (const juce::ValueTree& state, int osc, std::shared_ptr<const RustTable> synth);

//==============================================================================
class Engine
{
public:
    Engine();
    ~Engine();

    // Not on the audio thread.
    void prepare (double sampleRate);

    // Not on the audio thread: as a new engine, prepared. The tables are
    // set again with the next block's.
    void reset (double sampleRate);

    // Audio thread from here on: none of these allocate. The tables are
    // borrowed, kept alive by the caller until the next setTables.
    void setTables (const RustTable* a, const RustTable* b) noexcept;
    void setSettings (const Settings&) noexcept;
    void handle (const juce::MidiMessage&) noexcept;
    void allNotesOff() noexcept;

    // Writes numSamples (does not add). With no right channel the two are
    // mixed into the left.
    void render (float* left, float* right, int numSamples) noexcept;

    // Any thread: copies the audio thread keeps, as wt::Synth does, since
    // carve-core's synth is not to be read while it renders.
    int getVoiceCount() const noexcept              { return voiceCount.load (std::memory_order_relaxed); }
    float getLivePosition (int osc) const noexcept  { return livePosition[(size_t) (osc & 1)].load (std::memory_order_relaxed); }

private:
    struct Free { void operator() (CarveWtEngine* e) const noexcept { carve_wt_engine_free (e); } };
    std::unique_ptr<CarveWtEngine, Free> engine;

    std::atomic<int> voiceCount { 0 };
    std::array<std::atomic<float>, 2> livePosition;

    JUCE_DECLARE_NON_COPYABLE (Engine)
};

} // namespace carve::kernels::wt::rust

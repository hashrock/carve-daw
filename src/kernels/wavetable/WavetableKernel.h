#pragma once

#include <array>
#include <atomic>

#include "../plugin/EditorLayout.h"
#include "../plugin/Exchange.h"
#include "../plugin/PluginKernel.h"
#include "WavetableEngine.h"
#include "WavetableParams.h"
#ifdef CARVE_RUST_WAVETABLE
 #include "RustWavetableEngine.h"
#endif

namespace carve::kernels::wt
{

// The Wavetable synth on Carve's plugin type: the engine (the C++ one, or
// carve-core's port under CARVE_RUST_WAVETABLE), playing what the message
// thread hands it through Shared -- the two oscillators' tables and the
// choices (warp modes, filter type, matrix routings...) -- with the
// automatable parameters as the type gives them.
//
// The choices are not parameters: plugins/WavetablePlugin reads them from the
// PLUGIN element on the message thread and publishes them whenever one
// changes, as it publishes a table when the oscillator's changes.
class WavetableKernel
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveWavetable", .name = "Wavetable", .shortName = "Wave",
                                       .instrument = true, .takesMidi = true, .readsTempo = true };

    // In Param order, so a parameter's index is its Param.
    static const std::array<ParameterInfo, numParams> parameters;

    // No knobs here: the table only names the help page, for the editor's
    // "?". The editor itself (WavetableEditor: the oscillators' tables, the
    // modulation matrix, the choices that are not parameters) is drawn by
    // hand, and the web draws a control per parameter and choice.
    static const layout::EditorLayout editorLayout;

   #ifdef CARVE_RUST_WAVETABLE
    using SynthEngine = rust::Engine;
    using SynthTable = rust::RustTable;
   #else
    using SynthEngine = Engine;
    using SynthTable = Table;
   #endif

    struct Shared
    {
        // Message thread to audio thread.
        std::array<Exchange<SynthTable>, 2> tables;
        Exchange<Choices> choices;

        // Audio thread to the editor: copies of the engine's, after each block.
        std::atomic<int> voiceCount { 0 };
        std::array<std::atomic<float>, 2> livePosition {};
    };

    explicit WavetableKernel (Shared& s) : shared (s) {}

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    Shared& shared;
    SynthEngine engine;
    double sampleRate = 44100.0;
};

} // namespace carve::kernels::wt

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <span>
#include <vector>

#include "kernels/plugin/EditorLayout.h"
#include "kernels/plugin/PluginKernel.h"
#include "BassDecoder.h"
#include "InstrumentFx.h"

namespace carve::plugins
{

// A fingered electric bass, as an internal instrument, resynthesised from a
// 400KB analysis of a CC0 recording (DI, four dynamics, fourteen pitches;
// everything between is interpolated). BassDecoder.h is the engine.
//
// The knobs are a bassist's rather than a synth's: where the string is
// plucked (which notches the harmonics that have a node there), palm muting,
// how hard the fret buzzes, how much of the finger's attack there is, tone,
// body and sustain. Velocity sweeps the four recorded dynamics continuously.
//
// Played legato -- a note started while another is still held -- it can do
// what a bassist's left hand does instead of plucking again:
//
//   hammer  the new pitch from where the string's ring has got to, at the
//           same level, with a small fret tap (a pull-off, going down);
//   slide   the ringing note bent to the new one over Slide Time, landing
//           on the new note's own sound.
//
// Letting go of the newer key while the older is still held goes back to it,
// so trills work. All of this is the prototype's (web-bass app.js) logic,
// done per sample here rather than with Web Audio gain ramps.
//
// The kernel (kernels/plugin/PluginKernel.h); ElectricBassPlugin is its type
// (PluginType) and keeps the switches that are not parameters.
class ElectricBassKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveElectricBass", .name = "Electric Bass", .shortName = "Bass",
                                                .instrument = true, .takesMidi = true };

    enum Parameter { pick, mute, attack, attackEq, tone, body, buzz, sustain, slideTime, tap, slideHold, outFrets,
                     tune, level, ampDrive, ampBlend, ampBass, ampMid, ampMidFreq, ampTreble, ampLevel };
    static const std::array<kernels::ParameterInfo, 21> parameters;

    // Its knobs as a layout table (kernels/plugin/EditorLayout.h), in the
    // app editor's panels and order. The web playground draws it; the app
    // draws its own editor (app/ElectricBassEditor), whose panels are
    // drawings with handles on them, which a table does not describe, and
    // takes the help page from here.
    static const kernels::layout::EditorLayout editorLayout;

    enum class Technique { pluck, hammer, slide };
    static constexpr int numTechniques = 3;

    // A note marked in the piano roll with how to get to it
    // (model::Note::Technique) comes with a SysEx beside its note-on: this
    // id (the non-commercial manufacturer id, then "Cb"), the technique's
    // number -- 1 pluck, 2 hammer, 3 slide -- the note it is for, and how
    // long a slide takes in milliseconds as three 7-bit bytes, most
    // significant first (0: Slide Time). A marked hammer or slide moves from
    // the note before even if that note has been let go of, so long as it
    // is still ringing; a marked pluck plucks even over a held note.
    //
    // A slide out (model::Note::getSlideOut) comes on its own, part-way
    // through its note: the id, 4, the note, 1 up or 0 down, and how long in
    // milliseconds (three bytes). The note sounding is slid that way by Out
    // Frets and faded into nothing as it goes.
    static constexpr uint8_t sysexId[3] = { 0x7d, 0x43, 0x62 };
    static const char* getTechniqueName (Technique);

    static const bass::Kit* getKit();

    // The knobs as the decoder takes them, and the amp's, from parameter values.
    static bass::Options makeOptions (std::span<const float>);
    static fx::BassAmp::Settings makeAmpSettings (std::span<const float>);

    struct Shared
    {
        // The switches, written by the plugin from its state.
        std::atomic<int> technique { (int) Technique::hammer };
        std::atomic<bool> mono { true }, fretless { false }, ampOn { false };

        // The most recent note started, for the editor (-1 for none yet).
        std::atomic<int> lastNote { -1 };
        std::atomic<float> lastVelocity { 0.0f };
        std::atomic<std::uint32_t> noteCount { 0 };
    };

    // For the port (kernels/plugin/RustPort.h), as carve-core/src/instruments/
    // electric_bass numbers them. Out: after a block with notes started, the
    // last one, its velocity and how many (none reported otherwise, and the
    // Shared keeps what it had). In: the
    // switches, as numbers.
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < 3)
            return;

        s.lastNote.store ((int) meters[0], std::memory_order_relaxed);
        s.lastVelocity.store (meters[1], std::memory_order_relaxed);
        s.noteCount.fetch_add ((std::uint32_t) meters[2], std::memory_order_relaxed);
    }

    struct PortBridge
    {
        static constexpr size_t numInputs = 4;

        explicit PortBridge (Shared& s) : shared (s)  {}

        void prepare (const kernels::ProcessSpec&) {}

        void before (const kernels::ProcessBlock&, std::span<float> inputs, std::span<const double>&) noexcept
        {
            inputs[0] = (float) shared.technique.load (std::memory_order_relaxed);
            inputs[1] = shared.mono.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
            inputs[2] = shared.fretless.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
            inputs[3] = shared.ampOn.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
        }

        void after (const kernels::ProcessBlock&) noexcept {}

        Shared& shared;
    };
};

} // namespace carve::plugins

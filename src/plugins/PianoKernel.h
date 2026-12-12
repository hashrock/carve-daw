#pragma once

#include <atomic>
#include <cstdint>

#include "kernels/plugin/PluginKernel.h"
#include "PianoModel.h"

namespace carve::plugins
{

// The Modelled Piano as a kernel (kernels/plugin/PluginKernel.h): the model
// (PianoModel.h), the keys and the pedal. PianoPlugin shows it to tracktion.
//
// The sustain pedal is down while the Pedal switch (a parameter) is on, or
// while a CC64 that reaches the plugin says so -- the app's MIDI input
// forwards notes only, so in practice the switch.
class PianoKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carvePiano", .name = "Modelled Piano", .shortName = "Piano",
                                                .instrument = true, .takesMidi = true };

    enum Parameter { hardness, knock, detune, sympathetic, brightness, board, reverb, volume, pedal };
    static const std::array<kernels::ParameterInfo, 9> parameters;

    // For the editor: written by the audio thread.
    struct Shared
    {
        std::atomic<int> voiceCount { 0 };
        std::atomic<bool> pedalDown { false };
        std::atomic<std::uint64_t> keysDown[2] {};   // a bit per note, the low and high 64
    };

    explicit PianoKernel (Shared& s) : shared (s) {}

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    void allOff() noexcept;

    piano::Piano model;
    double sampleRate = 44100.0;
    bool midiPedal = false;
    bool pedalDown = false;
};

} // namespace carve::plugins

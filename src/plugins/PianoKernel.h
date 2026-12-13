#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "kernels/plugin/EditorLayout.h"
#include "kernels/plugin/PluginKernel.h"
#include "PianoModel.h"

namespace carve::plugins
{

// The Modelled Piano as a kernel (kernels/plugin/PluginKernel.h): the model
// (PianoModel.h), the keys and the pedal. PianoPlugin is its type.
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

    // Its knobs as a layout table (kernels/plugin/EditorLayout.h): the app's
    // editor builds its panel from it, over the keyboard it draws itself
    // (app/PianoEditor), and the web playground draws the same table.
    static const kernels::layout::EditorLayout editorLayout;

    // For the editor: written by the audio thread.
    struct Shared
    {
        std::atomic<int> voiceCount { 0 };
        std::atomic<bool> pedalDown { false };
        std::atomic<std::uint64_t> keysDown[2] {};   // a bit per note, the low and high 64
    };

    explicit PianoKernel (Shared& s) : shared (s) {}

    // For the port (kernels/plugin/RustPort.h), as carve-core/src/instruments/
    // piano.rs numbers them, after every block: how many keys sound, whether
    // the pedal is down, then the 128 keys held as eight numbers of 16 bits
    // (exact in a float), the lowest first. Read back for --check-rust-ports.
    static constexpr size_t numMeters = 10;

    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < numMeters)
            return;

        s.voiceCount.store ((int) meters[0], std::memory_order_relaxed);
        s.pedalDown.store (meters[1] >= 0.5f, std::memory_order_relaxed);

        for (size_t w = 0; w < 2; ++w)
        {
            std::uint64_t word = 0;
            for (size_t j = 0; j < 4; ++j)
                word |= (std::uint64_t) meters[2 + w * 4 + j] << (16 * j);
            s.keysDown[w].store (word, std::memory_order_relaxed);
        }
    }

    static std::array<float, numMeters> meterValues (const Shared& s) noexcept
    {
        std::array<float, numMeters> m {};
        m[0] = (float) s.voiceCount.load (std::memory_order_relaxed);
        m[1] = s.pedalDown.load (std::memory_order_relaxed) ? 1.0f : 0.0f;

        for (size_t w = 0; w < 2; ++w)
        {
            const auto word = s.keysDown[w].load (std::memory_order_relaxed);
            for (size_t j = 0; j < 4; ++j)
                m[2 + w * 4 + j] = (float) ((word >> (16 * j)) & 0xffff);
        }

        return m;
    }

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

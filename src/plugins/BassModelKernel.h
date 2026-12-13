#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "kernels/plugin/EditorLayout.h"
#include "kernels/plugin/PluginKernel.h"
#include "BassModel.h"

namespace carve::plugins
{

// The Modelled Bass as a kernel (kernels/plugin/PluginKernel.h): the model
// (BassModel.h) and the keys held. BassModelPlugin is its type.
//
// One note per string, as on the instrument. A note that starts while
// another is held is played, as the Legato setting says, by plucking it
// (Retrigger), by hammering on or pulling off on the held note's string, or
// by sliding there; letting the later note go while the earlier one is still
// held goes back to it (a trill). Notes that start together -- a chord, a
// double stop -- are always plucked.
class BassModelKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveBassModel", .name = "Modelled Bass", .shortName = "Bass",
                                                .instrument = true, .takesMidi = true };

    enum Parameter { style, pluck, pickup, height, tone, action, sustain, bright, mute, slide, fretless, legato,
                     drive, amp, volume };
    static const std::array<kernels::ParameterInfo, 15> parameters;

    // For the editor, from the audio thread: each string's stopped fret, the
    // note held on it (-1 for none), and its shape.
    struct StringState
    {
        std::atomic<int> fret { 0 }, held { -1 };
        std::array<std::atomic<float>, 32> shape {};
    };

    struct Shared
    {
        std::array<StringState, bassmodel::numStrings> strings;
    };

    // Its knobs and switches as a layout table (kernels/plugin/EditorLayout.h):
    // the app's editor builds its panel from it, over the neck it draws
    // itself (app/BassModelEditor), and the web playground draws the same
    // table.
    static const kernels::layout::EditorLayout editorLayout;

    explicit BassModelKernel (Shared& s) : shared (s) {}

    // For the port (kernels/plugin/RustPort.h), as carve-core/src/
    // instruments/bass_model.rs numbers them, after every block: for each
    // string, its stopped fret, the note held on it (-1 for none) and its
    // shape at 32 points (ints exact in a float). Read back for
    // --check-rust-ports.
    static constexpr size_t metersPerString = 2 + 32;
    static constexpr size_t numMeters = bassmodel::numStrings * metersPerString;

    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < numMeters)
            return;

        for (size_t si = 0; si < (size_t) bassmodel::numStrings; ++si)
        {
            const auto* m = meters.data() + si * metersPerString;
            auto& string = s.strings[si];
            string.fret.store ((int) m[0], std::memory_order_relaxed);
            string.held.store ((int) m[1], std::memory_order_relaxed);

            for (size_t k = 0; k < string.shape.size(); ++k)
                string.shape[k].store (m[2 + k], std::memory_order_relaxed);
        }
    }

    static std::array<float, numMeters> meterValues (const Shared& s) noexcept
    {
        std::array<float, numMeters> m {};

        for (size_t si = 0; si < (size_t) bassmodel::numStrings; ++si)
        {
            const auto& string = s.strings[si];
            auto* out = m.data() + si * metersPerString;
            out[0] = (float) string.fret.load (std::memory_order_relaxed);
            out[1] = (float) string.held.load (std::memory_order_relaxed);

            for (size_t k = 0; k < string.shape.size(); ++k)
                out[2 + k] = string.shape[k].load (std::memory_order_relaxed);
        }

        return m;
    }

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    static bassmodel::Options optionsFrom (std::span<const float>);
    void startNote (int note, float velocity);
    void endNote (int note);
    void show() const noexcept;

    bassmodel::Bass model;
    double sampleRate = 44100.0;

    // The keys down, in the order they went down, and when.
    struct Key { int note = 0; float velocity = 0.0f; std::int64_t at = 0; };
    std::array<Key, 16> keys {};
    int numKeys = 0;
    std::int64_t samplePosition = 0;
};

} // namespace carve::plugins

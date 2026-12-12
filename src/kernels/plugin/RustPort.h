#pragma once

#include <array>
#include <span>

#include "PluginKernel.h"

#ifdef CARVE_RUST_WAVETABLE
 #include <carve_effects.h>
#endif

namespace carve::kernels
{

// A kernel whose sound has been ported to carve-core (carve-core/src/effects):
// Ported<K> is what the plugin and carve-core's host play.
//
// With CARVE_RUST_WAVETABLE it is RustPort<K>: K's description (its info and
// parameter table, so songs, automation and the editor are unchanged) with
// the processing done by the Rust port of K, through carve_effects.h. The web
// playground runs the same Rust, so the app and the page sound the same.
// Without it (the App Store build, and the platforms that do not link
// carve-core yet) it is K itself, the C++ the port was made from.
//
// The two are the same to the bit: K's source is built without fused
// multiply-adds (CMakeLists.txt, CARVE_PORTED_KERNEL_SOURCES), and
// `carve-render --check-rust-ports` plays both through the same input and
// automation and compares them sample for sample.
#ifdef CARVE_RUST_WAVETABLE

template <typename K>
class RustPort
{
public:
    static constexpr PluginInfo info = K::info;
    static constexpr const auto& parameters = K::parameters;

    // The C++ kernel this plays the port of (for --check-rust-ports).
    using Original = K;

    RustPort() = default;
    ~RustPort()  { carve_fx_free (fx); }

    RustPort (const RustPort&) = delete;
    RustPort& operator= (const RustPort&) = delete;

    void prepare (const ProcessSpec& spec)
    {
        // Made here rather than in the constructor: prepare is off the audio
        // thread (Instance makes a new kernel and prepares it before the swap).
        if (fx == nullptr)
            fx = carve_fx_new (K::info.xmlTypeName);

        carve_fx_prepare (fx, spec.sampleRate, spec.maxBlockSize);
    }

    void process (const ProcessBlock& block) noexcept
    {
        if constexpr (K::info.readsTempo)
            carve_fx_set_tempo (fx, block.bpm);

        carve_fx_process (fx, block.parameters.data(), block.parameters.size(),
                          block.channels, block.numChannels, block.numSamples);
    }

    // K's tail, for a K that has one (Instance asks a kernel for it). A
    // constant of the type, so a fresh K answers it.
    double tailSeconds() const noexcept
        requires requires (const K& k) { k.tailSeconds(); }
    {
        return K().tailSeconds();
    }

private:
    CarveFx* fx = nullptr;
};

template <typename K>
using Ported = RustPort<K>;

// One of a ported type's editor graphs (EditorLayout's graph items), from
// the parameters' values in the order of its table: ys[i] for xs[i]. False
// where there is no such graph, or no carve-core in this build.
inline bool portGraph (const char* pluginType, const char* graph, std::span<const float> parameterValues,
                       double sampleRate, std::span<const float> xs, std::span<float> ys)
{
    return xs.size() == ys.size()
        && carve_fx_graph (pluginType, graph, parameterValues.data(), parameterValues.size(),
                           sampleRate, xs.data(), ys.data(), xs.size());
}

#else

template <typename K>
using Ported = K;

inline bool portGraph (const char*, const char*, std::span<const float>, double, std::span<const float>, std::span<float>)
{
    return false;
}

#endif

} // namespace carve::kernels

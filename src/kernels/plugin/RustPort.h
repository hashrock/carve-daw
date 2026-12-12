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
//
// A kernel that talks to the rest of the program through its Shared (a
// meter it writes, a switch it reads, the Ducker's kick notes) says how that
// maps onto its port with a nested K::PortBridge, made from the Shared:
//
//   static constexpr size_t numInputs, numOutputs;   // floats each way
//   void prepare (const ProcessSpec&);               // as K::prepare would
//   void before (const ProcessBlock&, std::span<float> inputs,
//                std::span<const double>& events) noexcept;
//   void after (const ProcessBlock&, std::span<const float> outputs) noexcept;
//
// `before` fills the inputs the port reads and points `events` at timed data
// for the block; `after` writes what the port reported where K would have.
// The port's own numbering of them is in its file in carve-core/src/effects.

// The shell's description of a kernel: K's own for a C++ kernel, the
// original's for a port (whose enums and helpers, settingsFor and such, stay
// on the C++ class).
template <typename K>
struct DescriptionOfT
{
    using type = K;
};

template <typename K>
    requires requires { typename K::Original; }
struct DescriptionOfT<K>
{
    using type = typename K::Original;
};

template <typename K>
using DescriptionOf = typename DescriptionOfT<K>::type;

// A port with nothing to exchange but audio and parameters.
struct NoPortBridge
{
    static constexpr size_t numInputs = 0, numOutputs = 0;
    template <typename S> explicit NoPortBridge (S&) {}
    NoPortBridge() = default;
    void prepare (const ProcessSpec&) {}
    void before (const ProcessBlock&, std::span<float>, std::span<const double>&) noexcept {}
    void after (const ProcessBlock&, std::span<const float>) noexcept {}
};

template <typename K>
struct PortBridgeOfT
{
    using type = NoPortBridge;
};

template <typename K>
    requires requires { typename K::PortBridge; }
struct PortBridgeOfT<K>
{
    using type = typename K::PortBridge;
};

#ifdef CARVE_RUST_WAVETABLE

template <typename K>
class RustPort
{
public:
    static constexpr PluginInfo info = K::info;
    static constexpr const auto& parameters = K::parameters;

    // The C++ kernel this plays the port of (for --check-rust-ports).
    using Original = K;

    // K's, when it has one: the plugin and the window read it as they would
    // K's (SharedType<RustPort> is NoShared for a K without).
    using Shared = SharedType<K>;

    RustPort() requires (! hasShared<K>) = default;
    explicit RustPort (Shared& s) requires hasShared<K> : bridge (s)  {}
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
        bridge.prepare (spec);
    }

    void process (const ProcessBlock& block) noexcept
    {
        std::span<const double> events;
        bridge.before (block, inputs, events);

        const CarveFxBlock b {
            .params = block.parameters.data(), .num_params = block.parameters.size(),
            .channels = block.channels, .num_channels = block.numChannels, .num_samples = block.numSamples,
            .playing = block.playing, .time = block.time, .bpm = block.bpm,
            .inputs = inputs.data(), .num_inputs = inputs.size(),
            .outputs = outputs.data(), .num_outputs = outputs.size(),
            .events = events.data(), .num_events = events.size(),
        };
        carve_fx_process_block (fx, &b);

        bridge.after (block, outputs);
    }

    // Only for a K that reports one, so the host treats the two alike.
    double latencySamples() const noexcept
        requires requires (const K& k) { k.latencySamples(); }
    {
        return carve_fx_latency (fx);
    }

private:
    using Bridge = typename PortBridgeOfT<K>::type;

    CarveFx* fx = nullptr;
    Bridge bridge;
    std::array<float, Bridge::numInputs> inputs {};
    std::array<float, Bridge::numOutputs> outputs {};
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

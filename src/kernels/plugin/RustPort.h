#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <span>
#include <type_traits>

#include "PluginKernel.h"

#include <carve_effects.h>

namespace carve::kernels
{

// A kernel whose sound has been ported to carve-core (carve-core/src/effects):
// Ported<K> is what the plugin and carve-core's host play.
//
// It is RustPort<K>: K's description (its info and parameter table, so
// songs, automation and the editor are unchanged) with the processing done by
// the Rust port of K, through carve_effects.h. The web playground runs the
// same Rust, so the app and the page sound the same. K itself, the C++ the
// port was made from, stays as the reference the port is checked against.
//
// The two are the same to the bit: K's source is built without fused
// multiply-adds (CMakeLists.txt, CARVE_PORTED_KERNEL_SOURCES), and
// `carve-render --check-rust-ports` plays both through the same input and
// automation and compares them sample for sample.
//
// What crosses between the host and a port besides audio and parameters:
//
//   in   the transport and the tempo, from the ProcessBlock (a kernel whose
//        PluginInfo has readsTempo follows the tempo; the Ducker the time);
//        for an instrument (PluginInfo::takesMidi), the block's MIDI and its
//        allNotesOff;
//        and, for a kernel whose K::PortBridge says so, values and timed
//        events from its Shared (the Compressor's sidechain switch, the
//        Ducker's kick notes); for the sampler, its sounds when they
//        change (K::PortBridge::changedSounds, carve_fx_set_sounds); for
//        the SF2 player, its font and preset (changedFont, carve_fx_set_font);
//        for the break slicer, its loop (changedLoop, carve_fx_set_loop);
//        for the SFZ Player, its instrument (changedSfz, carve_fx_set_sfz);
//        for the UTAU singer, the snippets the block's triggers name and the
//        live-note recording (handSnippets, carve_fx_set_snippets); for the
//        Kick Designer, its newest kick (changedKick, carve_fx_set_kick)
//   out  the meters the port reports after a block (carve_fx_meters), which
//        K::publishMeters writes into the Shared where K would have; and
//        K::meterValues reads back for --check-rust-ports; for the UTAU
//        singer and the Kick Designer, which snippets or kicks its voices
//        still read (carve_fx_held, heldAfter), which the bridge keeps alive
//
// K::PortBridge, when there is one, is made from the Shared and has
//
//   static constexpr size_t numInputs;               // floats in
//   void prepare (const ProcessSpec&);               // as K::prepare would
//   void before (const ProcessBlock&, std::span<float> inputs,
//                std::span<const double>& events) noexcept;
//   void after (const ProcessBlock&) noexcept;       // the Shared's rest
//
// `before` fills the inputs and points `events` at timed data for the
// block; `after` writes what the C++ side works out for the window itself
// (how long ago the Ducker's last kick was). The port's own numbering of
// inputs and meters is in its file in carve-core/src/effects.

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
    static constexpr size_t numInputs = 0;
    template <typename S> explicit NoPortBridge (S&) {}
    NoPortBridge() = default;
    void prepare (const ProcessSpec&) {}
    void before (const ProcessBlock&, std::span<float>, std::span<const double>&) noexcept {}
    void after (const ProcessBlock&) noexcept {}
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

template <typename K>
class RustPort
{
public:
    static constexpr PluginInfo info = K::info;
    static constexpr const auto& parameters = K::parameters;

    // The C++ kernel this plays the port of (for --check-rust-ports).
    using Original = K;

    // K's Shared, if it has one, so the plugin and its editor read the same
    // thing whichever plays (NoShared, which is none, otherwise). The port
    // publishes into it after every block what the Rust hands back
    // (carve_fx_meters), through K::publishMeters.
    using Shared = SharedType<K>;

    RustPort() requires (! hasShared<K>) = default;
    explicit RustPort (Shared& s) requires hasShared<K> : shared (&s), bridge (s)  {}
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

        // A sampler's sounds, when they changed: views into audio the
        // kernel's Shared keeps alive until a later set replaces them (the
        // port stops what plays of audio a new set lacks, as K does).
        if constexpr (requires { bridge.changedSounds(); })
            if (const auto sounds = bridge.changedSounds())
            {
                using View = typename std::remove_cvref_t<decltype (*sounds)>::element_type;
                static_assert (std::is_standard_layout_v<View> && sizeof (View) == sizeof (CarveFxSound)
                               && alignof (View) == alignof (CarveFxSound));
                carve_fx_set_sounds (fx, reinterpret_cast<const CarveFxSound*> (sounds->data()), sounds->size());
            }

        // An SF2 player's font and preset, when its source changed: views
        // into a font the kernel's Shared keeps alive while the bridge holds
        // the source (it plays a new one as K does).
        if constexpr (requires { Bridge::handsFont; })
            bridge.changedFont ([this] (const auto* font, int bank, int program)
            {
                using View = std::remove_cvref_t<decltype (*font)>;
                static_assert (std::is_standard_layout_v<View> && sizeof (View) == sizeof (CarveFxFont)
                               && alignof (View) == alignof (CarveFxFont));
                carve_fx_set_font (fx, reinterpret_cast<const CarveFxFont*> (font), bank, program);
            });

        // The SFZ Player's instrument, when another was published: a view
        // into the source the bridge holds until it hands the next.
        if constexpr (requires { Bridge::handsSfz; })
            bridge.changedSfz ([this] (const auto* sfz)
            {
                using View = std::remove_cvref_t<decltype (*sfz)>;
                static_assert (std::is_standard_layout_v<View> && sizeof (View) == sizeof (CarveFxSfz)
                               && alignof (View) == alignof (CarveFxSfz));
                carve_fx_set_sfz (fx, reinterpret_cast<const CarveFxSfz*> (sfz));
            });

        // The break slicer's loop, when another was published: a view into
        // the Program the bridge holds until it hands the next (a loop of
        // other audio stops what was sounding, as K does).
        if constexpr (requires { Bridge::handsLoop; })
            bridge.changedLoop ([this] (const auto* source)
            {
                using View = std::remove_cvref_t<decltype (*source)>;
                static_assert (std::is_standard_layout_v<View> && sizeof (View) == sizeof (CarveFxLoop)
                               && alignof (View) == alignof (CarveFxLoop));
                carve_fx_set_loop (fx, reinterpret_cast<const CarveFxLoop*> (source));
            });

        // The UTAU singer's snippets for the block: views into audio the
        // bridge keeps alive while the port reports a voice reading it.
        if constexpr (requires { Bridge::handsSnippets; })
            bridge.handSnippets ([this] (const auto* views, size_t count, const auto* live)
            {
                using View = std::remove_cvref_t<decltype (*views)>;
                static_assert (std::is_standard_layout_v<View> && sizeof (View) == sizeof (CarveFxSnippet)
                               && alignof (View) == alignof (CarveFxSnippet));
                carve_fx_set_snippets (fx, reinterpret_cast<const CarveFxSnippet*> (views), count,
                                       reinterpret_cast<const CarveFxSnippet*> (live));
            });

        // The Kick Designer's newest kick, when another was published: a
        // view into a kick the bridge keeps alive while it is the newest or
        // the port reports a voice playing it.
        if constexpr (requires { Bridge::handsKick; })
            bridge.changedKick ([this] (const auto* kick)
            {
                using View = std::remove_cvref_t<decltype (*kick)>;
                static_assert (std::is_standard_layout_v<View> && sizeof (View) == sizeof (CarveFxKick)
                               && alignof (View) == alignof (CarveFxKick));
                carve_fx_set_kick (fx, reinterpret_cast<const CarveFxKick*> (kick));
            });

        size_t numMidi = 0;
        if constexpr (K::info.takesMidi)
        {
            // Copied into room made once: past it (thousands of messages in
            // one block) the rest are dropped rather than allocated for.
            for (const auto& m : block.midi)
            {
                if (numMidi == midi.size())
                    break;
                const auto* raw = m.getRawData();
                const auto size = m.getRawDataSize();
                auto& out = midi[numMidi++];
                out.time = m.getTimeStamp();
                out.size = (unsigned int) size;
                for (int i = 0; i < (int) std::size (out.data); ++i)
                    out.data[i] = i < size ? raw[i] : (unsigned char) 0;
            }
        }

        const CarveFxBlock b {
            .params = block.parameters.data(), .num_params = block.parameters.size(),
            .channels = block.channels, .num_channels = block.numChannels, .num_samples = block.numSamples,
            .playing = block.playing, .time = block.time, .bpm = block.bpm,
            .inputs = inputs.data(), .num_inputs = inputs.size(),
            .events = events.data(), .num_events = events.size(),
            .midi = midi.data(), .num_midi = numMidi, .all_notes_off = block.allNotesOff,
            .rendering = block.rendering,
        };
        carve_fx_process_block (fx, &b);

        if constexpr (hasShared<K>)
        {
            std::array<float, maxMeters> meters {};
            const auto count = std::min (carve_fx_meters (fx, meters.data(), meters.size()), meters.size());
            K::publishMeters (*shared, std::span<const float> (meters.data(), count));
        }

        if constexpr (requires { Bridge::handsSnippets; } || requires { Bridge::handsKick; })
        {
            std::array<const void*, 64> held {};
            const auto count = std::min (carve_fx_held (fx, held.data(), held.size()), held.size());
            bridge.heldAfter (std::span<const void* const> (held.data(), count));
        }

        bridge.after (block);
    }

    // The port's delay, for a kernel that reports one.
    double latencySamples() const noexcept
        requires requires (const K& k) { k.latencySamples(); }
    {
        return carve_fx_latency (fx);
    }

    // K's transposition of the notes passing through, for a K that has one
    // (the Pitch Shifter's): a function of the parameters alone, so K's own.
    static int midiTranspose (std::span<const float> p) noexcept
        requires requires { { K::midiTranspose (p) } -> std::convertible_to<int>; }
    {
        return K::midiTranspose (p);
    }

    // K's tail, for a K that has one (Instance asks a kernel for it). A
    // constant of the type, so a fresh K answers it.
    double tailSeconds() const noexcept
        requires requires (const K& k) { k.tailSeconds(); }
    {
        return K().tailSeconds();
    }

private:
    using Bridge = typename PortBridgeOfT<K>::type;
    // Room for what the port sends back: a K that sends more than a few
    // meters (the Modelled Bass's strings) says how many as K::numMeters.
    static constexpr size_t maxMeters = []
    {
        if constexpr (requires { K::numMeters; })
            return std::max<size_t> (16, K::numMeters);
        else
            return size_t (16);
    }();

    CarveFx* fx = nullptr;
    [[no_unique_address]] std::conditional_t<hasShared<K>, Shared*, NoShared> shared {};
    Bridge bridge;
    std::array<float, Bridge::numInputs> inputs {};
    std::array<CarveFxMidi, K::info.takesMidi ? 1024 : 0> midi {};
};

template <typename K>
using Ported = RustPort<K>;

// One of a ported type's editor graphs (EditorLayout's graph items), from
// the parameters' values in the order of its table: ys[i] for xs[i]. False
// where there is no such graph.
inline bool portGraph (const char* pluginType, const char* graph, std::span<const float> parameterValues,
                       double sampleRate, std::span<const float> xs, std::span<float> ys)
{
    return xs.size() == ys.size()
        && carve_fx_graph (pluginType, graph, parameterValues.data(), parameterValues.size(),
                           sampleRate, xs.data(), ys.data(), xs.size());
}

} // namespace carve::kernels

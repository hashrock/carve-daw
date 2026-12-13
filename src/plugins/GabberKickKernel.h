#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "kernels/plugin/EditorLayout.h"
#include "kernels/plugin/Exchange.h"
#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// The Kick Designer's playing side as a kernel (kernels/plugin/PluginKernel.h):
// it plays the kick GabberKickPlugin renders from the patch, off the audio
// thread, and hands in through Shared.
//
// Note 36 plays the kick at the pitch it was designed; other notes repitch it,
// a sampler's way. One kick at a time: a new hit cuts the last with a few
// milliseconds of fade, since two of these overlapping is two
// limited-to-the-ceiling signals adding up.
class GabberKickKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveGabberKick", .name = "Kick Designer", .shortName = "Kick",
                                                .instrument = true, .takesMidi = true };

    // The patch is not automatable: it lives in the PLUGIN element as the
    // plugin's own properties.
    static const std::array<kernels::ParameterInfo, 0> parameters;

    // No knobs here: the table only names the help page, for the editor's
    // "?". The editor itself (GabberKickEditor: the knobs, the drive stages,
    // the waveform) is drawn by hand.
    static const kernels::layout::EditorLayout editorLayout;

    static constexpr int rootNote = 36;

    struct RenderedKick
    {
        std::vector<float> samples;
        double sampleRate = 44100.0, peak = 0.0;
        bool limited = false;
        std::uint64_t revision = 0;
    };

    struct Shared
    {
        kernels::Exchange<RenderedKick> kicks;
    };

    explicit GabberKickKernel (Shared& s) : shared (s) {}

    // A rendered kick as the port (kernels/plugin/RustPort.h) is handed it:
    // carve_effects.h's CarveFxKick, the same layout (RustPort checks it).
    // `handle` is the kick itself, which the port reports back while a voice
    // plays it.
    struct KickView
    {
        const float* samples = nullptr;
        int frames = 0;
        double sampleRate = 44100.0;
        const void* handle = nullptr;

        static KickView of (const RenderedKick& k) noexcept
        {
            return { k.samples.data(), (int) k.samples.size(), k.sampleRate, &k };
        }
    };

    // No meters: the editor draws the kick from the Shared it publishes.
    static void publishMeters (Shared&, std::span<const float>) noexcept {}

    // What the port is handed besides MIDI: the newest kick when it changes
    // (as process picks it up), and, after each block, the kicks its voices
    // still play, which this keeps alive as the C++ voices kept their shared
    // pointers.
    struct PortBridge
    {
        static constexpr size_t numInputs = 0;
        static constexpr bool handsKick = true;

        explicit PortBridge (Shared& s) noexcept : shared (s) {}

        void prepare (const kernels::ProcessSpec&)  { fresh = true; }

        void before (const kernels::ProcessBlock&, std::span<float>, std::span<const double>&) noexcept
        {
            const auto& latest = shared.kicks.pickUpShared();
            pending = pending || fresh || latest != current;
            current = latest;
            fresh = false;
        }

        void after (const kernels::ProcessBlock&) noexcept {}

        // Calls hand (const KickView* or null) before the block, if the
        // newest kick changed.
        template <typename Hand>
        void changedKick (Hand&& hand) noexcept
        {
            if (! pending)
                return;
            pending = false;

            if (current == nullptr)
            {
                hand (static_cast<const KickView*> (nullptr));
                return;
            }

            view = KickView::of (*current);
            hand (&view);
        }

        // After the block: the kicks the port's voices play now, one handle
        // per voice. Letting one go here never frees it: the Exchange keeps
        // every kick it replaced until nobody else holds one.
        void heldAfter (std::span<const void* const> handles) noexcept
        {
            std::array<std::shared_ptr<const RenderedKick>, 2> now;
            size_t count = 0;

            for (const auto* handle : handles)
                for (const auto* candidate : { &current, &held[0], &held[1] })
                    if (count < now.size() && *candidate != nullptr && candidate->get() == handle)
                    {
                        now[count++] = *candidate;
                        break;
                    }

            held = std::move (now);
        }

    private:
        Shared& shared;
        std::shared_ptr<const RenderedKick> current;
        std::array<std::shared_ptr<const RenderedKick>, 2> held;
        KickView view;
        bool pending = false, fresh = true;
    };

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    struct Voice
    {
        std::shared_ptr<const RenderedKick> kick;
        double position = 0.0, increment = 1.0, gain = 1.0;
        double fade = 1.0, fadeStep = 0.0;    // fadeStep 0: not fading out
    };

    void trigger (int note, float velocity, const std::shared_ptr<const RenderedKick>& live) noexcept;
    void renderVoices (float* out, int numSamples) noexcept;

    double sampleRate = 44100.0;
    std::array<Voice, 2> voices;
};

} // namespace carve::plugins

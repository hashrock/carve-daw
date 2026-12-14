#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <span>
#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"
#include "DuckerDsp.h"

namespace carve::kernels::ducker
{

// Volume ducking keyed from a Kick Designer's notes: the "pump" of EDM and
// hardcore, where the bass or the pad dips out of the way of every kick and
// swells back.
//
// It is handed the times the chosen kick's notes start (Shared::setTriggers)
// and shapes its input by the song position alone (see DuckerDsp.h for why
// that, and not the kick's audio). With no trigger -- none
// chosen, or the kick deleted -- it passes its input through untouched.
class Ducker
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveDucker", .name = "Ducker", .shortName = "Duck" };

    enum Parameter { depth, attack, hold, release, sync, curve };
    static const std::array<ParameterInfo, 6> parameters;
    static const layout::EditorLayout editorLayout;

    // The settings as the DSP takes them, read off the parameters.
    static Settings settingsFor (std::span<const float> parameters) noexcept;

    // The kick's note times, handed over by the message thread, and what the
    // window shows of the audio thread's progress through them.
    class Shared
    {
    public:
        // Message thread (LiveSync::syncDuckerTriggers). Sorted by time. Handing over the list it
        // already has costs a comparison and nothing else, so the sync can
        // call this on every pass.
        void setTriggers (std::vector<Trigger>);

        // The gain the last block ended on (1 = untouched), and how long
        // before that block's end the last kick note was (negative when there
        // was none or the transport was stopped).
        std::atomic<float> currentGain { 1.0f };
        std::atomic<double> sinceTrigger { -1.0 };

        using TriggerList = std::vector<Trigger>;

        // The list handed over last. Off the audio thread (it takes the lock).
        std::shared_ptr<const TriggerList> current() const;

        // Audio thread: `held` becomes the list handed over last, unless the
        // message thread holds the lock just now (then it stays as it was).
        void refresh (std::shared_ptr<const TriggerList>& held) const noexcept;

    private:

        // As the Kick Designer hands its rendered kick to the audio thread:
        // the audio thread takes `published` with a try-lock, and `retained`
        // keeps every list it might still hold so that the last reference is
        // never dropped there.
        mutable juce::SpinLock publishLock;
        std::shared_ptr<const TriggerList> published;
        std::vector<std::shared_ptr<const TriggerList>> retained;
    };

    // Starts with the triggers already handed over: made off the audio
    // thread, where taking the lock is no trouble.
    explicit Ducker (Shared&);

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    // How long before the block's end the last kick note was, for the
    // window; negative when there was none or the transport was stopped.
    static double secondsSinceTrigger (const Shared::TriggerList* triggers, const ProcessBlock&, double sampleRate) noexcept;

    // What carve-core reports, as carve-core/src/effects/ducker.rs numbers
    // it: the gain, into the window's dot, and the time since the last kick,
    // for its playhead on the curve -- the window's only way to hear of
    // either when carve-core plays the Ducker natively. (Through the port,
    // PortBridge::after stores the time again afterwards, as a double.) Read
    // back for --check-rust-ports.
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (! meters.empty())
            s.currentGain.store (meters[0], std::memory_order_relaxed);
        if (meters.size() > 1)
            s.sinceTrigger.store (meters[1], std::memory_order_relaxed);
    }

    static std::array<double, 2> meterValues (const Shared& s) noexcept
    {
        return { s.currentGain.load (std::memory_order_relaxed), s.sinceTrigger.load (std::memory_order_relaxed) };
    }

    // The kick notes in as events, pairs of a time and the seconds a beat
    // lasts (Trigger's two doubles); and how long ago the last one was, which
    // the C++ side works out from them as process() does.
    struct PortBridge
    {
        static constexpr size_t numInputs = 0;
        static_assert (sizeof (Trigger) == 2 * sizeof (double));

        explicit PortBridge (Shared& s) : shared (s), live (s.current())  {}

        void prepare (const ProcessSpec& spec)  { sampleRate = spec.sampleRate > 0.0 ? spec.sampleRate : 44100.0; }

        void before (const ProcessBlock&, std::span<float>, std::span<const double>& events) noexcept
        {
            shared.refresh (live);

            if (live != nullptr && ! live->empty())
                events = { &live->front().time, live->size() * 2 };
        }

        void after (const ProcessBlock& block) noexcept
        {
            shared.sinceTrigger.store (secondsSinceTrigger (live.get(), block, sampleRate), std::memory_order_relaxed);
        }

        Shared& shared;
        std::shared_ptr<const Shared::TriggerList> live;   // audio thread only
        double sampleRate = 44100.0;
    };

private:
    Shared& shared;
    std::shared_ptr<const Shared::TriggerList> live;   // audio thread only
    Processor processor;
};

} // namespace carve::kernels::ducker

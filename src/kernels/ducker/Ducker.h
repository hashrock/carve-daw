#pragma once

#include <atomic>
#include <memory>
#include <vector>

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

    // The settings as the DSP takes them, read off the parameters.
    static Settings settingsFor (std::span<const float> parameters) noexcept;

    // The kick's note times, handed over by the message thread, and what the
    // window shows of the audio thread's progress through them.
    class Shared
    {
    public:
        // Message thread (EditSync). Sorted by time. Handing over the list it
        // already has costs a comparison and nothing else, so the sync can
        // call this on every pass.
        void setTriggers (std::vector<Trigger>);
        std::vector<Trigger> getTriggers() const;
        bool hasTriggers() const;

        // The gain the last block ended on (1 = untouched), and how long
        // before that block's end the last kick note was (negative when there
        // was none or the transport was stopped).
        std::atomic<float> currentGain { 1.0f };
        std::atomic<double> sinceTrigger { -1.0 };

    private:
        friend class Ducker;
        using TriggerList = std::vector<Trigger>;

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

private:
    Shared& shared;
    std::shared_ptr<const Shared::TriggerList> live;   // audio thread only
    Processor processor;
};

} // namespace carve::kernels::ducker

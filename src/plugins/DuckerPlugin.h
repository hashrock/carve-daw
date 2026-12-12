#pragma once

#include "DuckerDsp.h"   // plugins::ducker, as the sync and the window spell it
#include "KernelPlugin.h"
#include "kernels/ducker/Ducker.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The ducker's sound: carve-core's port where the build has it.
using DuckerKernel = kernels::Ported<kernels::ducker::Ducker>;

// Volume ducking keyed from a Kick Designer's notes; its sound is
// kernels::ducker.
//
// The trigger is chosen in the model (the effect's sidechainSource, limited
// to Kick Designer generators by model::Song::setDuckerTrigger) and EditSync
// hands this plugin the times that kick's notes start, re-reading them on
// every sync so an edited pattern, a moved clip or a tempo change is followed.
class DuckerPlugin final : public KernelPlugin<DuckerKernel>
{
public:
    using KernelPlugin::KernelPlugin;

    // Message thread (EditSync); see kernels::ducker::Ducker::Shared.
    void setTriggers (std::vector<ducker::Trigger> t)  { getShared().setTriggers (std::move (t)); }
    std::vector<ducker::Trigger> getTriggers() const   { return getShared().getTriggers(); }
    bool hasTriggers() const                                    { return getShared().hasTriggers(); }

    // The name of the kick the triggers came from, for the window; empty for
    // none. Message thread, like setTriggers.
    void setTriggerName (const juce::String& name)  { triggerName = name; }
    juce::String getTriggerName() const              { return triggerName; }

    // For the window: the gain the last block ended on (1 = untouched), and
    // how long before that block's end the last kick note was (negative when
    // there was none or the transport was stopped).
    float getCurrentGain() const noexcept           { return getShared().currentGain.load (std::memory_order_relaxed); }
    double getSecondsSinceTrigger() const noexcept  { return getShared().sinceTrigger.load (std::memory_order_relaxed); }

    const te::AutomatableParameter::Ptr depth = getParameterPtr (Kernel::depth),
                                        attack = getParameterPtr (Kernel::attack),
                                        hold = getParameterPtr (Kernel::hold),
                                        release = getParameterPtr (Kernel::release),
                                        sync = getParameterPtr (Kernel::sync),
                                        curve = getParameterPtr (Kernel::curve);

private:
    juce::String triggerName;
};

} // namespace carve::plugins

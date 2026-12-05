#pragma once

#include <atomic>
#include <memory>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "DuckerDsp.h"

namespace te = tracktion;

namespace carve::plugins
{

// Volume ducking keyed from a Kick Designer's notes: the "pump" of EDM and
// hardcore, where the bass or the pad dips out of the way of every kick and
// swells back.
//
// The trigger is chosen in the model (the effect's sidechainSource, limited
// to Kick Designer generators by model::Song::setDuckerTrigger) and EditSync
// hands this plugin the times that kick's notes start, re-reading them on
// every sync so an edited pattern, a moved clip or a tempo change is followed.
// The plugin then shapes its input by the song position alone (see
// DuckerDsp.h for why that, and not the kick's audio). With no trigger -- none
// chosen, or the kick deleted -- it passes its input through untouched.
class DuckerPlugin : public te::Plugin
{
public:
    explicit DuckerPlugin (te::PluginCreationInfo);
    ~DuckerPlugin() override;

    static const char* getPluginName()  { return NEEDS_TRANS ("Ducker"); }
    static const char* xmlTypeName;

    juce::String getName() const override             { return "Ducker"; }
    juce::String getPluginType() override             { return xmlTypeName; }
    juce::String getShortName (int) override          { return "Duck"; }
    juce::String getSelectableDescription() override  { return TRANS ("Ducker"); }

    int getNumOutputChannelsGivenInputs (int numInputChannels) override  { return juce::jmin (numInputChannels, 2); }

    void initialise (const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer (const te::PluginRenderContext&) override;

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    // The settings as the DSP takes them, read off the parameters.
    ducker::Settings getSettings() const;

    // Message thread (EditSync). Sorted by time. Handing over the list it
    // already has costs a comparison and nothing else, so the sync can call
    // this on every pass.
    void setTriggers (std::vector<ducker::Trigger>);
    std::vector<ducker::Trigger> getTriggers() const;
    bool hasTriggers() const;

    // The name of the kick the triggers came from, for the window; empty for
    // none. Message thread, like setTriggers.
    void setTriggerName (const juce::String& name)  { triggerName = name; }
    juce::String getTriggerName() const              { return triggerName; }

    // For the window: the gain the last block ended on (1 = untouched), and
    // how long before that block's end the last kick note was (negative when
    // there was none or the transport was stopped).
    float getCurrentGain() const noexcept         { return currentGain.load (std::memory_order_relaxed); }
    double getSecondsSinceTrigger() const noexcept { return sinceTrigger.load (std::memory_order_relaxed); }

    juce::CachedValue<float> depthValue, attackValue, holdValue, releaseValue, syncValue, curveValue;
    te::AutomatableParameter::Ptr depth, attack, hold, release, sync, curve;

private:
    using TriggerList = std::vector<ducker::Trigger>;

    // As the Kick Designer hands its rendered kick to the audio thread: the
    // audio thread takes `published` with a try-lock, and `retained` keeps
    // every list it might still hold so that the last reference is never
    // dropped there.
    mutable juce::SpinLock publishLock;
    std::shared_ptr<const TriggerList> published;
    std::vector<std::shared_ptr<const TriggerList>> retained;

    juce::String triggerName;

    // Audio thread only.
    std::shared_ptr<const TriggerList> live;
    ducker::Processor processor;

    std::atomic<float> currentGain { 1.0f };
    std::atomic<double> sinceTrigger { -1.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DuckerPlugin)
};

} // namespace carve::plugins

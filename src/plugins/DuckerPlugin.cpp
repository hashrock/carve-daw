#include "DuckerPlugin.h"
#include "base/RealtimeScope.h"

namespace carve::plugins
{

namespace
{
    const juce::Identifier depthId ("depth");
    const juce::Identifier attackId ("attack");
    const juce::Identifier holdId ("hold");
    const juce::Identifier releaseId ("release");
    const juce::Identifier syncId ("sync");
    const juce::Identifier curveId ("curve");

    juce::String milliseconds (float v)
    {
        return juce::String (v, v < 10.0f ? 1 : 0) + " ms";
    }

    // How many superseded trigger lists to keep alive for the audio thread.
    // It picks up a new one at its next block, so it holds at most the one
    // before; a sync happens at human speed, so a handful is plenty.
    constexpr size_t maxRetained = 8;
} // namespace

const char* DuckerPlugin::xmlTypeName = "carveDucker";

DuckerPlugin::DuckerPlugin (te::PluginCreationInfo info) : te::Plugin (info)
{
    auto um = getUndoManager();
    const ducker::Settings defaults;

    depthValue.referTo (state, depthId, um, (float) (defaults.depth * 100.0));
    attackValue.referTo (state, attackId, um, (float) defaults.attackMs);
    holdValue.referTo (state, holdId, um, (float) defaults.holdMs);
    releaseValue.referTo (state, releaseId, um, (float) defaults.releaseMs);
    syncValue.referTo (state, syncId, um, (float) defaults.sync);
    curveValue.referTo (state, curveId, um, (float) defaults.curve);

    depth = addParam ("depth", TRANS ("Depth"), { 0.0f, 100.0f },
                      [] (float v)               { return juce::String (juce::roundToInt (v)) + "%"; },
                      [] (const juce::String& s) { return s.getFloatValue(); });

    attack = addParam ("attack", TRANS ("Attack"), { 0.5f, 50.0f, 0.0f, 0.5f },
                       milliseconds,
                       [] (const juce::String& s) { return s.getFloatValue(); });

    hold = addParam ("hold", TRANS ("Hold"), { 0.0f, 250.0f, 0.0f, 0.5f },
                     milliseconds,
                     [] (const juce::String& s) { return s.getFloatValue(); });

    release = addParam ("release", TRANS ("Release"), { 10.0f, 1000.0f, 0.0f, 0.4f },
                        milliseconds,
                        [] (const juce::String& s) { return s.getFloatValue(); });

    sync = addParam ("sync", TRANS ("Sync"), { 0.0f, (float) (ducker::numReleaseDivisions - 1), 1.0f },
                     [] (float v)
                     {
                         const auto index = ducker::clampSync (juce::roundToInt (v));
                         return index == 0 ? TRANS ("Off") : juce::String (ducker::releaseDivisions[index].name);
                     },
                     [] (const juce::String& s)
                     {
                         for (int i = 1; i < ducker::numReleaseDivisions; ++i)
                             if (s.trim() == ducker::releaseDivisions[i].name)
                                 return (float) i;

                         return 0.0f;
                     });

    curve = addParam ("curve", TRANS ("Curve"), { -1.0f, 1.0f },
                      [] (float v)               { return juce::String (v, 2); },
                      [] (const juce::String& s) { return s.getFloatValue(); });

    depth->attachToCurrentValue (depthValue);
    attack->attachToCurrentValue (attackValue);
    hold->attachToCurrentValue (holdValue);
    release->attachToCurrentValue (releaseValue);
    sync->attachToCurrentValue (syncValue);
    curve->attachToCurrentValue (curveValue);
}

DuckerPlugin::~DuckerPlugin()
{
    notifyListenersOfDeletion();

    depth->detachFromCurrentValue();
    attack->detachFromCurrentValue();
    hold->detachFromCurrentValue();
    release->detachFromCurrentValue();
    sync->detachFromCurrentValue();
    curve->detachFromCurrentValue();
}

void DuckerPlugin::initialise (const te::PluginInitialisationInfo& info)
{
    processor.reset (info.sampleRate);
}

void DuckerPlugin::reset()
{
    processor.reset (processor.sampleRate);
}

ducker::Settings DuckerPlugin::getSettings() const
{
    ducker::Settings s;
    s.depth = juce::jlimit (0.0, 1.0, (double) depth->getCurrentValue() * 0.01);
    s.attackMs = attack->getCurrentValue();
    s.holdMs = hold->getCurrentValue();
    s.releaseMs = release->getCurrentValue();
    s.sync = ducker::clampSync (juce::roundToInt (sync->getCurrentValue()));
    s.curve = curve->getCurrentValue();
    return s;
}

void DuckerPlugin::setTriggers (std::vector<ducker::Trigger> triggers)
{
    {
        const juce::SpinLock::ScopedLockType lock (publishLock);

        if (published != nullptr ? *published == triggers : triggers.empty())
            return;
    }

    auto fresh = std::make_shared<const TriggerList> (std::move (triggers));

    const juce::SpinLock::ScopedLockType lock (publishLock);

    if (published != nullptr)
        retained.push_back (published);

    if (retained.size() > maxRetained)
        retained.erase (retained.begin());

    published = std::move (fresh);
}

std::vector<ducker::Trigger> DuckerPlugin::getTriggers() const
{
    const juce::SpinLock::ScopedLockType lock (publishLock);
    return published != nullptr ? *published : std::vector<ducker::Trigger>();
}

bool DuckerPlugin::hasTriggers() const
{
    const juce::SpinLock::ScopedLockType lock (publishLock);
    return published != nullptr && ! published->empty();
}

void DuckerPlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    CARVE_REALTIME_SCOPE;

    if (fc.destBuffer == nullptr)
        return;

    SCOPED_REALTIME_CHECK

    {
        const juce::SpinLock::ScopedTryLockType lock (publishLock);

        if (lock.isLocked() && live != published)
            live = published;
    }

    const auto settings = getSettings();
    const auto numChannels = juce::jmin (2, fc.destBuffer->getNumChannels());

    float* channels[2] {};

    for (int channel = 0; channel < numChannels; ++channel)
        channels[channel] = fc.destBuffer->getWritePointer (channel, fc.bufferStartSample);

    const auto blockStart = fc.editTime.getStart().inSeconds();
    const auto gain = processor.process (settings, live.get(), fc.isPlaying, blockStart,
                                         channels, numChannels, fc.bufferNumSamples);

    currentGain.store ((float) gain, std::memory_order_relaxed);

    double since = -1.0;

    if (fc.isPlaying && live != nullptr)
    {
        const auto blockEnd = blockStart + fc.bufferNumSamples / processor.sampleRate;

        if (const auto index = ducker::lastTriggerAtOrBefore (*live, blockEnd); index >= 0)
            since = blockEnd - (*live)[(size_t) index].time;
    }

    sinceTrigger.store (since, std::memory_order_relaxed);
}

void DuckerPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    te::copyPropertiesToCachedValues (v, depthValue, attackValue, holdValue, releaseValue, syncValue, curveValue);

    for (auto parameter : getAutomatableParameters())
        parameter->updateFromAttachedValue();
}

} // namespace carve::plugins

#include "Ducker.h"

namespace carve::kernels::ducker
{

namespace
{
    juce::String milliseconds (float v)
    {
        return juce::String (v, v < 10.0f ? 1 : 0) + " ms";
    }

    float plain (const juce::String& s)  { return s.getFloatValue(); }

    // How many superseded trigger lists to keep alive for the audio thread.
    // It picks up a new one at its next block, so it holds at most the one
    // before; a sync happens at human speed, so a handful is plenty.
    constexpr size_t maxRetained = 8;

    const Settings defaults;
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
const std::array<ParameterInfo, 6> Ducker::parameters {{
    { "depth", "depth", NEEDS_TRANS ("Depth"), 0.0f, 100.0f, 0.0f, 1.0f, (float) (defaults.depth * 100.0),
      [] (float v) { return juce::String (juce::roundToInt (v)) + "%"; }, plain },
    { "attack", "attack", NEEDS_TRANS ("Attack"), 0.5f, 50.0f, 0.0f, 0.5f, (float) defaults.attackMs, milliseconds, plain },
    { "hold", "hold", NEEDS_TRANS ("Hold"), 0.0f, 250.0f, 0.0f, 0.5f, (float) defaults.holdMs, milliseconds, plain },
    { "release", "release", NEEDS_TRANS ("Release"), 10.0f, 1000.0f, 0.0f, 0.4f, (float) defaults.releaseMs, milliseconds, plain },
    { "sync", "sync", NEEDS_TRANS ("Sync"), 0.0f, (float) (numReleaseDivisions - 1), 1.0f, 1.0f, (float) defaults.sync,
      [] (float v)
      {
          const auto index = clampSync (juce::roundToInt (v));
          return index == 0 ? TRANS ("Off") : juce::String (releaseDivisions[index].name);
      },
      [] (const juce::String& s)
      {
          for (int i = 1; i < numReleaseDivisions; ++i)
              if (s.trim() == releaseDivisions[i].name)
                  return (float) i;

          return 0.0f;
      } },
    { "curve", "curve", NEEDS_TRANS ("Curve"), -1.0f, 1.0f, 0.0f, 1.0f, (float) defaults.curve,
      [] (float v) { return juce::String (v, 2); }, plain },
}};

namespace
{
    using namespace layout;

    // What one kick does to the level over a beat at 120 bpm, then the
    // controls in the order the shape goes: down, held, back up.
    constexpr Item duckerItems[] {
        timeGraph ("shape", 0.5f, 0.0f, 1.0f),
        pageRow(),
        section ("Duck", 0, true),
            knob (Ducker::depth, "Depth", Size::large), knob (Ducker::attack, "Attack", Size::medium),
            knob (Ducker::hold, "Hold", Size::medium),
        section ("Release", 0, true),
            knob (Ducker::release, "Release", Size::medium), knob (Ducker::sync, "Sync", Size::medium),
            knob (Ducker::curve, "Curve", Size::medium),
    };
} // namespace

const layout::EditorLayout Ducker::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "ducker", .parameters = parameters, .items = duckerItems
};

Settings Ducker::settingsFor (std::span<const float> p) noexcept
{
    Settings s;
    s.depth = juce::jlimit (0.0, 1.0, (double) p[depth] * 0.01);
    s.attackMs = p[attack];
    s.holdMs = p[hold];
    s.releaseMs = p[release];
    s.sync = clampSync (juce::roundToInt (p[sync]));
    s.curve = p[curve];
    return s;
}

//==============================================================================
void Ducker::Shared::setTriggers (std::vector<Trigger> triggers)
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

std::vector<Trigger> Ducker::Shared::getTriggers() const
{
    const juce::SpinLock::ScopedLockType lock (publishLock);
    return published != nullptr ? *published : std::vector<Trigger>();
}

bool Ducker::Shared::hasTriggers() const
{
    const juce::SpinLock::ScopedLockType lock (publishLock);
    return published != nullptr && ! published->empty();
}

std::shared_ptr<const Ducker::Shared::TriggerList> Ducker::Shared::current() const
{
    const juce::SpinLock::ScopedLockType lock (publishLock);
    return published;
}

void Ducker::Shared::refresh (std::shared_ptr<const TriggerList>& held) const noexcept
{
    const juce::SpinLock::ScopedTryLockType lock (publishLock);

    if (lock.isLocked() && held != published)
        held = published;
}

double Ducker::secondsSinceTrigger (const Shared::TriggerList* triggers, const ProcessBlock& block, double sampleRate) noexcept
{
    if (! block.playing || triggers == nullptr)
        return -1.0;

    const auto blockEnd = block.time + block.numSamples / sampleRate;

    if (const auto index = lastTriggerAtOrBefore (*triggers, blockEnd); index >= 0)
        return blockEnd - (*triggers)[(size_t) index].time;

    return -1.0;
}

//==============================================================================
Ducker::Ducker (Shared& s) : shared (s), live (s.current())
{
}

void Ducker::prepare (const ProcessSpec& spec)
{
    processor.reset (spec.sampleRate);
}

void Ducker::process (const ProcessBlock& block) noexcept
{
    shared.refresh (live);

    const auto settings = settingsFor (block.parameters);
    const auto numChannels = juce::jmin (2, block.numChannels);

    const auto gain = processor.process (settings, live.get(), block.playing, block.time,
                                         block.channels, numChannels, block.numSamples);

    shared.currentGain.store ((float) gain, std::memory_order_relaxed);
    shared.sinceTrigger.store (secondsSinceTrigger (live.get(), block, processor.sampleRate), std::memory_order_relaxed);
}

} // namespace carve::kernels::ducker

#pragma once

#include <memory>
#include <utility>
#include <vector>

#include <juce_events/juce_events.h>

#include "../plugins/EffectPreview.h"

namespace carve::app
{

// What an effect's preview pictures read (EffectPreviewGraphs.h): the
// signals of the latest render, where the playhead is, the song's beats (a
// dynamics graph shows half a bar, plugins::dynamicsWindowAt), and the track
// shown beside the effect. EffectPreviewSource renders them from the song;
// the playground's stories make them up. Broadcasts a change when any of it
// does, the playhead excepted (the pictures follow that on their own timers).
class EffectPreviewFeed : public juce::ChangeBroadcaster,
                          public plugins::BeatGrid
{
public:
    ~EffectPreviewFeed() override = default;

    // The latest render, or null before the first (or when it failed).
    virtual std::shared_ptr<const plugins::PreviewSignals> getSignals() const = 0;
    // Counts renders, so a picture knows when to work its curves out again.
    virtual int getGeneration() const = 0;
    virtual double getPlayheadSeconds() const = 0;

    // Tracks that may be shown beside it (generator id and name), the one
    // that is, and the one the effect's sidechain hears (empty for none).
    virtual std::vector<std::pair<juce::String, juce::String>> getTracks() const = 0;
    virtual juce::String getOverlay() const = 0;
    virtual void setOverlay (const juce::String& generatorId) = 0;
    virtual juce::String getSidechainSource() const = 0;

    // For a picture that picks that itself (an EQ's, EqualiserGraph): whether
    // the effect is where one can be (a track's own chain), and the choice,
    // as an undo step of its own or part of the last. False for a track it
    // may not hear: its own, or one without a sound.
    virtual bool canHaveSidechain() const  { return false; }
    virtual bool setSidechainSource (const juce::String& generatorId, bool ownUndoStep)
    {
        juce::ignoreUnused (generatorId, ownUndoStep);
        return false;
    }

    // Whether anything draws it that can be seen: while nothing does, nothing
    // is rendered.
    virtual void setWanted (bool wanted)  { juce::ignoreUnused (wanted); }

    // Rendering, or why the last render failed; empty when neither.
    virtual juce::String getStatus() const = 0;
};

} // namespace carve::app

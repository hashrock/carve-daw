#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <juce_events/juce_events.h>
#include <juce_data_structures/juce_data_structures.h>

#include "EffectPreviewFeed.h"
#include "sync/CoreRender.h"
#include "sync/TempoMap.h"

namespace carve::app
{

// The look-ahead preview of one effect, for its window (carve-core/docs/
// README.md, stage 4 item 14): what the effect hears around the playhead,
// rendered by carve-core on a worker thread (sync::CorePreview), kept until
// the song changes in a way the effect would hear or the playhead leaves it. The pictures run the
// effect over it themselves (plugins::EffectPreviewer), so turning one of
// its knobs redraws at once and renders nothing.
//
// Message thread, which never waits for a render: one a newer one replaces,
// or one still running when the window closes, is told to stop and dropped.
// It renders a while after the song settles from an edit, and only when
// what the effect hears has changed (sync::effectPreviewKey).
class EffectPreviewSource : public EffectPreviewFeed,
                            private juce::Timer,
                            private juce::ValueTree::Listener
{
public:
    struct Setup
    {
        juce::ValueTree songState;                     // the song, listened to for edits
        std::function<double()> playheadSeconds;       // where the picture looks from
        juce::String effectId;
        juce::String overlayTrackId;                   // shown beside it from the start; empty for none
        // What its window draws (its type's row): how much around the
        // playhead the pictures read, and so what is rendered.
        plugins::EffectPreviewKind kind = plugins::EffectPreviewKind::dynamics;
        // The transport's loop in song seconds while it loops, empty while
        // it does not: the playhead jumps back at its end, so a render holds
        // the whole loop (plugins::previewSpanLooping). Empty function: no loop.
        std::function<juce::Range<double>()> loopSeconds;
        // What playback plays in place of the playlist (Pattern mode's
        // patterns, LiveSync::getAudition), so the preview renders what is
        // heard. Empty function: the playlist. Asked on every tick, as
        // picking another pattern changes it without touching the song.
        std::function<std::optional<sync::Audition>()> audition;
        // Picks what its sidechain hears (EffectPreviewFeed::setSidechainSource),
        // for an effect whose picture does; empty where there can be none.
        std::function<bool (const juce::String& generatorId, bool ownUndoStep)> pickSidechain {};
    };

    explicit EffectPreviewSource (Setup);
    ~EffectPreviewSource() override;

    // EffectPreviewFeed
    std::vector<std::pair<juce::String, juce::String>> getTracks() const override;
    juce::String getOverlay() const override  { return setup.overlayTrackId; }
    void setOverlay (const juce::String& generatorId) override;
    juce::String getSidechainSource() const override;
    bool canHaveSidechain() const override  { return setup.pickSidechain != nullptr; }
    bool setSidechainSource (const juce::String& generatorId, bool ownUndoStep) override
    {
        return setup.pickSidechain != nullptr && setup.pickSidechain (generatorId, ownUndoStep);
    }
    std::shared_ptr<const plugins::PreviewSignals> getSignals() const override  { return signals; }
    int getGeneration() const override  { return generation; }
    double getPlayheadSeconds() const override  { return setup.playheadSeconds != nullptr ? setup.playheadSeconds() : 0.0; }
    void setWanted (bool) override;
    juce::String getStatus() const override;

    // plugins::BeatGrid, from the song's tempo map as it is now.
    double beatAt (double seconds) const override;
    double secondsAt (double beat) const override;
    Bar barAt (double beat) const override;

private:
    void timerCallback() override;
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { changed(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override  { changed(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override  { changed(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override  { changed(); }

    using Span = plugins::PreviewSpan;
    // What the pictures read with the playhead here, and the wider stretch
    // a render covers for them; while looping, for every playhead in the loop.
    Span needed (double playhead) const;
    Span rendered (double playhead) const;
    Span neededHere (double playhead) const;
    Span renderedHere (double playhead) const;
    Span loop() const;
    std::optional<sync::Audition> audition() const;

    void changed();
    void start();
    void finish();
    bool covers (double playhead) const;
    const sync::TempoMap& tempo() const;

    struct Job;

    Setup setup;
    std::shared_ptr<Job> job;
    std::shared_ptr<const plugins::PreviewSignals> signals;
    std::optional<std::int64_t> renderedKey;
    double renderedFrom = 0.0, renderedTo = 0.0;   // seconds of the song the signals cover
    juce::String error;
    std::optional<sync::Audition> listenedTo;   // the audition as of the last tick
    int generation = 0;
    bool dirty = true;
    std::uint32_t changedAtMs = 0;
    mutable std::unique_ptr<const sync::TempoMap> tempoMap;   // made when asked for, dropped on an edit

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EffectPreviewSource)
};

} // namespace carve::app

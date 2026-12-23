#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>

#include "EffectParameterWindow.h"
#include "EffectSlotList.h"
#include "model/SongModel.h"
#include "sync/Audition.h"

namespace carve::plugins
{
class HostedInstance;
}

namespace carve::app
{

// The editor windows of the song's insert effects, one an effect at most,
// whichever strip it was opened from: the mixer's, or the one beside the
// playlist (TrackPanel.h). The app owns them, so closing the mixer leaves
// them open.
class EffectWindows : private juce::Timer
{
public:
    explicit EffectWindows (juce::UndoManager& um) : undoManager (um) {}

    // Closes them all: their plugins belong to the song being replaced.
    void setSong (model::Song);
    void closeAll();

    // Hands a slot list what it cannot know: how to open an effect's editor,
    // and what to let go of before one is removed. `ownerId` is whose chain
    // it is (see MixerStrip).
    void wire (EffectSlotList&, const juce::String& ownerId);

    void open (const juce::String& ownerId, const juce::String& effectId);
    void close (const juce::String& effectId);
    bool isOpen (const juce::String& effectId) const  { return windows.contains (effectId); }

    // The mastering chain's effects play only in this mode.
    void setMasteringMode (bool on)  { masteringMode = on; }

    // Where the playhead is, in seconds into the song: the tempo an effect's
    // window draws in (the Ducker's beat) is the song's there. Empty: the
    // song's start.
    void setPlayheadSource (std::function<double()> source)  { playheadSeconds = std::move (source); }
    // The transport's loop in seconds while it loops, empty while it does
    // not: an effect's look-ahead preview holds the whole loop. Empty: no loop.
    void setLoopSource (std::function<juce::Range<double>()> source)  { loopSeconds = std::move (source); }
    // What playback plays in place of the playlist (Pattern mode), so an
    // effect's look-ahead preview renders what is heard. Empty: the playlist.
    void setAuditionSource (std::function<std::optional<sync::Audition>()> source)  { auditionSource = std::move (source); }

private:
    // An open editor window, keyed by effect id, with what it was opened on:
    // one of Carve's effects by its PLUGIN tree in the song, an external one
    // by the instance the sync keeps for its model id. The window is stale
    // once the song has a different one (an undo, a new instrument, a plugin
    // reloaded). The instance is a strong reference on purpose: the sync lets
    // go of it when the effect is removed, and the editor would then be
    // holding a freed AudioPluginInstance -- which is why `window` is
    // declared last, so it is destroyed first.
    struct OpenWindow
    {
        juce::ValueTree state;
        std::shared_ptr<plugins::HostedInstance> hosted;
        std::unique_ptr<juce::DocumentWindow> window;
    };

    // While any is open: drops the ones whose effect the song has replaced or
    // taken away behind our back (an undo, a resync, another view).
    void timerCallback() override;

    // An effect is found by its id in the song, whatever chain it is on
    // (sync::forEachEffect visits every one): the mixer having had its own
    // idea of where an effect lives is what once closed a return's editor
    // the moment it opened.
    std::optional<model::Effect> findEffect (const juce::String& effectId) const;
    EffectGraphContext makeGraphContext (const juce::String& ownerId, const juce::String& effectId);
    SidechainPicker makeDuckerTriggerPicker (const juce::String& ownerId, const juce::String& effectId);

    juce::UndoManager& undoManager;
    model::Song song { model::Song::create ("Untitled") };
    bool masteringMode = false;

    std::function<double()> playheadSeconds;
    std::function<juce::Range<double>()> loopSeconds;
    std::function<std::optional<sync::Audition>()> auditionSource;

    std::map<juce::String, OpenWindow> windows;

    JUCE_DECLARE_WEAK_REFERENCEABLE (EffectWindows)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EffectWindows)
};

} // namespace carve::app

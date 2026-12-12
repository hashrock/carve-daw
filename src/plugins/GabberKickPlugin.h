#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "BackgroundLoad.h"
#include "GabberKickDsp.h"
#include "GabberKickKernel.h"
#include "KernelPlugin.h"

namespace carve::plugins
{

// A gabber/hardcore kick designer, as an internal instrument: the patch is
// rendered offline (see GabberKickDsp.h) and the finished kick is what a note
// plays (GabberKickKernel).
//
// The patch lives in the plugin's tree like any internal plugin's settings, so
// songs and presets carry it without knowing what it is. The rendered kick is
// derived from it, never stored: a change on the message thread wakes a
// renderer thread, and the kernel picks up the result at its next block.
class GabberKickPlugin final : public KernelPlugin<GabberKickKernel>,
                               public BackgroundWorker
{
public:
    explicit GabberKickPlugin (te::PluginCreationInfo);
    ~GabberKickPlugin() override;

    static constexpr int rootNote = GabberKickKernel::rootNote;
    using RenderedKick = GabberKickKernel::RenderedKick;

    void initialise (const te::PluginInitialisationInfo&) override;
    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    // The editor's side. The patch is read and written whole: every edit is
    // get, change one field, set.
    gabber::Patch getPatch() const;
    void setPatch (const gabber::Patch&);

    // The factory preset the patch currently is, or -1 once it has been edited.
    int getMatchingFactoryPreset() const;

    // Moves whenever the patch actually changes, however it was changed.
    std::uint64_t getPatchRevision() const;

    // Null until the first render is done.
    std::shared_ptr<const RenderedKick> getRenderedKick() const  { return getShared().kicks.get(); }

    // The time spent rendering the kick, on its thread or in initialise().
    double getBackgroundSeconds() const noexcept override   { return renderTime.getSeconds(); }

    // True while what can be heard is behind the patch.
    bool isRenderPending() const;

private:
    struct StateWatcher : juce::ValueTree::Listener
    {
        explicit StateWatcher (GabberKickPlugin& p) : owner (p) {}
        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { owner.stateChanged(); }
        GabberKickPlugin& owner;
    };

    struct RenderThread : juce::Thread
    {
        explicit RenderThread (GabberKickPlugin& p) : juce::Thread ("Carve Gabber Kick"), owner (p) {}
        void run() override;
        GabberKickPlugin& owner;
    };

    gabber::Patch readPatchFromState() const  { return readPatch (state); }

public:
    // The patch a PLUGIN tree of this type holds: everything absent reads as
    // the first factory preset. carve-core renders the kick from it too.
    static gabber::Patch readPatch (const juce::ValueTree&);

    // The properties a patch is stored as, in the order setPatch writes them.
    static std::vector<std::pair<juce::Identifier, juce::var>> patchProperties (const gabber::Patch&);

    // The factory preset `patch` is, or -1.
    static int findFactoryPreset (const gabber::Patch& patch);

    // The kick `patch` renders to at `rate`, as the plugin hands it to its
    // kernel (revision: which patch it was).
    static std::shared_ptr<const RenderedKick> renderKick (const gabber::Patch&, double rate, std::uint64_t revision);

private:
    void stateChanged();
    void renderIfStale();

    // Under patchLock: what should be rendered, and at what rate.
    juce::CriticalSection patchLock;
    gabber::Patch latestPatch;
    std::uint64_t latestRevision = 1;
    double renderRate = 44100.0;

    juce::CriticalSection renderLock;     // one render at a time: the thread, or initialise()
    BackgroundTime renderTime;

    bool writingPatch = false;
    StateWatcher watcher { *this };
    RenderThread renderThread { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GabberKickPlugin)
};

} // namespace carve::plugins

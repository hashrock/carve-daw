#include "GabberKickPlugin.h"

#include <utility>

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace
{
    const juce::Identifier baseId ("base"), sweepId ("sweep"), pitchDecayId ("pitchDecay"),
                           attackId ("attack"), durationId ("duration"), clickId ("click"),
                           noiseId ("noise"), gainId ("gain"), normalizeId ("normalize"),
                           stagesId ("stages");
} // namespace

GabberKickPlugin::GabberKickPlugin (te::PluginCreationInfo info) : KernelPlugin (info)
{
    latestPatch = readPatchFromState();
    state.addListener (&watcher);
    renderThread.startThread();
    renderThread.notify();
}

GabberKickPlugin::~GabberKickPlugin()
{
    // Before the members go, as KernelPlugin's own call would be too late
    // for a listener that looks at this class.
    notifyListenersOfDeletion();
    state.removeListener (&watcher);
    renderThread.stopThread (5000);
}

//==============================================================================
gabber::Patch GabberKickPlugin::readPatch (const juce::ValueTree& tree)
{
    // Everything absent reads as the first factory preset, which is what a
    // new generator starts as -- nothing has to be written to make one.
    auto patch = gabber::getFactoryPreset (0);

    patch.base = tree.getProperty (baseId, patch.base);
    patch.sweep = tree.getProperty (sweepId, patch.sweep);
    patch.pitchDecay = tree.getProperty (pitchDecayId, patch.pitchDecay);
    patch.attack = tree.getProperty (attackId, patch.attack);
    patch.duration = tree.getProperty (durationId, patch.duration);
    patch.click = tree.getProperty (clickId, patch.click);
    patch.noise = tree.getProperty (noiseId, patch.noise);
    patch.gain = tree.getProperty (gainId, patch.gain);
    patch.normalize = tree.getProperty (normalizeId, patch.normalize);

    if (tree.hasProperty (stagesId))
        patch.stages = gabber::stagesFromJson (tree[stagesId].toString());

    return patch;
}

gabber::Patch GabberKickPlugin::getPatch() const
{
    const juce::ScopedLock sl (patchLock);
    return latestPatch;
}

int GabberKickPlugin::getMatchingFactoryPreset() const
{
    return findFactoryPreset (getPatch());
}

int GabberKickPlugin::findFactoryPreset (const gabber::Patch& patch)
{
    // The stages compared as stored text: a curve that has been through the
    // tree once differs from the factory's in its last few bits.
    auto withoutStages = [] (gabber::Patch p) { p.stages.clear(); return p; };

    for (int i = 0; i < gabber::numFactoryPresets; ++i)
        if (const auto factory = gabber::getFactoryPreset (i);
            withoutStages (patch) == withoutStages (factory)
             && gabber::stagesToJson (patch.stages) == gabber::stagesToJson (factory.stages))
            return i;

    return -1;
}

std::vector<std::pair<juce::Identifier, juce::var>> GabberKickPlugin::patchProperties (const gabber::Patch& patch)
{
    return { { baseId, patch.base }, { sweepId, patch.sweep }, { pitchDecayId, patch.pitchDecay },
             { attackId, patch.attack }, { durationId, patch.duration }, { clickId, patch.click },
             { noiseId, patch.noise }, { gainId, patch.gain }, { normalizeId, patch.normalize },
             { stagesId, gabber::stagesToJson (patch.stages) } };
}

std::uint64_t GabberKickPlugin::getPatchRevision() const
{
    const juce::ScopedLock sl (patchLock);
    return latestRevision;
}

void GabberKickPlugin::setPatch (const gabber::Patch& patch)
{
    // An edit of the kick's tree in the song, which this plugin follows (a
    // run of them, as a drag makes, one undo step). Unbound, its own tree,
    // read once all of it is written.
    const bool own = getEditState() == state;
    {
        const juce::ScopedValueSetter<bool> svs (writingPatch, own);
        auto target = getEditState();
        auto* um = getEditUndoManager();
        bool begun = false;
        for (const auto& [id, value] : patchProperties (patch))
        {
            if (target.hasProperty (id) && target[id] == value)
                continue;
            if (! std::exchange (begun, true))
                beginSettingStep ("Kick Designer");
            target.setProperty (id, value, um);
        }
    }

    stateChanged();
}

void GabberKickPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    for (const auto& id : { baseId, sweepId, pitchDecayId, attackId, durationId, clickId,
                            noiseId, gainId, normalizeId, stagesId })
    {
        if (v.hasProperty (id))
            state.setProperty (id, v[id], nullptr);
        else
            state.removeProperty (id, nullptr);
    }

    KernelPlugin::restorePluginStateFromValueTree (v);
}

void GabberKickPlugin::stateChanged()
{
    if (writingPatch)
        return;

    auto patch = readPatchFromState();

    {
        const juce::ScopedLock sl (patchLock);

        // Most of what changes in a plugin's tree is the engine's own
        // bookkeeping, which has no business re-rendering the kick.
        if (patch == latestPatch)
            return;

        latestPatch = std::move (patch);
        ++latestRevision;
    }

    renderThread.notify();
}

//==============================================================================
void GabberKickPlugin::RenderThread::run()
{
    while (! threadShouldExit())
    {
        wait (-1);

        if (threadShouldExit())
            return;

        // A drag arrives as a stream of edits; let a few of them land.
        wait (15);
        owner.renderIfStale();
    }
}

void GabberKickPlugin::renderIfStale()
{
    const juce::ScopedLock renderGuard (renderLock);
    const BackgroundTime::Scope timed (renderTime);

    gabber::Patch patch;
    std::uint64_t revision;
    double rate;

    {
        const juce::ScopedLock sl (patchLock);
        patch = latestPatch;
        revision = latestRevision;
        rate = renderRate;
    }

    if (const auto current = getRenderedKick();
        current != nullptr && current->revision == revision && juce::exactlyEqual (current->sampleRate, rate))
        return;

    getShared().kicks.publish (renderKick (patch, rate, revision));
}

std::shared_ptr<const GabberKickPlugin::RenderedKick> GabberKickPlugin::renderKick (const gabber::Patch& patch, double rate,
                                                                                    std::uint64_t revision)
{
    auto result = gabber::render (patch, rate);

    auto kick = std::make_shared<RenderedKick>();
    kick->samples = std::move (result.samples);
    kick->sampleRate = rate;
    kick->peak = result.peak;
    kick->limited = result.limited;
    kick->revision = revision;
    return kick;
}

bool GabberKickPlugin::isRenderPending() const
{
    const auto kick = getRenderedKick();
    return kick == nullptr || kick->revision != getPatchRevision();
}

//==============================================================================
void GabberKickPlugin::initialise (const te::PluginInitialisationInfo& info)
{
    KernelPlugin::initialise (info);

    {
        const juce::ScopedLock sl (patchLock);
        renderRate = info.sampleRate;
    }

    // Here and not on the thread: an export starts playing the moment this
    // returns, and its first bar has to have the kick in it.
    renderIfStale();
}

} // namespace carve::plugins

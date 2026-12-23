#include "EffectWindows.h"

#include "AppSettings.h"
#include "EffectPreviewSource.h"
#include "PluginWindows.h"
#include "plugins/EffectTypes.h"
#include "plugins/HostedInstance.h"
#include "plugins/LiveShared.h"
#include "sync/SongPlugins.h"
#include "sync/TempoMap.h"

namespace carve::app
{

void EffectWindows::setSong (model::Song newSong)
{
    // The plugins these were editing belong to the song being replaced.
    closeAll();
    song = std::move (newSong);
}

void EffectWindows::closeAll()
{
    windows.clear();
    stopTimer();
}

// The slot list knows nothing about tracks or where its plugins live, so it
// is handed what needs to know. Every chain on every strip comes through
// here, so a new slot callback is wired once.
void EffectWindows::wire (EffectSlotList& slots, const juce::String& ownerId)
{
    slots.onOpenEffectEditor = [this, ownerId] (const juce::String& effectId) { open (ownerId, effectId); };
    slots.onEffectAboutToBeRemoved = [this] (const juce::String& effectId) { close (effectId); };
}

std::optional<model::Effect> EffectWindows::findEffect (const juce::String& effectId) const
{
    std::optional<model::Effect> found;
    sync::forEachEffect (song, [&found, &effectId] (model::Effect effect)
    {
        if (! found && effect.getId() == effectId)
            found = std::move (effect);
    });
    return found;
}

// What only this knows of an effect its window draws: whether it plays
// (enabled, and for the mastering chain's, in mastering mode -- the chain is
// bypassed otherwise), the Ducker's kick, and the tempo at the playhead.
EffectGraphContext EffectWindows::makeGraphContext (const juce::String& ownerId, const juce::String& effectId)
{
    EffectGraphContext context;

    context.isActive = [this, ownerId, effectId]
    {
        const auto effect = findEffect (effectId);
        return effect && effect->isEnabled() && (ownerId != model::MasteringChain::ownerId || masteringMode);
    };

    context.triggerName = [this, effectId]
    {
        if (const auto effect = findEffect (effectId))
            if (const auto kick = song.findDuckerTrigger (*effect))
                return kick->getName();

        return juce::String();
    };

    context.secondsPerBeat = [this]
    {
        const sync::TempoMap tempo (song);
        const auto seconds = playheadSeconds != nullptr ? playheadSeconds() : 0.0;
        return 60.0 / juce::jmax (1.0, tempo.bpmAt (tempo.beatAt (juce::jmax (0.0, seconds))));
    };

    // What it would do to what is ahead, for a type that draws that. No
    // track beside it at first; a sidechain's source is drawn regardless.
    if (const auto effect = findEffect (effectId))
        if (const auto* row = plugins::findEffectDescriptor (effect->getType());
            row != nullptr && row->preview != plugins::EffectPreviewKind::none)
            context.preview = std::make_shared<EffectPreviewSource> (EffectPreviewSource::Setup {
                song.state, [this] { return playheadSeconds != nullptr ? playheadSeconds() : 0.0; },
                effectId, juce::String(), row->preview,
                [this] { return loopSeconds != nullptr ? loopSeconds() : juce::Range<double>(); },
                [this] { return auditionSource != nullptr ? auditionSource() : std::nullopt; },
                row->picksSidechainOnPicture() && song.findGenerator (ownerId)
                    ? [this, ownerId, effectId] (const juce::String& sourceId, bool ownUndoStep)
                      {
                          auto e = findEffect (effectId);
                          const auto heard = song.findGenerator (sourceId);
                          if (! e || (sourceId.isNotEmpty() && (sourceId == ownerId || ! heard || ! heard->makesSound())))
                              return false;
                          if (ownUndoStep)
                              undoManager.beginNewTransaction();
                          e->setDuckSourceId (sourceId, &undoManager);
                          return true;
                      }
                    : std::function<bool (const juce::String&, bool)>() });

    // As it was last turned in any effect's window.
    constexpr auto foresightKey = "effectForesight";
    context.foresight = AppSettings::get().getBoolValue (foresightKey, true);
    context.keepForesight = [foresightKey] (bool on) { AppSettings::get().setValue (foresightKey, on); };

    return context;
}

void EffectWindows::open (const juce::String& ownerId, const juce::String& effectId)
{
    if (auto existing = windows.find (effectId); existing != windows.end())
    {
        existing->second.window->toFront (true);
        return;
    }

    const auto effect = findEffect (effectId);

    if (! effect)
        return;

    // destruction is deferred: the close callback runs inside the window's own
    // member function
    auto onClose = [safe = juce::WeakReference<EffectWindows> (this), effectId]
    {
        juce::MessageManager::callAsync ([safe, effectId]
        {
            if (safe != nullptr)
                safe->close (effectId);
        });
    };

    OpenWindow opened;

    // An external effect (no row in the effect table) brings its own UI, from
    // the instance the sync keeps for the effect's model id; one of Carve's
    // gets its knobs, on the effect's tree in the song.
    const auto* row = plugins::findEffectDescriptor (effect->getType());

    if (row == nullptr)
    {
        opened.hosted = plugins::LiveShared::findObject<plugins::HostedInstance> (plugins::LiveShared::effectKey (effectId));

        if (opened.hosted != nullptr && opened.hosted->getPlugin() != nullptr)
            opened.window = std::make_unique<PluginEditorWindow> (opened.hosted, std::move (onClose));
    }
    else
    {
        opened.state = effect->getInternalState();

        if (! opened.state.isValid())
            return;   // the sync has not stored this one's settings yet

        // The compressor has a sidechain input; the picker lets the user feed
        // another generator into it. The choice is written to the model, so it
        // saves and undoes like everything else; the engine routes the audio.
        EffectWindowSource source { { plugins::LiveShared::effectKey (effectId), opened.state, &undoManager },
                                    makeGraphContext (ownerId, effectId), std::nullopt };
        const auto sidechain = row->sidechain;

        if (sidechain == plugins::EffectSidechain::audio && ! row->picksSidechainOnPicture())
        {
            if (auto generator = song.findGenerator (ownerId))
            {
                SidechainPicker built;
                built.currentSourceId = effect->getSidechainSourceId();

                // Every generator but the one this compressor sits on: a
                // track feeding its own compressor's trigger is just
                // ordinary compression with extra steps.
                for (const auto& sidechainSource : song.getSoundingGenerators())
                    if (sidechainSource.getId() != ownerId)
                        built.sources.push_back ({ sidechainSource.getId(), sidechainSource.getName() });

                built.onSourceChanged = [this, effectId] (const juce::String& sourceId)
                {
                    if (auto e = findEffect (effectId))
                    {
                        undoManager.beginNewTransaction();
                        e->setSidechainSourceId (sourceId, &undoManager);
                    }
                };

                source.sidechainPicker = std::move (built);
            }
        }

        if (sidechain == plugins::EffectSidechain::kickTrigger)
            source.sidechainPicker = makeDuckerTriggerPicker (ownerId, effectId);

        opened.window = std::make_unique<EffectParameterWindow> (std::move (source), std::move (onClose));
    }

    if (opened.window != nullptr)
    {
        windows[effectId] = std::move (opened);
        startTimerHz (30);
    }
}

// The Ducker's trigger: only Kick Designers, and only the ones the model
// allows for this chain (see Song::getDuckerTriggerCandidates). Any chain can
// carry one -- a generator, a group, a return -- so the effect is found
// through the chain site rather than as a generator's.
SidechainPicker EffectWindows::makeDuckerTriggerPicker (const juce::String& ownerId, const juce::String& effectId)
{
    SidechainPicker built;
    built.prefix = TRANS ("Trigger: ");
    built.noneText = TRANS ("Trigger: none (no ducking)");

    if (auto effect = findEffect (effectId))
        if (auto kick = song.findDuckerTrigger (*effect))
            built.currentSourceId = kick->getId();

    for (const auto& kick : song.getDuckerTriggerCandidates (ownerId))
        built.sources.push_back ({ kick.getId(), kick.getName() });

    built.onSourceChanged = [this, effectId] (const juce::String& kickId)
    {
        if (auto effect = findEffect (effectId))
        {
            undoManager.beginNewTransaction();
            song.setDuckerTrigger (*effect, kickId, &undoManager);
        }
    };

    return built;
}

void EffectWindows::close (const juce::String& effectId)
{
    windows.erase (effectId);

    if (windows.empty())
        stopTimer();
}

void EffectWindows::timerCallback()
{
    juce::StringArray stale;

    for (const auto& [effectId, opened] : windows)
    {
        const auto effect = findEffect (effectId);
        const bool same = effect && (opened.hosted != nullptr
                                         ? plugins::LiveShared::findObject<plugins::HostedInstance> (plugins::LiveShared::effectKey (effectId)) == opened.hosted
                                         : effect->getInternalState() == opened.state);
        if (! same)
            stale.add (effectId);
    }

    // Erasing inside the loop above would invalidate it.
    for (const auto& effectId : stale)
        close (effectId);
}

} // namespace carve::app

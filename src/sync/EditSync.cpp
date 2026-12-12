#include "EditSync.h"
#include "base/PerfProbe.h"

#include <map>
#include <utility>

#include "AutomationSync.h"
#include "ClipSync.h"
#include "EffectChains.h"
#include "EffectSync.h"
#include "EngineIds.h"
#include "plugins/HostedPlugin.h"
#include "InstrumentSync.h"
#include "MixerSync.h"
#include "PluginBinding.h"
#include "model/ModelProblems.h"

namespace carve::sync
{

// The parts of a sync, one file per thing they reconcile: InstrumentSync,
// EffectSync, MixerSync, AutomationSync, ClipSync (with ClipContent and
// TriggerContent compiling what a MIDI clip holds). This file puts them in
// order, and lays out the tracks they work on.
using namespace detail;

namespace
{
    // Rebuilds the Edit's tempo sequence from the model. Everything downstream
    // is positioned in beats and converted through this sequence, so it has to
    // be right before a single clip is placed.
    //
    // remapEdit is false throughout: it exists to drag an Edit's clips along
    // with a tempo change, and ours are rebuilt from the model straight after,
    // so letting it move them too would apply the change twice.
    void syncTempoSequence (const model::Song& song, te::Edit& edit)
    {
        auto& sequence = edit.tempoSequence;

        for (int i = sequence.getNumTempos(); --i > 0;)
            sequence.removeTempo (i, false);

        if (auto first = sequence.getTempo (0))
            if (! juce::exactlyEqual (first->getBpm(), song.getTempo()))
                first->setBpm (song.getTempo());

        for (const auto& change : song.getTempoChanges())
        {
            // A change at beat zero replaces the sequence's own first tempo
            // rather than adding a second one on top of it.
            if (change.getStartBeat() <= 0.0)
            {
                if (auto first = sequence.getTempo (0))
                    first->setBpm (change.getBpm());

                continue;
            }

            sequence.insertTempo (te::BeatPosition::fromBeats (change.getStartBeat()),
                                  change.getBpm(), 1.0f);
        }

        for (int i = sequence.getNumTimeSigs(); --i > 0;)
            sequence.removeTimeSig (i);

        auto applySignature = [] (te::TimeSigSetting& setting, model::TimeSignature sig)
        {
            setting.numerator = sig.numerator;
            setting.denominator = sig.denominator;
        };

        if (auto first = sequence.getTimeSig (0))
            applySignature (*first, song.getTimeSigAt (0.0));

        for (const auto& change : song.getTimeSigChanges())
        {
            if (change.getStartBeat() <= 0.0)
                continue;   // already applied as the sequence's first

            if (auto inserted = sequence.insertTimeSig (te::BeatPosition::fromBeats (change.getStartBeat())))
                applySignature (*inserted, change.getSignature());
        }
    }

} // namespace

double auditionLengthBeats (const model::Song& song, const Audition& audition)
{
    double longest = 0.0;

    for (const auto& entry : audition.entries)
        if (auto generator = song.findGenerator (entry.generatorId))
            if (auto pattern = generator->findPattern (entry.patternId))
                longest = std::max (longest, pattern->getLengthBeats());

    return longest;
}

void syncSongToEdit (const model::Song& song, te::Edit& edit, bool rebuildInstruments,
                     const Audition* audition)
{
    { perf::Scope p ("sync.tempo"); syncTempoSequence (song, edit); }
    { perf::Scope p ("sync.master"); syncMasterBus (song, edit); }

    const auto generators = song.getSoundingGenerators();
    const auto groups = song.getGroups();
    const auto returns = song.getReturns();

    // Computed once: every auditioned clip is cut to the same loop, and the
    // generators are walked one at a time below.
    const auto auditionLoopBeats = audition != nullptr ? auditionLengthBeats (song, *audition) : 0.0;

    // Track layout: generator tracks first -- one per generator that makes
    // sound (a visual sampler has none), in generator order -- then one track
    // per group bus, then one per return bus. Bus tracks are told apart by a
    // stamp, never by position -- an index shift must not point the generator
    // sync at a track full of shared reverb, which is how the first attempt at
    // this died.
    {
        perf::Scope layoutProbe ("sync.layout");
        auto all = te::getAudioTracks (edit);

        // Bus tracks whose bus is gone, then surplus generator tracks from the
        // end (preserving generator order).
        for (int i = all.size(); --i >= 0;)
        {
            const bool returnIsGone = sync::isReturnTrack (*all[i])
                                       && ! song.findReturn (sync::getReturnTrackId (*all[i]));
            const bool groupIsGone = sync::isGroupTrack (*all[i])
                                      && ! song.findGroup (sync::getGroupTrackId (*all[i]));

            if (returnIsGone || groupIsGone)
                edit.deleteTrack (all[i]);
        }

        auto generatorTracks = [&edit]
        {
            juce::Array<te::AudioTrack*> result;

            for (auto track : te::getAudioTracks (edit))
                if (! sync::isBusTrack (*track))
                    result.add (track);

            return result;
        };

        // Each generator's track, found by its stamp. A track with no stamp
        // (an Edit's own first track) is taken by whichever generator has
        // none yet; one stamped with a generator that is gone goes.
        {
            std::map<juce::String, te::AudioTrack*> byGenerator;
            juce::Array<te::AudioTrack*> unstamped;

            for (auto track : generatorTracks())
            {
                const auto id = sync::getGeneratorTrackId (*track);

                if (id.isEmpty())
                    unstamped.add (track);
                else if (song.findGenerator (id) && byGenerator.count (id) == 0)
                    byGenerator[id] = track;
                else
                    edit.deleteTrack (track);
            }

            juce::Array<te::AudioTrack*> wanted;

            for (const auto& generator : generators)
            {
                te::AudioTrack* track = nullptr;

                if (auto found = byGenerator.find (generator.getId()); found != byGenerator.end())
                    track = found->second;
                else if (! unstamped.isEmpty())
                    track = unstamped.removeAndReturn (0);
                else
                    track = edit.insertNewAudioTrack (te::TrackInsertPoint::getEndOfTracks (edit), nullptr).get();

                if (track == nullptr)
                    continue;

                track->state.setProperty (sync::generatorIdProperty, generator.getId(), nullptr);
                wanted.add (track);
            }

            for (auto track : unstamped)
                edit.deleteTrack (track);

            // In generator order, ahead of everything else. Steady state
            // moves nothing.
            for (int i = 0; i < wanted.size(); ++i)
            {
                const auto audio = te::getAudioTracks (edit);

                if (audio[i] == wanted[i])
                    continue;

                if (i == 0)
                    edit.moveTrack (wanted[i], te::TrackInsertPoint (*audio[0], true));
                else
                    edit.moveTrack (wanted[i], te::TrackInsertPoint (*wanted[i - 1], false));
            }
        }

        for (const auto& group : groups)
        {
            bool exists = false;

            for (auto track : te::getAudioTracks (edit))
                if (sync::getGroupTrackId (*track) == group.getId())
                    exists = true;

            if (! exists)
                if (auto track = edit.insertNewAudioTrack (te::TrackInsertPoint::getEndOfTracks (edit), nullptr))
                    track->state.setProperty (sync::groupIdProperty, group.getId(), nullptr);
        }

        for (const auto& ret : returns)
        {
            bool exists = false;

            for (auto track : te::getAudioTracks (edit))
                if (sync::getReturnTrackId (*track) == ret.getId())
                    exists = true;

            if (! exists)
                if (auto track = edit.insertNewAudioTrack (te::TrackInsertPoint::getEndOfTracks (edit), nullptr))
                    track->state.setProperty (sync::returnIdProperty, ret.getId(), nullptr);
        }

        // Order: a generator added while busses exist appears at the very end,
        // behind them, and a group made after a return sits behind that. Sort
        // by what kind of track each one is, by moving whichever is out of
        // order to the end until none is. Steady state makes no moves and
        // rebuilds nothing.
        auto rankOf = [] (const te::Track& track)
        {
            return sync::isReturnTrack (track) ? 2 : (sync::isGroupTrack (track) ? 1 : 0);
        };

        for (bool moved = true; moved; )
        {
            moved = false;
            auto all2 = te::getAudioTracks (edit);

            for (int i = 0; i < all2.size() - 1; ++i)
            {
                if (rankOf (*all2[i]) > rankOf (*all2[i + 1]))
                {
                    edit.moveTrack (all2[i], te::TrackInsertPoint (nullptr, all2[all2.size() - 1]));
                    moved = true;
                    break;
                }
            }
        }
    }

    // Everything below addresses generator tracks only.
    juce::Array<te::AudioTrack*> tracks;

    for (auto track : te::getAudioTracks (edit))
        if (! sync::isBusTrack (*track))
            tracks.add (track);

    for (int i = 0; i < (int) generators.size(); ++i)
    {
        const auto& generator = generators[(size_t) i];
        auto& track = *tracks[i];

        if (track.getName() != generator.getName())
            track.setName (generator.getName());

        if (rebuildInstruments)
            removeInstruments (track);

        { perf::Scope p ("sync.instrument"); ensureInstrument (edit, track, song, generator); }
        { perf::Scope p ("sync.effects"); syncEffects (edit, track, generator); }
        { perf::Scope p ("sync.sends"); syncSends (song, edit, track, generator); }
        { perf::Scope p ("sync.mixer"); applyMixerState (song, generator, track); }
        { perf::Scope p ("sync.routing"); applyRouting (song, edit, track, generator); }

        if (generator.isAudio())
        {
            perf::Scope p ("sync.audioClips");
            syncAudioClips (song, generator, edit, track);
        }
        else
        {
            perf::Scope p (clipsScopeName (sync::findNoteContent (generator.getType())));
            rebuildClips (song, generator, edit, track, audition, auditionLoopBeats);
        }
    }

    { perf::Scope p ("sync.groups"); syncGroups (song, edit); }
    { perf::Scope p ("sync.sidechains"); syncSidechains (song, tracks); }
    { perf::Scope p ("sync.automation"); syncAutomation (song, edit, tracks); }
    { perf::Scope p ("sync.modifiers"); syncModifiers (song, tracks); }
    { perf::Scope p ("sync.returns"); syncReturns (song, edit); }
    { perf::Scope p ("sync.duckers"); syncDuckers (song, edit); }

   #if JUCE_DEBUG
    // Every debug session is a search for the class of bug this checks for:
    // an owner enumerated in one place and forgotten in another. See
    // findSyncProblems, which the property tests assert on too.
    for (const auto& problem : sync::findSyncProblems (song, edit))
    {
        DBG ("sync invariant broken: " << problem);
        jassertfalse;
    }

    // And the song's own rules, here rather than at each transaction: a sync
    // follows every edit, coalesced to one per message-loop tick, so this is
    // as often as anything could look and no more. One walk of the tree,
    // cheap beside the sync it rides on, and compiled out of a Release build.
    for (const auto& problem : model::findModelProblems (song))
    {
        DBG ("model invariant broken: " << problem);
        jassertfalse;
    }
   #endif
}

void flushSamplerLoads (te::Edit& edit)
{
    constexpr int maxAttempts = 200;

    for (int attempt = 0; attempt < maxAttempts && ! samplerSoundsAreLoaded (edit); ++attempt)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

    waitForVoiceRenders (edit, 300000);
}

int countPendingVoiceNotes (te::Edit& edit)
{
    int pending = 0;

    for (auto track : te::getAudioTracks (edit))
        if (auto singer = track->pluginList.findFirstPluginOfType<plugins::UtauPlugin>())
            pending += singer->getNumPending();

    return pending;
}

bool waitForVoiceRenders (te::Edit& edit, int timeoutMs)
{
    bool allDone = true;

    for (auto track : te::getAudioTracks (edit))
        if (auto singer = track->pluginList.findFirstPluginOfType<plugins::UtauPlugin>())
            allDone = singer->waitForRenders (timeoutMs) && allDone;

    return allDone;
}

void EditSync::captureLivePluginState()
{
    sync::captureLivePluginState (song, edit);
}

void captureLivePluginState (const model::Song& song, te::Edit& edit, CaptureFor purpose)
{
    // Every chain the song has, from one enumeration: a kind of chain that is
    // not in that list is not in the app either, which is the only way this
    // stays complete. It was three hand-written loops before, and the one that
    // was missing -- the master's -- meant a limiter on the master came back
    // at its defaults every time a song was reopened.
    for (auto& site : sync::getEffectChainSites (song, edit))
        for (auto effect : site.effects)
            if (auto plugin = site.findPlugin (effect.getId()))
                captureEffectState (effect, *plugin, purpose);

    // The instruments, which belong to a generator rather than to a chain.
    const auto generators = song.getSoundingGenerators();
    const auto tracks = te::getAudioTracks (edit);

    for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
    {
        auto generator = generators[(size_t) i];

        // The built-in instruments keep their knobs in their own tree, and
        // until this copied it into the song every 4OSC came back at its
        // defaults on reload.
        if (generator.keepsPluginState())
        {
            // Only the instrument the generator's type plays: a track not yet
            // rebuilt for a replaced instrument still holds the old one, whose
            // knobs are not the new type's.
            const char* typeName = sync::findInstrumentPluginType (generator.getType());

            if (auto instrument = findInstrument (*tracks[i]))
                if (dynamic_cast<plugins::HostedPlugin*> (instrument) == nullptr
                     && typeName != nullptr && instrument->getPluginType() == typeName)
                    generator.setInternalState (captureInternalState (*instrument, purpose), nullptr);

            continue;
        }

        if (! generator.isPlugin())
            continue;

        // The instrument, not the first hosted plugin: an insert effect can
        // be one too.
        if (auto external = dynamic_cast<plugins::HostedPlugin*> (findInstrument (*tracks[i])))
            if (const auto chunk = external->saveState(); chunk.isNotEmpty())
                generator.setPluginState (chunk, nullptr);
    }
}

void dropStaleInstrumentStates (const model::Song& song)
{
    for (auto generator : song.getGenerators())
    {
        if (generator.getNumInternalStates() == 0)
            continue;

        // A type that keeps none (an external plugin, a sampler) keeps none of
        // them: replaceInstrument would have taken them all, so they can only
        // be left over from a file written before it did.
        const char* typeName = generator.keepsPluginState() ? sync::findInstrumentPluginType (generator.getType())
                                                            : nullptr;
        generator.dropInternalStatesOtherThan (typeName != nullptr ? juce::String (typeName) : juce::String(),
                                               nullptr);
    }
}

EditSync::EditSync (model::Song songToWatch, te::Edit& targetEdit)
    : song (std::move (songToWatch)), edit (targetEdit)
{
    song.state.addListener (this);
    resyncNow();
}

EditSync::~EditSync()
{
    cancelPendingUpdate();
    stopTimer();
    song.state.removeListener (this);
}

void EditSync::scheduleResync()
{
    if (! edit.getTransport().isPlaying())
    {
        triggerAsyncUpdate();
        return;
    }

    if (isTimerRunning() || isUpdatePending())
        return;

    const auto sinceLast = juce::Time::getMillisecondCounter() - lastResyncMs;

    if (sinceLast >= (juce::uint32) playingResyncIntervalMs)
        triggerAsyncUpdate();
    else
        startTimer (playingResyncIntervalMs - (int) sinceLast);
}

void EditSync::resyncNow()
{
    carve::perf::Scope perfProbe ("sync.full");
    cancelPendingUpdate();
    stopTimer();
    lastResyncMs = juce::Time::getMillisecondCounter();
    syncSongToEdit (song, edit, std::exchange (firstSync, false), audition ? &*audition : nullptr);
    bindPlugins();

    if (onSynced)
    {
        perf::Scope p ("sync.onSynced");
        onSynced();
    }
    editChanged();
}

void EditSync::bindPlugins()
{
    // The trees it writes for plugins the song had none for are not changes
    // for the sync to act on: the plugins were built from them.
    const juce::ScopedValueSetter<bool> notAnEdit (binding, true);
    bindPluginStates (song, edit, undoManager);
}

void EditSync::setUndoManager (juce::UndoManager* um)
{
    undoManager = um;
    bindPlugins();
}

void EditSync::followPluginState (const juce::ValueTree& pluginState, const juce::Identifier* property)
{
    if (applyModelPluginState (edit, pluginState, property))
        editChanged();
    else
        scheduleResync();   // no live plugin follows this tree yet: the resync builds one from it
}

void EditSync::reloadAudioClip (const juce::String& placementId)
{
    if (placementId.isEmpty())
        return;

    // The engine caches what it parsed off the file (length, sample rate) and
    // keeps readers open on it, both keyed by path, so a re-insert alone would
    // build the new clip on the old file's figures. Told to look again first.
    for (const auto& placement : song.getPlaylist().getAudioClips())
        if (placement.getId() == placementId && placement.getFile().existsAsFile())
            edit.engine.getAudioFileManager().forceFileUpdate (te::AudioFile (edit.engine, placement.getFile()));

    // Copies: removal mutates the lists being walked. With the clip gone the
    // resync below finds a placement with nothing to match and inserts it
    // afresh, which is the one path that reads the file.
    for (auto track : te::getAudioTracks (edit))
        for (auto clip : juce::Array<te::Clip*> (track->getClips()))
            if (getAudioClipId (*clip) == placementId)
                clip->removeFromParent();

    resyncNow();
}

void EditSync::setAudition (std::optional<Audition> newAudition)
{
    if (audition == newAudition)
        return;

    audition = std::move (newAudition);
    resyncNow();
}

void EditSync::setMasteringActive (bool shouldBeActive)
{
    if (isMasteringActive() == shouldBeActive)
        return;

    sync::setMasteringActive (edit, shouldBeActive);
    resyncNow();
}

bool EditSync::isMasteringActive() const
{
    return sync::isMasteringActive (edit);
}

void EditSync::applyTempoOnly()
{
    if (leaveToPendingResync())
        return;

    // Pattern mode's clips run from beat zero to the loop's length, and
    // their ends are worked out in seconds: only a full sync writes them
    // again (repositionPatternClips knows the playlist's clips only).
    if (audition)
    {
        scheduleResync();
        return;
    }

    syncTempoSequence (song, edit);

    const auto generators = song.getSoundingGenerators();
    const auto tracks = te::getAudioTracks (edit);

    for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
    {
        const auto& generator = generators[(size_t) i];

        // Clips holding times in seconds (a singer's notes, a break's
        // triggers) were worked out at the old tempo: only a full sync
        // writes them again.
        if (sync::isTimedInSeconds (sync::findNoteContent (generator.getType())))
        {
            scheduleResync();
            return;
        }

        if (! repositionPatternClips (song, generator, edit, *tracks[i]))
        {
            // The clips are not what this path assumed, so fall back rather
            // than leave them where the old tempo put them.
            scheduleResync();
            return;
        }

        // Audio placements move too: their start is musical even though their
        // length is not. syncAudioClips already only writes what differs --
        // and keeps nothing but wave clips, so it is for an audio
        // generator's track alone: handed an instrument's, it took every
        // MIDI clip off it (spec/editsync.qnt).
        if (generator.isAudio())
            syncAudioClips (song, generator, edit, *tracks[i]);
    }

    // Automation curves are written to the engine in seconds, so a tempo
    // change moves every point's wall-clock position.
    applyAutomationOnly();

    // As are a ducker's kick notes.
    syncDuckers (song, edit);
    editChanged();
}

void EditSync::applySendsAndReturnsOnly()
{
    if (leaveToPendingResync())
        return;

    syncReturns (song, edit);

    const auto generators = song.getSoundingGenerators();
    juce::Array<te::AudioTrack*> generatorTracks;

    for (auto track : te::getAudioTracks (edit))
        if (! sync::isBusTrack (*track))
            generatorTracks.add (track);

    for (int i = 0; i < (int) generators.size() && i < generatorTracks.size(); ++i)
        syncSends (song, edit, *generatorTracks[i], generators[(size_t) i]);
    editChanged();
}

void EditSync::applyAutomationOnly()
{
    if (leaveToPendingResync())
        return;

    juce::Array<te::AudioTrack*> generatorTracks;

    for (auto track : te::getAudioTracks (edit))
        if (! sync::isBusTrack (*track))
            generatorTracks.add (track);

    syncAutomation (song, edit, generatorTracks);
    editChanged();
}

void EditSync::applyMixerStateOnly()
{
    if (leaveToPendingResync())
        return;

    const auto generators = song.getSoundingGenerators();

    juce::Array<te::AudioTrack*> generatorTracks;

    for (auto track : te::getAudioTracks (edit))
        if (! sync::isBusTrack (*track))
            generatorTracks.add (track);

    for (int i = 0; i < (int) generators.size() && i < generatorTracks.size(); ++i)
        applyMixerState (song, generators[(size_t) i], *generatorTracks[i]);

    // A group's own fader is a mixer move like any other. Its mute and solo
    // reach its members through the loop above, which reads the group as well.
    for (auto track : te::getAudioTracks (edit))
    {
        const auto group = song.findGroup (sync::getGroupTrackId (*track));

        if (! group)
            continue;

        if (auto volume = track->getVolumePlugin())
        {
            applyPanLaw (song, *volume);

            if (std::abs (volume->getVolumeDb() - group->getVolumeDb()) > 0.01f)
                volume->setVolumeDb (group->getVolumeDb());

            if (std::abs (volume->getPan() - group->getPan()) > 0.001f)
                volume->setPan (group->getPan());
        }

        if (track->isMuted (false) != group->isMuted())
            track->setMute (group->isMuted());
    }
    editChanged();
}

} // namespace carve::sync

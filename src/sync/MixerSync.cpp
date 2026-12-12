#include "MixerSync.h"

#include <map>

#include "EffectChains.h"
#include "EffectSync.h"
#include "EngineIds.h"
#include "../plugins/DuckerPlugin.h"
#include "../plugins/MeteredCompressorPlugin.h"
#include "../plugins/LiveShared.h"
#include "ClipContent.h"
#include "SongTempo.h"

namespace carve::sync::detail
{

namespace
{
    // When a Kick Designer's notes start, as the ducker wants them: from the
    // kick's clips compiled as the sync compiles them for both engines
    // (ClipContent.h), so that whatever plays -- the playlist, a placement
    // longer than its pattern, Pattern mode's looped audition -- is what
    // pumps, with no second copy of the rules that expand a placement into
    // notes, and nothing read back from an Edit.
    std::vector<plugins::ducker::Trigger> kickTriggers (const model::Song& song, const model::Generator& kick,
                                                         const tracktion::tempo::Sequence& tempo,
                                                         const Audition* audition, double auditionLoopBeats)
    {
        std::vector<plugins::ducker::Trigger> triggers;

        for (const auto& clip : compileClips (song, kick, tempo, nullptr, nullptr, audition, auditionLoopBeats))
        {
            for (const auto& note : clip.notes)
            {
                if (note.startBeats < 0.0 || note.startBeats >= clip.lengthBeats)
                    continue;

                const auto time = tempo.toTime (te::BeatPosition::fromBeats (clip.startBeat + note.startBeats));
                triggers.push_back ({ time.inSeconds(), 1.0 / tempo.getBeatsPerSecondAt (time).v });
            }
        }

        std::sort (triggers.begin(), triggers.end(),
                   [] (const auto& a, const auto& b) { return a.time < b.time; });

        // A chord on the kick is one hit.
        triggers.erase (std::unique (triggers.begin(), triggers.end(),
                                     [] (const auto& a, const auto& b) { return std::abs (a.time - b.time) < 1.0e-9; }),
                        triggers.end());
        return triggers;
    }

} // namespace

// The song's pan law, on a fader. Set on each plugin rather than through
// tracktion's process-wide default, which belongs to no song.
void applyPanLaw (const model::Song& song, te::VolumeAndPanPlugin& volume)
{
    const auto law = song.getPanLaw() == model::Song::PanLaw::equalPower ? te::PanLaw3dBCenterUnity
                                                                         : te::PanLawLinear;
    if (volume.getPanLaw() != law)
        volume.setPanLaw (law);
}

// Volume/pan round-trip through the fader taper, so compare loosely rather
// than re-setting (and re-notifying) the parameter on every sync.
void applyMixerState (const model::Song& song, const model::Generator& generator, te::AudioTrack& track)
{
    if (auto volume = track.getVolumePlugin())
    {
        applyPanLaw (song, *volume);

        if (std::abs (volume->getVolumeDb() - generator.getVolumeDb()) > 0.01f)
            volume->setVolumeDb (generator.getVolumeDb());

        if (std::abs (volume->getPan() - generator.getPan()) > 0.001f)
            volume->setPan (generator.getPan());
    }

    // A reference track is never in the mix: muted whatever its switch
    // says, and its solo is not the engine's -- soloing it is what plays
    // it, through the reference player, while the mix carries on beneath.
    if (generator.isReference())
    {
        if (! track.isMuted (false))
            track.setMute (true);

        if (track.isSolo (false))
            track.setSolo (false);

        return;
    }

    if (track.isMuted (false) != generator.isMuted())
        track.setMute (generator.isMuted());

    // A soloed group is its members soloed. The engine's solo is "only
    // soloed tracks play", and a group's own track never carries it: it is
    // solo-isolated (see syncGroups) so that a soloed member is still
    // heard through the bus it plays into, and a track that is always
    // played cannot also be the thing that silences everything else.
    const auto group = song.findGroup (generator.getGroupId());
    const bool soloed = generator.isSoloed() || (group && group->isSoloed());

    if (track.isSolo (false) != soloed)
        track.setSolo (soloed);
}

// Applies the model's sidechain routing to the live effect plugins.
//
// The engine does the heavy lifting: any plugin whose sidechainSourceID
// names a track makes the node builder tap that track post-fader and feed
// the plugin's third channel onward -- nothing is inserted anywhere. This
// only has to keep three plugin-state values in step with one model
// property, compare-before-set so a steady-state resync touches nothing.
void syncSidechains (const model::Song& song,
                     const juce::Array<te::AudioTrack*>& tracks)
{
    const auto generators = song.getSoundingGenerators();

    auto trackIdFor = [&] (const juce::String& generatorId) -> te::EditItemID
    {
        for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
            if (generators[(size_t) i].getId() == generatorId)
                return tracks[i]->itemID;

        return {};
    };

    static const juce::Identifier sidechainTriggerId ("sidechainTrigger");

    for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
    {
        for (const auto& effect : generators[(size_t) i].getEffectChain().getEffects())
        {
            auto* plugin = findEffectPlugin (*tracks[i], effect.getId());
            if (plugin == nullptr)
                continue;

            // A ducker's "source" is the kick it follows by its notes,
            // not audio to tap: syncDuckers deals with it.
            if (effect.isDucker())
                continue;

            // A source that no longer resolves (the generator was deleted)
            // reads the same as none: the live side is cleared and the
            // compressor falls back to compressing its own input.
            const auto wanted = trackIdFor (effect.getSidechainSourceId());

            if (plugin->getSidechainSourceID() != wanted)
            {
                plugin->setSidechainSourceID (wanted);

                // 0->0, 1->1 pass the track through; 2->2 (and 3->2 for a
                // stereo source) feed the tap into the trigger channel.
                if (wanted.isValid() && plugin->getNumWires() == 0)
                    plugin->guessSidechainRouting();
            }

            if (auto compressor = dynamic_cast<plugins::MeteredCompressorPlugin*> (plugin))
            {
                const bool trigger = wanted.isValid();

                if (compressor->useSidechainTrigger.get() != trigger)
                    compressor->state.setProperty (sidechainTriggerId, trigger, nullptr);
            }
        }
    }
}

// Hands every Ducker the note times of the Kick Designer it follows, or
// nothing (which it passes its input through on), into the Shared kept for
// the ducker's model id (plugins::LiveShared), which both engines play from.
// Run after the clips are built, and again after a tempo change has moved
// them. The Edit only for the window's name of the kick.
void syncDuckers (const model::Song& song, te::Edit& edit, const Audition* audition)
{
    jassert (juce::String (plugins::DuckerPlugin::xmlTypeName) == model::Effect::duckerType);

    const auto tempo = tempoSequenceOf (song);
    const auto loopBeats = audition != nullptr ? auditionLengthBeats (song, *audition) : 0.0;
    std::map<juce::String, std::vector<plugins::ducker::Trigger>> byKick;

    forEachEffect (song, [&] (model::Effect effect)
    {
        if (! effect.isDucker())
            return;

        auto shared = plugins::LiveShared::obtain<plugins::DuckerKernel> (plugins::LiveShared::effectKey (effect.getId()));
        const auto kick = song.findDuckerTrigger (effect);

        if (! kick)
        {
            shared->setTriggers ({});
            return;
        }

        auto found = byKick.find (kick->getId());

        if (found == byKick.end())
            found = byKick.emplace (kick->getId(), kickTriggers (song, *kick, tempo, audition, loopBeats)).first;

        shared->setTriggers (found->second);
    });

    for (const auto& site : sync::getEffectChainSites (song, edit))
        for (const auto& effect : site.effects)
            if (auto* ducker = dynamic_cast<plugins::DuckerPlugin*> (site.findPlugin (effect.getId())))
                {
                    const auto kick = song.findDuckerTrigger (effect);
                    ducker->setTriggerName (kick ? kick->getName() : juce::String());
                }
}

// The return tracks' own contents: an AuxReturn at the head, then the
// bus's shared effects, then the track fader the mixer state drives.
// The group busses: a track each, carrying the group's fader, pan and
// effects, with everything in the group routed into it.
void syncGroups (const model::Song& song, te::Edit& edit)
{
    for (auto track : te::getAudioTracks (edit))
    {
        const auto groupTrackId = sync::getGroupTrackId (*track);

        if (groupTrackId.isEmpty())
            continue;

        auto group = song.findGroup (groupTrackId);

        if (! group)
            continue;   // deleted; track management removes it next pass

        if (track->getName() != group->getName())
            track->setName (group->getName());

        syncEffectChain (edit, sync::groupChainSite (*group, *track));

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

        // Soloing a track inside a group must not be silenced by the bus
        // it plays through -- the same thing a return needs, for the same
        // reason. A group's own solo is applied to its members instead
        // (see applyMixerState).
        if (! track->isSoloIsolate (false))
            track->setSoloIsolate (true);

        // The bus goes to the master. A group inside a group is not a
        // thing yet, and this is what keeps one from being made by accident.
        if (track->getOutput().getDestinationTrack() != nullptr)
            track->getOutput().setOutputToDefaultDevice (false);
    }
}

// Where a generator's track sends its audio: its group's track, or the
// master. Written only when it is wrong, because setting an output
// rebuilds the graph.
void applyRouting (const model::Song& song, te::Edit& edit,
                   te::AudioTrack& track, const model::Generator& generator)
{
    te::AudioTrack* groupTrack = nullptr;
    const auto groupId = generator.getGroupId();

    // A groupId naming nothing -- a hand-edited file, or a group removed
    // outside removeGroup -- is no group at all rather than a broken one.
    if (groupId.isNotEmpty() && song.findGroup (groupId))
        for (auto candidate : te::getAudioTracks (edit))
            if (sync::getGroupTrackId (*candidate) == groupId)
                groupTrack = candidate;

    auto& output = track.getOutput();

    // Two things have to be right, not one. A track output is stored as
    // the destination's *number* ("track 2"), and:
    //
    //  - the number is only turned back into a track when the stored
    //    string changes, so writing the number it already holds -- which
    //    is exactly what happens when a group is deleted and another is
    //    made in its place -- routes the audio nowhere at all;
    //  - a track left holding the number of a track that has since been
    //    deleted is not going to the master either. It is going nowhere,
    //    which is silence rather than the "back to the master" that
    //    leaving a group is supposed to mean.
    //
    // So the check is against what the number resolves to *and* against
    // what it says, and every write is followed by asking for the
    // resolution rather than hoping the write triggered one.
    if (groupTrack != nullptr)
    {
        if (output.getDestinationTrack() == groupTrack)
            return;

        output.setOutputToTrack (groupTrack);
    }
    else
    {
        if (output.usesDefaultAudioOut() && output.getDestinationTrack() == nullptr)
            return;

        output.setOutputToDefaultDevice (false);
    }

    output.updateOutput();
}

void syncReturns (const model::Song& song, te::Edit& edit)
{
    static const juce::Identifier busNumId ("busNum");

    for (auto track : te::getAudioTracks (edit))
    {
        const auto returnTrackId = sync::getReturnTrackId (*track);

        if (returnTrackId.isEmpty())
            continue;

        auto ret = song.findReturn (returnTrackId);
        if (! ret)
            continue;   // deleted; track management removes it next pass

        auto auxReturn = track->pluginList.findFirstPluginOfType<te::AuxReturnPlugin>();

        if (auxReturn == nullptr)
        {
            if (auto plugin = edit.getPluginCache().createNewPlugin (te::AuxReturnPlugin::xmlTypeName, {}))
            {
                track->pluginList.insertPlugin (plugin, 0, nullptr);
                auxReturn = dynamic_cast<te::AuxReturnPlugin*> (plugin.get());
            }
        }

        if (auxReturn != nullptr && auxReturn->busNumber.get() != ret->getBusNumber())
            auxReturn->state.setProperty (busNumId, ret->getBusNumber(), nullptr);

        if (track->getName() != ret->getName())
            track->setName (ret->getName());

        syncEffectChain (edit, sync::returnChainSite (*ret, *track));

        if (auto volume = track->getVolumePlugin())
            if (std::abs (volume->getVolumeDb() - ret->getVolumeDb()) > 0.01f)
                volume->setVolumeDb (ret->getVolumeDb());

        if (track->isMuted (false) != ret->isMuted())
            track->setMute (ret->isMuted());

        // Soloing a generator must not silence the shared reverb it sends
        // into, or solo would never sound like the mix.
        if (! track->isSoloIsolate (false))
            track->setSoloIsolate (true);
    }
}

// One AuxSendPlugin per (generator track, sent-to bus), post-fader.
// Invisible to the rest of the sync: it carries no effect id and is not an
// instrument type, so findInstrument and syncEffects both pass it by.
void syncSends (const model::Song& song, te::Edit& edit,
                te::AudioTrack& track, const model::Generator& generator)
{
    static const juce::Identifier busNumId ("busNum");

    auto busNumberFor = [&song] (const juce::String& returnId) -> int
    {
        if (auto ret = song.findReturn (returnId))
            return ret->getBusNumber();

        return 0;   // dangling send: the return was deleted
    };

    const auto sends = generator.getSends();

    // Copy: deleting mutates the list. A live send whose bus no model send
    // wants any more goes.
    for (auto plugin : te::Plugin::Array (track.pluginList.getPlugins()))
    {
        auto send = dynamic_cast<te::AuxSendPlugin*> (plugin);
        if (send == nullptr)
            continue;

        const auto wanted = std::any_of (sends.begin(), sends.end(),
                                         [&] (const model::Send& modelSend)
                                         {
                                             return busNumberFor (modelSend.getReturnId())
                                                      == send->busNumber.get();
                                         });

        if (! wanted)
            send->deleteFromParent();
    }

    for (const auto& modelSend : sends)
    {
        const auto bus = busNumberFor (modelSend.getReturnId());
        if (bus <= 0)
            continue;

        te::AuxSendPlugin* live = nullptr;

        for (auto plugin : track.pluginList.getPlugins())
            if (auto send = dynamic_cast<te::AuxSendPlugin*> (plugin))
                if (send->busNumber.get() == bus)
                    live = send;

        if (live == nullptr)
        {
            if (auto plugin = edit.getPluginCache().createNewPlugin (te::AuxSendPlugin::xmlTypeName, {}))
            {
                // At the end of the list: after the fader, so the send
                // follows the channel level the way a post-fader send should.
                track.pluginList.insertPlugin (plugin, track.pluginList.size(), nullptr);
                live = dynamic_cast<te::AuxSendPlugin*> (plugin.get());

                if (live != nullptr)
                    live->state.setProperty (busNumId, bus, nullptr);
            }
        }

        // The gain round-trips through the fader taper, so compare loosely
        // -- the same reason applyMixerState does.
        if (live != nullptr && std::abs (live->getGainDb() - modelSend.getGainDb()) > 0.01f)
            live->setGainDb (modelSend.getGainDb());
    }
}

} // namespace carve::sync::detail

#include "EditSync.h"
#include "base/PerfProbe.h"

#include <map>
#include <tuple>
#include <utility>

#include "EffectChains.h"
#include "EngineIds.h"
#include "model/Singing.h"
#include "../plugins/DistortionPlugin.h"
#include "../plugins/DuckerPlugin.h"
#include "../plugins/MeteredCompressorPlugin.h"
#include "../plugins/PitchShifterPlugin.h"
#include "../plugins/SaturationPlugin.h"

namespace carve::sync
{

namespace
{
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

    using sync::effectIdProperty;
    using sync::getEffectId;

    bool isEffect (const te::Plugin& plugin)  { return sync::isEffectPlugin (plugin); }

    void removeInstruments (te::AudioTrack& track)
    {
        for (auto plugin : track.pluginList.getPlugins())
            if (sync::isInstrumentPlugin (*plugin))
                plugin->deleteFromParent();
    }

    te::Plugin* findInstrument (te::AudioTrack& track)  { return sync::findInstrumentPlugin (track); }

    te::Plugin* findEffectPlugin (te::PluginList& plugins, const juce::String& effectId)
    {
        for (auto plugin : plugins.getPlugins())
            if (getEffectId (*plugin) == effectId)
                return plugin;

        return nullptr;
    }

    te::Plugin* findEffectPlugin (te::AudioTrack& track, const juce::String& effectId)
    {
        return findEffectPlugin (track.pluginList, effectId);
    }

    void restorePluginState (te::ExternalPlugin& external, const juce::String& base64)
    {
        if (base64.isEmpty())
            return;

        juce::MemoryBlock block;
        if (! block.fromBase64Encoding (base64) || block.isEmpty())
            return;

        if (auto instance = external.getAudioPluginInstance())
            instance->setStateInformation (block.getData(), (int) block.getSize());
    }

    void ensureExternalInstrument (te::Edit& edit, te::AudioTrack& track,
                                   const model::Generator& generator,
                                   const juce::PluginDescription& description)
    {
        if (auto existing = dynamic_cast<te::ExternalPlugin*> (findInstrument (track)))
            if (te::createIdentifierString (existing->desc)
                    == te::createIdentifierString (description))
                return;

        removeInstruments (track);

        auto plugin = edit.getPluginCache().createNewPlugin (
            te::ExternalPlugin::create (edit.engine, description));
        if (plugin == nullptr)
            return;

        track.pluginList.insertPlugin (plugin, 0, nullptr);

        if (auto external = dynamic_cast<te::ExternalPlugin*> (plugin.get()))
            restorePluginState (*external, generator.getPluginState());
    }

    // What a brand new synth should sound like. The engine's own defaults are a
    // sine with a tenth of a second of attack -- a soft pad, which is a fine
    // place to arrive at and the wrong place to start from: a note drawn in the
    // roll to hear whether the part works should speak the instant it is
    // played, and be bright enough to hear against a drum kit. Both are plain
    // properties of the plugin's tree, which is its parameter store, so writing
    // them is what its own UI would do -- and the user's later edits go to the
    // same place, which is why this only ever runs on a synth just created.
    void applyNewSynthDefaults (te::FourOscPlugin& synth)
    {
        // Oscillator::Waves: 0 off, 1 sine, 2 square.
        synth.state.setProperty (juce::Identifier ("waveShape1"), 2, nullptr);

        // The bottom of the range (0.001s), not zero: zero is outside it and
        // the parameter would clamp it back up. Both ends of the envelope: a
        // note should stop when it stops, so that what is heard is what was
        // drawn rather than a tail the roll knows nothing about.
        auto setToRangeStart = [&synth] (const juce::Identifier& property,
                                         const te::AutomatableParameter::Ptr& parameter)
        {
            if (parameter != nullptr)
                synth.state.setProperty (property, parameter->getValueRange().getStart(), nullptr);
        };

        setToRangeStart (te::IDs::ampAttack, synth.ampAttack);
        setToRangeStart (te::IDs::ampRelease, synth.ampRelease);

        // A low pass wide open. The filter does nothing here until it is
        // turned down, which is the point: it is switched on and out of the
        // way, so reaching for Cutoff does something rather than nothing (the
        // engine's own default is Off, where the cutoff knob is inert).
        // filterFreq is a note number over the audible range, so the top of it
        // is just under 20kHz.
        synth.state.setProperty (te::IDs::filterType, 1, nullptr);

        if (synth.filterFreq != nullptr)
            synth.state.setProperty (te::IDs::filterFreq,
                                     synth.filterFreq->getValueRange().getEnd(), nullptr);

        // A property write moves the tree but not the value an automatable
        // parameter caches beside it, and the voices read the cached one. The
        // plain CachedValues (waveShape1, filterType) took effect, while
        // attack, release and cutoff kept the engine's defaults -- so every
        // fresh synth played through a low pass at 440Hz with a tenth of a
        // second of attack, and only came out as written once the song was
        // saved and reopened, since a restored tree is read at construction.
        // PluginPresets::load does the same catch-up for the same reason.
        for (auto* parameter : synth.getAutomatableParameters())
            if (parameter != nullptr)
                parameter->updateFromAttachedValue();
    }

    // The built-in instruments whose settings are their own ValueTree, which
    // the song keeps under the generator (see Generator::getInternalState) --
    // so a loaded song hands that tree back to the plugin cache and gets its
    // sounds back, and only a generator with no stored state gets a
    // factory-fresh one. Which plugin each type is comes from the table in
    // EngineIds.h.
    void ensureInternalInstrument (te::Edit& edit, te::AudioTrack& track,
                                   const model::Generator& generator)
    {
        const char* typeName = sync::findInstrumentPluginType (generator.getType());

        // A type this build does not know: nothing to play it with.
        if (typeName == nullptr)
        {
            removeInstruments (track);
            return;
        }

        auto* existing = findInstrument (track);
        auto* existingSinger = dynamic_cast<plugins::VocalModelPlugin*> (existing);

        if (existing != nullptr && existing->getPluginType() == typeName
             && (existingSinger == nullptr || existingSinger->isEnglish() == generator.isEnglishVocalModel()))
            return;

        removeInstruments (track);

        te::Plugin::Ptr plugin;

        if (auto stored = generator.getInternalState (typeName); stored.isValid())
        {
            auto copy = stored.createCopy();
            copy.removeProperty (te::IDs::id, nullptr);   // files saved before ids were stripped
            plugin = edit.getPluginCache().createNewPlugin (copy);
        }
        else
        {
            plugin = edit.getPluginCache().createNewPlugin (typeName, {});

            if (auto synth = dynamic_cast<te::FourOscPlugin*> (plugin.get()))
                applyNewSynthDefaults (*synth);
        }

        // Modelled Voice (JP) and (EN) are one plugin, told which language
        // its lyrics are in.
        if (auto singer = dynamic_cast<plugins::VocalModelPlugin*> (plugin.get()))
            singer->setEnglish (generator.isEnglishVocalModel());

        if (plugin != nullptr)
            track.pluginList.insertPlugin (plugin, 0, nullptr);
    }

    // SamplerPlugin keeps its sounds as SOUND children of its own state tree,
    // but only exposes their media path through a list it rebuilds from an
    // async callback. Reading the tree directly is what lets a resync tell an
    // unchanged sound from a changed one -- and tell whether that rebuild has
    // happened yet, which flushSamplerLoads below needs.
    const juce::Identifier samplerSoundType ("SOUND");
    const juce::Identifier samplerSourceProperty ("source");

    juce::String getSoundSource (const te::SamplerPlugin& sampler, int soundIndex)
    {
        int index = 0;

        for (const auto& child : sampler.state)
            if (child.hasType (samplerSoundType) && index++ == soundIndex)
                return child[samplerSourceProperty].toString();

        return {};
    }

    // Reconciles the plugin's sounds against the model in place. Re-pointing a
    // sound the sampler already has is free, where removing and re-adding it
    // would throw away the audio it has read off disk and cut whatever it is
    // playing -- the same reason the effect chain matches instead of rebuilds.
    void syncSamplerSounds (te::SamplerPlugin& sampler, const model::Generator& generator)
    {
        const auto sounds = generator.getSounds();

        // Matched by source file rather than by index. A sampler's sounds are
        // addressed by key range, so their order means nothing to playback --
        // but matching positionally meant clearing one pad shifted every later
        // sound down and re-pointed its media, which makes the sampler read
        // those files off disk again for no reason.
        std::vector<bool> claimed ((size_t) sampler.getNumSounds(), false);

        // Slices of one break sent to several pads share a path; the one
        // already starting where this sound does is the one to keep, so
        // clearing a pad does not shuffle the others' excerpts around.
        auto claimExisting = [&] (const juce::String& path, double start) -> int
        {
            for (int pass = 0; pass < 2; ++pass)
                for (int i = 0; i < sampler.getNumSounds(); ++i)
                    if (! claimed[(size_t) i] && getSoundSource (sampler, i) == path
                         && (pass == 1 || std::abs (sampler.getSoundStartTime (i) - start) < 0.000001))
                    {
                        claimed[(size_t) i] = true;
                        return i;
                    }

            return -1;
        };

        for (const auto& sound : sounds)
        {
            const auto path = sound.getFile().getFullPathName();
            auto index = claimExisting (path, sound.getStartSeconds());

            if (index < 0)
            {
                // From the sound's start, with zero length meaning on to the
                // end of the file. A non-empty return
                // means the sampler is full, and so are we.
                if (sampler.addSound (path, sound.getName(), sound.getStartSeconds(), sound.getPlayedSeconds(),
                                      sound.getGainDb()).isNotEmpty())
                    break;

                index = sampler.getNumSounds() - 1;
                claimed.resize ((size_t) sampler.getNumSounds(), false);
                claimed[(size_t) index] = true;
            }

            // Compare stored excerpt values: getSoundLength reports the resolved
            // file length, while zero in the state means the whole file.
            int soundIndex = 0;
            for (auto engineSound : sampler.state)
                if (engineSound.hasType (te::IDs::SOUND) && soundIndex++ == index)
                {
                    if (std::abs ((double) engineSound[te::IDs::length] - sound.getPlayedSeconds()) > 0.000001
                         || std::abs ((double) engineSound[te::IDs::startTime] - sound.getStartSeconds()) > 0.000001)
                        sampler.setSoundExcerpt (index, sound.getStartSeconds(), sound.getPlayedSeconds());
                    break;
                }

            if (sampler.getSoundName (index) != sound.getName())
                sampler.setSoundName (index, sound.getName());

            if (sampler.getKeyNote (index) != sound.getRootNote()
                 || sampler.getMinKey (index) != sound.getMinNote()
                 || sampler.getMaxKey (index) != sound.getMaxNote())
                sampler.setSoundParams (index, sound.getRootNote(), sound.getMinNote(), sound.getMaxNote());

            if (std::abs (sampler.getSoundGainDb (index) - sound.getGainDb()) > 0.01f
                 || std::abs (sampler.getSoundPan (index) - sound.getPan()) > 0.001f)
                sampler.setSoundGains (index, sound.getGainDb(), sound.getPan());
        }

        // Whatever nothing in the model claimed is gone; high to low so the
        // indices stay valid as they are removed.
        for (int i = (int) claimed.size(); --i >= 0;)
            if (! claimed[(size_t) i])
                sampler.removeSound (i);
    }

    void ensureSamplerInstrument (te::Edit& edit, te::AudioTrack& track,
                                  const model::Generator& generator)
    {
        auto sampler = dynamic_cast<te::SamplerPlugin*> (findInstrument (track));

        if (sampler == nullptr)
        {
            removeInstruments (track);

            auto plugin = edit.getPluginCache().createNewPlugin (te::SamplerPlugin::xmlTypeName, {});
            sampler = dynamic_cast<te::SamplerPlugin*> (plugin.get());

            if (sampler == nullptr)
                return;

            track.pluginList.insertPlugin (plugin, 0, nullptr);
        }

        syncSamplerSounds (*sampler, generator);
    }

    // The SF2 player takes everything it plays from the model on every sync:
    // its font (read only when the file changes -- see SoundFontPlugin) and
    // its preset. Nothing of it lives in its own tree, so a fresh one is a
    // complete one.
    void ensureSoundFontInstrument (te::Edit& edit, te::AudioTrack& track,
                                    const model::Generator& generator)
    {
        auto player = dynamic_cast<plugins::SoundFontPlugin*> (findInstrument (track));

        if (player == nullptr)
        {
            removeInstruments (track);

            auto plugin = edit.getPluginCache().createNewPlugin (plugins::SoundFontPlugin::xmlTypeName, {});
            player = dynamic_cast<plugins::SoundFontPlugin*> (plugin.get());

            if (player == nullptr)
                return;

            track.pluginList.insertPlugin (plugin, 0, nullptr);
        }

        player->setSource (generator.getSoundFontFile(),
                           generator.getSoundFontBank(), generator.getSoundFontProgram());
    }

    // The break slicer, likewise: its loop, its cuts and whether it follows
    // the song's tempo all come from the model.
    void ensureBreakInstrument (te::Edit& edit, te::AudioTrack& track, const model::Song& song,
                                const model::Generator& generator)
    {
        auto slicer = dynamic_cast<plugins::BreakPlugin*> (findInstrument (track));

        if (slicer == nullptr)
        {
            removeInstruments (track);

            auto plugin = edit.getPluginCache().createNewPlugin (plugins::BreakPlugin::xmlTypeName, {});
            slicer = dynamic_cast<plugins::BreakPlugin*> (plugin.get());

            if (slicer == nullptr)
                return;

            track.pluginList.insertPlugin (plugin, 0, nullptr);
        }

        // Repitched to the song's opening tempo. A tempo change later in the
        // song moves where the slices start, as it moves every note, but does
        // not retune a loop already playing.
        const auto loopBeats = generator.isBreakRepitched()
                                   ? generator.getBreakBars() * song.getTimeSigAt (0.0).getBeatsPerBar()
                                   : 0.0;

        slicer->setSource (generator.getBreakFile(), generator.getBreakSlices(), loopBeats, song.getTempo());
    }

    // The singer, likewise: the voicebank is all it keeps, and the model's.
    void ensureUtauInstrument (te::Edit& edit, te::AudioTrack& track, const model::Generator& generator)
    {
        auto singer = dynamic_cast<plugins::UtauPlugin*> (findInstrument (track));

        if (singer == nullptr)
        {
            removeInstruments (track);

            auto plugin = edit.getPluginCache().createNewPlugin (plugins::UtauPlugin::xmlTypeName, {});
            singer = dynamic_cast<plugins::UtauPlugin*> (plugin.get());

            if (singer == nullptr)
                return;

            track.pluginList.insertPlugin (plugin, 0, nullptr);
        }

        singer->setVoicebank (generator.getVoicebankFolder());
        singer->setVoiceStyle (generator.getVoiceStyle());
    }

    // A drum kit's track carries a NoteMonitorPlugin in front of its sampler,
    // which is what lets the pad grid light the pads that are sounding (see
    // NoteMonitorPlugin.h). It is not an instrument, so removeInstruments
    // leaves it in place and it survives a resync -- but the sampler is
    // inserted at index 0 whenever it is (re)built, which puts it ahead of the
    // monitor, and the monitor sees nothing from behind an instrument. Hence
    // the reorder: through the track's own tree, since insertPlugin can't move
    // a plugin that is already in the list (the same route orderEffects takes).
    void ensureNoteMonitor (te::Edit& edit, te::AudioTrack& track, bool wanted)
    {
        auto monitor = sync::findNoteMonitorPlugin (track);

        if (! wanted)
        {
            if (monitor != nullptr)
                monitor->deleteFromParent();

            return;
        }

        if (monitor == nullptr)
        {
            auto plugin = edit.getPluginCache().createNewPlugin (plugins::NoteMonitorPlugin::xmlTypeName, {});
            monitor = dynamic_cast<plugins::NoteMonitorPlugin*> (plugin.get());

            if (monitor == nullptr)
                return;

            track.pluginList.insertPlugin (plugin, 0, nullptr);
        }

        if (auto instrument = findInstrument (track))
        {
            const int monitorSlot = track.state.indexOf (monitor->state);
            const int instrumentSlot = track.state.indexOf (instrument->state);

            if (instrumentSlot >= 0 && monitorSlot > instrumentSlot)
                track.state.moveChild (monitorSlot, instrumentSlot, nullptr);
        }
    }

    void ensureInstrument (te::Edit& edit, te::AudioTrack& track, const model::Song& song,
                           const model::Generator& generator)
    {
        if (generator.isAudio())
        {
            // Nothing generates on an audio track: its wave clips already are
            // the sound. Still worth clearing, so retyping a generator to
            // "audio" doesn't leave the old synth sitting in the chain.
            removeInstruments (track);
        }
        else if (generator.playsSamplerSounds())
        {
            perf::Scope p ("sync.instrument.sampler");
            ensureSamplerInstrument (edit, track, generator);
        }
        else if (generator.isSoundFont())
        {
            ensureSoundFontInstrument (edit, track, generator);
        }
        else if (generator.isUtau())
        {
            perf::Scope p ("sync.instrument.utau");
            ensureUtauInstrument (edit, track, generator);
        }
        else if (generator.isBreak())
        {
            ensureBreakInstrument (edit, track, song, generator);
        }
        else if (generator.isPlugin())
        {
            if (auto description = generator.getPluginDescription())
                ensureExternalInstrument (edit, track, generator, *description);
        }
        else
        {
            ensureInternalInstrument (edit, track, generator);
        }

        // The pad grid lights its pads from the monitor.
        ensureNoteMonitor (edit, track, generator.hasPads());
    }

    bool samplerSoundsAreLoaded (te::Edit& edit)
    {
        for (auto track : te::getAudioTracks (edit))
            if (auto sampler = track->pluginList.findFirstPluginOfType<te::SamplerPlugin>())
                for (int i = 0; i < sampler->getNumSounds(); ++i)
                    if (getSoundSource (*sampler, i).isNotEmpty()
                         && sampler->getSoundMedia (i).isEmpty())
                        return false;

        return true;
    }

    // The type the engine builds for a model effect type. The model keeps
    // tracktion's "compressor" -- it is what the menu offers and what every
    // saved song says -- but the plugin that gets built is our subclass with
    // the gain-reduction reading, which the registry only accepts under a
    // name of its own. A song saved since carries the subclass's name in its
    // stored state, which passes through unchanged.
    juce::String engineTypeFor (const juce::String& modelType)
    {
        if (modelType == te::CompressorPlugin::xmlTypeName)
            return plugins::MeteredCompressorPlugin::xmlTypeName;

        // tracktion's pitch shifter needs a time-stretcher the build no longer
        // has (see PitchShifterPlugin.h); ours reads the same saved state.
        if (modelType == plugins::PitchShifterPlugin::legacyXmlTypeName)
            return plugins::PitchShifterPlugin::xmlTypeName;

        return modelType;
    }

    // Settings a brand new insert starts from where they differ from the
    // property defaults that saved songs depend on. Through setParameter, which
    // moves the parameter and its tree together -- a bare property write moves
    // only the tree (see applyNewSynthDefaults).
    void applyInsertedEffectDefaults (te::Plugin& plugin)
    {
        if (auto distortion = dynamic_cast<plugins::DistortionPlugin*> (&plugin))
            distortion->outputDb->setParameter (plugins::DistortionPlugin::insertedOutputDb, juce::sendNotificationSync);
        else if (auto saturation = dynamic_cast<plugins::SaturationPlugin*> (&plugin))
            saturation->outputDb->setParameter (plugins::SaturationPlugin::insertedOutputDb, juce::sendNotificationSync);
    }

    te::Plugin::Ptr createEffectPlugin (te::Edit& edit, const model::Effect& effect)
    {
        te::Plugin::Ptr plugin;

        if (effect.isExternal())
        {
            if (auto description = effect.getPluginDescription())
                plugin = edit.getPluginCache().createNewPlugin (
                    te::ExternalPlugin::create (edit.engine, *description));
        }
        else if (auto stored = effect.getInternalState(); stored.isValid())
        {
            // Rebuild it from the state we saved, so its parameters come back.
            auto copy = stored.createCopy();
            copy.removeProperty (te::IDs::id, nullptr);   // see captureInternalState
            copy.setProperty (te::IDs::type, engineTypeFor (copy[te::IDs::type].toString()), nullptr);
            plugin = edit.getPluginCache().createNewPlugin (copy);
        }
        else
        {
            plugin = edit.getPluginCache().createNewPlugin (engineTypeFor (effect.getType()), {});

            if (plugin != nullptr)
                applyInsertedEffectDefaults (*plugin);
        }

        if (plugin != nullptr)
        {
            plugin->state.setProperty (effectIdProperty, effect.getId(), nullptr);

            if (auto external = dynamic_cast<te::ExternalPlugin*> (plugin.get()))
                restorePluginState (*external, effect.getPluginState());
        }

        return plugin;
    }

    // Puts the effect plugins into the model's order. insertPlugin can't move a
    // plugin that is already in the list, and deleting and re-adding one would
    // close its editor window, so the plugins' own ValueTrees are reordered
    // instead -- which also means the live plugin objects, and everything the
    // user has tweaked on them, are left alone.
    //
    // Only this chain's plugins are moved, and only among the places they
    // already hold: the master's list carries the mastering chain's plugins
    // too, behind the master's own, and ordering one chain must not drag the
    // other's into it.
    void orderEffects (juce::ValueTree ownerState, const std::vector<model::Effect>& effects)
    {
        auto trackState = ownerState;

        juce::StringArray chainIds;

        for (const auto& effect : effects)
            chainIds.add (effect.getId());

        for (size_t position = 0; position < effects.size(); ++position)
        {
            // Recomputed each time: a move shifts everything between.
            juce::Array<int> effectSlots;
            juce::Array<juce::ValueTree> effectTrees;

            for (int i = 0; i < trackState.getNumChildren(); ++i)
            {
                auto child = trackState.getChild (i);

                if (chainIds.contains (child.getProperty (effectIdProperty).toString()))
                {
                    effectSlots.add (i);
                    effectTrees.add (child);
                }
            }

            if ((int) position >= effectSlots.size())
                break;

            const auto wantedId = effects[position].getId();
            int found = -1;

            for (int i = (int) position; i < effectTrees.size(); ++i)
                if (effectTrees[i].getProperty (effectIdProperty).toString() == wantedId)
                    found = i;

            if (found < 0 || found == (int) position)
                continue;

            trackState.moveChild (effectSlots[found], effectSlots[(int) position], nullptr);
        }
    }

    // Reconciles one chain against what the model says should be in it. Every
    // kind of chain -- a generator's, a return's, the master's -- comes in as
    // an EffectChainSite, so none of them can be forgotten by being spelled
    // out separately (see EffectChains.h).
    //
    // keepAlso names effects that are in the same plugin list but belong to
    // another chain -- the mastering chain's, seen from the master's -- and
    // so are not this chain's to delete.
    void syncEffectChain (te::Edit& edit, const sync::EffectChainSite& site,
                          const std::vector<model::Effect>& keepAlso = {})
    {
        auto& plugins = *site.plugins;
        const auto& effects = site.effects;
        const auto& ownerState = site.ownerState;
        const auto insertAt = site.insertAt;

        auto stillWanted = [&effects, &keepAlso] (const juce::String& id)
        {
            for (const auto* list : { &effects, &keepAlso })
                for (const auto& effect : *list)
                    if (effect.getId() == id)
                        return true;

            return false;
        };

        // Copy: deleting mutates the list we would be walking.
        for (auto plugin : te::Plugin::Array (plugins.getPlugins()))
            if (isEffect (*plugin) && ! stillWanted (getEffectId (*plugin)))
                plugin->deleteFromParent();

        for (const auto& effect : effects)
        {
            if (findEffectPlugin (plugins, effect.getId()) != nullptr)
                continue;

            if (auto plugin = createEffectPlugin (edit, effect))
                plugins.insertPlugin (plugin, insertAt, nullptr);
        }

        orderEffects (ownerState, effects);

        // A chain that is not heard keeps its plugins, bypassed: out of the
        // graph, but with every knob where the user left it.
        for (const auto& effect : effects)
            if (auto plugin = findEffectPlugin (plugins, effect.getId()))
                if (plugin->isEnabled() != (effect.isEnabled() && site.active))
                    plugin->setEnabled (effect.isEnabled() && site.active);
    }

    void syncEffects (te::Edit& edit, te::AudioTrack& track, const model::Generator& generator)
    {
        syncEffectChain (edit, sync::generatorChainSite (generator, track));
    }

    void syncMasterBus (const model::Song& song, te::Edit& edit)
    {
        const auto master = song.getMasterBus();

        // One plugin list, two chains: the master's effects at its head, the
        // mastering chain's behind them. Each leaves the other's plugins
        // alone. (The Edit's master volume is not in the list; tracktion
        // always applies it last, after both.)
        const auto masterSite = sync::masterChainSite (master, edit);
        const auto masteringSite = sync::masteringChainSite (song.getMasteringChain(), edit);

        syncEffectChain (edit, masterSite, masteringSite.effects);
        syncEffectChain (edit, masteringSite, masterSite.effects);

        if (auto volume = edit.getMasterVolumePlugin())
            if (std::abs (volume->getVolumeDb() - master.getVolumeDb()) > 0.01f)
                volume->setVolumeDb (master.getVolumeDb());
    }

    // Stamped onto the wave clip built for a model AUDIOCLIP, the way an
    // effect plugin is stamped with its Effect's id: it is what lets a resync
    // recognise a placement it has already built and leave it -- and the audio
    // tracktion has read off disk for it -- alone.
    const juce::Identifier audioClipIdProperty ("carveAudioClipId");
    const juce::Identifier midiClipIdProperty ("carvePlaylistClipId");

    juce::String getPlaylistClipId (const te::Clip& clip)
    {
        return clip.state.getProperty (midiClipIdProperty).toString();
    }

    te::MidiClip* findMidiClip (te::AudioTrack& track, const juce::String& placementId)
    {
        if (placementId.isEmpty())
            return nullptr;

        for (auto clip : track.getClips())
            if (auto midi = dynamic_cast<te::MidiClip*> (clip))
                if (getPlaylistClipId (*midi) == placementId)
                    return midi;

        return nullptr;
    }

    juce::String getAudioClipId (const te::Clip& clip)
    {
        return clip.state.getProperty (audioClipIdProperty).toString();
    }

    // Where a placement sits on the timeline, in the Edit's own units. The
    // offset is measured from beat zero rather than from the clip's start:
    // both give the same duration at a constant tempo, and it can't come out
    // negative for a clip trimmed further than its own start position.
    te::ClipPosition toClipPosition (te::Edit& edit, const model::AudioClip& placement)
    {
        // The start is musical, so it moves with the tempo; the length and the
        // offset describe a span of the source file, which no tempo change can
        // stretch, so they are already the units the Edit wants.
        const auto start = edit.tempoSequence.toTime (te::BeatPosition::fromBeats (placement.getStart()));

        return { te::TimeRange (start, te::TimeDuration::fromSeconds (placement.getLengthSeconds())),
                 te::TimeDuration::fromSeconds (placement.getOffsetSeconds()) };
    }

    // Times round-trip through the tempo sequence, so compare with a tolerance
    // rather than re-setting (and re-notifying) the position on every sync.
    bool positionsMatch (const te::ClipPosition& a, const te::ClipPosition& b)
    {
        constexpr double tolerance = 1.0e-6;

        return std::abs ((a.getStart() - b.getStart()).inSeconds()) < tolerance
                && std::abs ((a.getLength() - b.getLength()).inSeconds()) < tolerance
                && std::abs ((a.getOffset() - b.getOffset()).inSeconds()) < tolerance;
    }

    // Reconciles an audio generator's track against its placements, in the
    // spirit of the effect chain: only what changed is touched. Re-inserting a
    // wave clip would throw away the file tracktion has already opened and cut
    // whatever it is playing, and a placement is re-synced every time anything
    // else in the song is edited.
    void syncAudioClips (const model::Song& song, const model::Generator& generator,
                         te::Edit& edit, te::AudioTrack& track)
    {
        std::vector<model::AudioClip> placements;

        for (const auto& clip : song.getPlaylist().getAudioClips())
            if (clip.getGeneratorId() == generator.getId() && clip.getFile().existsAsFile())
            {
                // Without an id there is nothing to match a live clip by, so
                // this one would be torn down and rebuilt on every resync --
                // worse than not playing. Song::ensureClipIds gives every
                // loaded placement one; this covers a song built in memory.
                jassert (clip.getId().isNotEmpty());

                if (clip.getId().isNotEmpty())
                    placements.push_back (clip);
            }

        // Copy: removal mutates the list we would be walking. Anything without
        // a placement goes, which also clears the MIDI clips left behind by a
        // generator that was an instrument until a moment ago.
        for (auto clip : juce::Array<te::Clip*> (track.getClips()))
        {
            const auto id = getAudioClipId (*clip);
            const auto stillWanted = id.isNotEmpty()
                                      && std::any_of (placements.begin(), placements.end(),
                                                      [&] (const model::AudioClip& p) { return p.getId() == id; });

            if (! stillWanted)
                clip->removeFromParent();
        }

        for (const auto& placement : placements)
        {
            const auto position = toClipPosition (edit, placement);
            te::WaveAudioClip* existing = nullptr;

            for (auto clip : track.getClips())
                if (getAudioClipId (*clip) == placement.getId())
                    if (auto wave = dynamic_cast<te::WaveAudioClip*> (clip))
                    {
                        existing = wave;
                        break;
                    }

            if (existing == nullptr)
            {
                // insertWaveClip reads the file to work out what it is looking
                // at, so this is the one part of a sync that touches the disk.
                auto wave = track.insertWaveClip (placement.getName(), placement.getFile(),
                                                  position, false);
                if (wave == nullptr)
                    continue;

                wave->state.setProperty (audioClipIdProperty, placement.getId(), nullptr);
                continue;
            }

            if (existing->getSourceFileReference().getFile() != placement.getFile())
                existing->getSourceFileReference().setToDirectFileReference (placement.getFile(), false);

            if (! positionsMatch (existing->getPosition(), position))
                existing->setPosition (position);

            if (existing->getName() != placement.getName())
                existing->setName (placement.getName());
        }
    }

    // Moves the generator's MIDI clips to where the playlist now puts them and
    // changes nothing else: a tempo change moves every clip but rewrites none.
    // Clips are found by placement id, the key rebuildClips stamps on them.
    // False when a placement has no clip to move -- not yet built, or pattern
    // mode, whose clips sit at beat zero regardless -- and the caller falls
    // back to a full resync.
    bool repositionPatternClips (const model::Song& song, const model::Generator& generator,
                                 te::Edit& edit, te::AudioTrack& track)
    {
        for (const auto& placement : song.getPlaylist().getClips())
        {
            if (placement.getGeneratorId() != generator.getId())
                continue;

            auto pattern = generator.findPattern (placement.getPatternId());
            if (! pattern)
                continue;

            const auto patternLength = pattern->getLengthBeats();
            const auto clipLength = placement.getLength (patternLength);

            if (patternLength <= 0.0 || clipLength <= 0.0)
                continue;

            auto clip = findMidiClip (track, placement.getId());
            if (clip == nullptr)
                return false;

            const auto startBeat = placement.getStart();
            const te::BeatRange beats (te::BeatPosition::fromBeats (startBeat),
                                       te::BeatPosition::fromBeats (startBeat + clipLength));
            const te::ClipPosition wanted { edit.tempoSequence.toTime (beats), te::TimeDuration() };

            if (! positionsMatch (clip->getPosition(), wanted))
                clip->setPosition (wanted);
        }

        return true;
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
            for (const auto& effect : generators[(size_t) i].getEffects())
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

                if (auto compressor = dynamic_cast<te::CompressorPlugin*> (plugin))
                {
                    const bool trigger = wanted.isValid();

                    if (compressor->useSidechainTrigger.get() != trigger)
                        compressor->state.setProperty (sidechainTriggerId, trigger, nullptr);
                }
            }
        }
    }

    // When a Kick Designer's notes start, as the ducker wants them: read off
    // the MIDI clips the sync has just built on its track, so that whatever
    // plays -- the playlist, a placement longer than its pattern, Pattern
    // mode's looped audition -- is what pumps, with no second copy of the
    // rules that expand a placement into notes.
    std::vector<plugins::ducker::Trigger> kickTriggers (te::Edit& edit, const juce::String& generatorId)
    {
        std::vector<plugins::ducker::Trigger> triggers;
        auto* track = sync::findGeneratorTrack (edit, generatorId);

        if (track == nullptr)
            return triggers;

        auto& tempo = edit.tempoSequence;

        for (auto* clip : track->getClips())
        {
            auto* midi = dynamic_cast<te::MidiClip*> (clip);

            if (midi == nullptr)
                continue;

            const auto start = midi->getStartBeat(), end = midi->getEndBeat();
            const auto contentStart = midi->getContentStartBeat();

            for (auto* note : midi->getSequence().getNotes())
            {
                const auto beat = contentStart + toDuration (note->getStartBeat());

                if (beat < start || beat >= end)
                    continue;

                const auto time = tempo.toTime (beat);
                triggers.push_back ({ time.inSeconds(), 1.0 / tempo.getBeatsPerSecondAt (time) });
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

    // Hands every Ducker the note times of the Kick Designer it follows, or
    // nothing (which it passes its input through on). Run after the clips
    // are built, and again after a tempo change has moved them.
    void syncDuckers (const model::Song& song, te::Edit& edit)
    {
        jassert (juce::String (plugins::DuckerPlugin::xmlTypeName) == model::Effect::duckerType);

        std::map<juce::String, std::vector<plugins::ducker::Trigger>> byKick;

        for (const auto& site : sync::getEffectChainSites (song, edit))
        {
            for (const auto& effect : site.effects)
            {
                if (! effect.isDucker())
                    continue;

                auto* ducker = dynamic_cast<plugins::DuckerPlugin*> (site.findPlugin (effect.getId()));

                if (ducker == nullptr)
                    continue;

                const auto kick = song.findDuckerTrigger (effect);

                if (! kick)
                {
                    ducker->setTriggers ({});
                    ducker->setTriggerName ({});
                    continue;
                }

                ducker->setTriggerName (kick->getName());

                auto found = byKick.find (kick->getId());

                if (found == byKick.end())
                    found = byKick.emplace (kick->getId(), kickTriggers (edit, kick->getId())).first;

                ducker->setTriggers (found->second);
            }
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

    // Copies one live effect plugin's state back into its model node --
    // external plugins as base64, internal ones as their own tree.
    // An internal plugin's state tree as the song should keep it: its own
    // properties, minus what only means something in this session.
    juce::ValueTree captureInternalState (const te::Plugin& plugin)
    {
        // sidechainSourceID is an EditItemID, unique only within this session
        // -- saved as-is it could collide with a different track's id after a
        // reload. The model's own sidechainSource property is the durable
        // form, and the sync rebuilds the live value from it.
        auto captured = plugin.state.createCopy();
        captured.removeProperty (juce::Identifier ("sidechainSourceID"), nullptr);

        // The plugin's own EditItemID likewise: handed back to an Edit that is
        // still alive (the app reuses its Edit across songs), a saved id can
        // name some other live plugin, which is the one the cache would then
        // return in place of building ours. Without it the plugin gets a
        // fresh id, which is all an id is for.
        captured.removeProperty (te::IDs::id, nullptr);

        // Curves are generated from the model's automation lanes; captured
        // as-is they would come back twice, in seconds that a tempo change
        // has already invalidated. Modifier assignments likewise: they name
        // the modifier by its session-local itemID.
        for (int i = captured.getNumChildren(); --i >= 0;)
        {
            const auto child = captured.getChild (i);

            if (child.hasType (juce::Identifier ("AUTOMATIONCURVE"))
                 || child.hasType (juce::Identifier ("MODIFIERASSIGNMENTS")))
                captured.removeChild (i, nullptr);
        }

        return captured;
    }

    // For a comparison with an earlier capture (whether the song has unsaved
    // changes): a parameter that automation or a modulator drives is written
    // into the plugin's tree by playback, which is not the user changing it,
    // and its stored value is overridden on every play anyway.
    juce::ValueTree forComparison (juce::ValueTree captured, te::Plugin& plugin)
    {
        for (auto* parameter : plugin.getAutomatableParameters())
            if (parameter->paramID.isNotEmpty()
                 && (parameter->hasAutomationPoints() || parameter->isAutomationActive()))
                captured.removeProperty (juce::Identifier (parameter->paramID), nullptr);

        return captured;
    }

    juce::ValueTree captureInternalState (te::Plugin& plugin, CaptureFor purpose)
    {
        auto captured = captureInternalState (plugin);
        return purpose == CaptureFor::comparing ? forComparison (captured, plugin) : captured;
    }

    void captureEffectState (model::Effect effect, te::Plugin& plugin, CaptureFor purpose)
    {
        if (auto external = dynamic_cast<te::ExternalPlugin*> (&plugin))
        {
            if (auto instance = external->getAudioPluginInstance())
            {
                juce::MemoryBlock block;
                instance->getStateInformation (block);
                if (! block.isEmpty())
                    effect.setPluginState (block.toBase64Encoding(), nullptr);
            }

            return;
        }

        effect.setInternalState (captureInternalState (plugin, purpose), nullptr);
    }

    // Applies the model's automation lanes to the live plugins' curves.
    //
    // Points go through AutomatableParameter::getCurve() rather than into the
    // state tree directly: the parameter binds its curve child at construction
    // and would never notice a tree appended behind its back -- the API's
    // addPoint parents the curve node and wakes the parameter's listeners.
    //
    // The model stores beats, because a curve in seconds detaches from the
    // music at the first tempo change; the conversion happens here, and again
    // whenever the tempo map changes.
    void syncAutomation (const model::Song& song, te::Edit& edit,
                         const juce::Array<te::AudioTrack*>& tracks)
    {
        struct WantedPoint { double seconds; float value, curve; };

        const auto generators = song.getSoundingGenerators();
        juce::ignoreUnused (edit);

        for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
        {
            const auto& generator = generators[(size_t) i];
            auto& track = *tracks[i];

            auto resolve = [&] (const model::AutomationLane& lane)
                -> std::pair<te::Plugin*, juce::String>
            {
                const auto target = lane.getTarget();

                if (target == model::AutomationLane::volumeTarget)
                    return { track.getVolumePlugin(), "volume" };

                if (target == model::AutomationLane::panTarget)
                    return { track.getVolumePlugin(), "pan" };

                if (target == model::AutomationLane::instrumentTarget)
                    return { findInstrument (track), lane.getParam() };

                return { findEffectPlugin (track, target), lane.getParam() };
            };

            std::map<te::AutomatableParameter*, std::vector<WantedPoint>> wanted;

            for (const auto& lane : generator.getAutomationLanes())
            {
                auto [plugin, paramId] = resolve (lane);

                if (plugin == nullptr || paramId.isEmpty())
                    continue;

                auto param = plugin->getAutomatableParameterByID (paramId);
                if (param == nullptr)
                    continue;

                auto& points = wanted[param.get()];

                for (const auto& point : lane.getPoints())
                    points.push_back ({ song.secondsFromBeats (point.getBeat()),
                                        point.getValue(), point.getCurve() });
            }

            // Every parameter automation can sit on: the fader pair, the
            // instrument's, and each insert effect's.
            std::vector<te::Plugin*> candidates;
            candidates.push_back (track.getVolumePlugin());
            candidates.push_back (findInstrument (track));

            for (auto plugin : track.pluginList.getPlugins())
                if (isEffect (*plugin))
                    candidates.push_back (plugin);

            for (auto plugin : candidates)
            {
                if (plugin == nullptr)
                    continue;

                for (auto param : plugin->getAutomatableParameters())
                {
                    const auto found = wanted.find (param);
                    const auto* points = found != wanted.end() ? &found->second : nullptr;
                    auto& curve = param->getCurve();

                    // Compare before rewriting: a curve rebuild per resync
                    // would re-trigger the parameter machinery constantly.
                    const auto matches = [&]
                    {
                        const auto count = points != nullptr ? (int) points->size() : 0;

                        if (curve.getNumPoints() != count)
                            return false;

                        for (int n = 0; n < count; ++n)
                        {
                            const auto& want = (*points)[(size_t) n];

                            if (std::abs (curve.getPointTime (n).inSeconds() - want.seconds) > 1.0e-6
                                 || std::abs (curve.getPointValue (n) - want.value) > 1.0e-6f
                                 || std::abs (curve.getPointCurve (n) - want.curve) > 1.0e-6f)
                                return false;
                        }

                        return true;
                    }();

                    if (matches)
                        continue;

                    curve.clear();

                    if (points != nullptr)
                        for (const auto& want : *points)
                            curve.addPoint (te::TimePosition::fromSeconds (want.seconds),
                                            want.value, want.curve);

                    // Curve edits arm the parameter through a 10ms timer,
                    // which never fires without a message loop -- the CLI
                    // renders long before it would. This is the synchronous
                    // version of the same update.
                    param->updateStream();
                }
            }
        }
    }

    // Applies the model's modifiers: one live LFOModifier per model MODIFIER,
    // stamped with its id like effects are, its settings mirrored one to one,
    // and its assignments reconciled through the parameter API -- assignments
    // store the modifier's session-local itemID, so they are never captured
    // and always rebuilt from the model.
    void syncModifiers (const model::Song& song,
                        const juce::Array<te::AudioTrack*>& tracks)
    {
        static const juce::Identifier modifierIdProperty ("carveModifierId");
        static const juce::Identifier lfoType ("LFO");

        const auto generators = song.getSoundingGenerators();

        for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
        {
            const auto& generator = generators[(size_t) i];
            auto& track = *tracks[i];
            auto* modifierList = track.getModifierList();

            if (modifierList == nullptr)
                continue;

            const auto modifiers = generator.getModifiers();

            auto findLive = [&] (const juce::String& id) -> te::Modifier*
            {
                for (auto m : modifierList->getModifiers())
                    if (m->state.getProperty (modifierIdProperty).toString() == id)
                        return m;

                return nullptr;
            };

            // Copy: removal mutates the list. Anything the model no longer
            // wants goes, which also drops its assignments.
            for (auto live : modifierList->getModifiers())
            {
                const auto id = live->state.getProperty (modifierIdProperty).toString();
                const auto wanted = std::any_of (modifiers.begin(), modifiers.end(),
                                                 [&id] (const model::GenModifier& m)
                                                 { return m.getId() == id; });

                if (! wanted)
                    live->remove();
            }

            for (const auto& modifier : modifiers)
            {
                if (modifier.getKind() != model::GenModifier::lfoKind)
                    continue;   // the only kind so far

                auto* live = findLive (modifier.getId());

                if (live == nullptr)
                {
                    juce::ValueTree v (lfoType);
                    v.setProperty (modifierIdProperty, modifier.getId(), nullptr);

                    if (auto inserted = modifierList->insertModifier (v, -1, nullptr))
                        live = inserted.get();
                }

                if (live == nullptr)
                    continue;

                // Mirror the settings, compare-before-set. The property names
                // are tracktion's own, so this is a straight copy.
                auto mirror = [&] (const juce::Identifier& prop, const juce::var& value)
                {
                    if (live->state.getProperty (prop) != value)
                        live->state.setProperty (prop, value, nullptr);
                };

                mirror (juce::Identifier ("rate"), modifier.getRate());
                mirror (juce::Identifier ("rateType"), modifier.getRateType());
                mirror (juce::Identifier ("depth"), modifier.getDepth());
                mirror (juce::Identifier ("wave"), modifier.getWave());
                mirror (juce::Identifier ("syncType"), modifier.getSyncType());
                mirror (juce::Identifier ("bipolar"), modifier.isBipolar());
                mirror (juce::Identifier ("phase"), modifier.getPhase());
                mirror (juce::Identifier ("offset"), modifier.getOffset());

                // The settings are exposed as AutomatableParameters attached
                // to those properties, and processing reads the parameter, not
                // the tree -- the same lesson the Distortion restore taught:
                // without this the LFO runs at its construction defaults.
                for (auto param : live->getAutomatableParameters())
                    param->updateFromAttachedValue();

                // Assignments: same target addressing as automation lanes.
                auto resolve = [&] (const model::ModifierAssign& assign)
                    -> te::AutomatableParameter::Ptr
                {
                    const auto target = assign.getTarget();
                    te::Plugin* plugin = nullptr;
                    juce::String paramId;

                    if (target == model::AutomationLane::volumeTarget)
                        { plugin = track.getVolumePlugin(); paramId = "volume"; }
                    else if (target == model::AutomationLane::panTarget)
                        { plugin = track.getVolumePlugin(); paramId = "pan"; }
                    else if (target == model::AutomationLane::instrumentTarget)
                        { plugin = findInstrument (track); paramId = assign.getParam(); }
                    else
                        { plugin = findEffectPlugin (track, target); paramId = assign.getParam(); }

                    if (plugin == nullptr || paramId.isEmpty())
                        return {};

                    return plugin->getAutomatableParameterByID (paramId);
                };

                for (const auto& assign : modifier.getAssigns())
                {
                    if (auto param = resolve (assign))
                    {
                        // addModifier answers the existing assignment if one
                        // is already there, so this is idempotent by itself.
                        if (auto assignment = param->addModifier (*live, assign.getAmount()))
                            if (std::abs (assignment->value.get() - assign.getAmount()) > 1.0e-6f)
                                assignment->value = assign.getAmount();

                        param->updateStream();
                    }
                }
            }
        }
    }

    // One MIDI note as a placement wants it, expanded for looping, transpose
    // and cut-off. The comparison against a live clip and the rewrite of one
    // both walk this list, so they can't disagree.
    struct WantedNote
    {
        int pitch;
        double startBeats, lengthBeats;
        int velocity;
    };

    std::vector<WantedNote> wantedNotesFor (const model::Pattern& pattern, double patternLength,
                                            double clipLength, int transpose)
    {
        std::vector<WantedNote> wanted;
        const auto notes = pattern.getNotes();

        // A placement can be longer than its pattern, in which case the
        // pattern repeats, and shorter, in which case it is cut off. The
        // repeat count is capped so a pattern shortened to almost nothing
        // can't spin here.
        constexpr int maxRepeats = 512;

        for (int repeat = 0; repeat < maxRepeats; ++repeat)
        {
            const auto offset = repeat * patternLength;

            if (offset >= clipLength - 1.0e-9)
                break;

            for (const auto& note : notes)
            {
                const auto noteStart = offset + note.getStart();

                if (noteStart >= clipLength - 1.0e-9)
                    continue;

                wanted.push_back ({ model::Note::clampPitch (note.getPitch() + transpose),
                                    noteStart,
                                    std::min (note.getLength(), clipLength - noteStart),
                                    note.getVelocity() });
            }
        }

        return wanted;
    }

    // A pattern's controller curves as the clip's MIDI controller events:
    // tracktion's own type numbers, 14-bit values (the pitch wheel's 8192 is
    // its rest). A straight line between two points becomes steps of
    // controllerStepBeats, fine enough that a bend glides rather than
    // climbs stairs; repeats of the pattern repeat the curve, and the clip's
    // end puts the wheel back at rest so nothing after it is left bent.
    struct WantedController
    {
        int type;
        double beat;
        int value;
    };

    constexpr double controllerStepBeats = 1.0 / 64.0;

    int controllerType (model::Pattern::Controller controller)
    {
        switch (controller)
        {
            case model::Pattern::Controller::pitchBend:     return te::MidiControllerEvent::pitchWheelType;
            case model::Pattern::Controller::singDynamics:  return 11;   // Expression
            case model::Pattern::Controller::modWheel:
            case model::Pattern::Controller::singPitch:     return 1;
        }

        return 1;
    }

    int controllerValue (model::Pattern::Controller controller, float value)
    {
        if (controller == model::Pattern::Controller::pitchBend)
            return juce::jlimit (0, 16383, 8192 + juce::roundToInt (value * 8191.0f));

        // Whole CC steps (the engine sends the top 7 bits), so what the
        // singer reads back is exactly dynamicsFromStep's.
        if (controller == model::Pattern::Controller::singDynamics)
            return model::Pattern::dynamicsToStep (value) << 7;

        return juce::jlimit (0, 16383, juce::roundToInt (value * 16383.0f));
    }

    std::vector<WantedController> wantedControllersFor (const model::Generator& generator, const model::Pattern& pattern,
                                                        double patternLength, double clipLength)
    {
        std::vector<WantedController> wanted;
        constexpr int maxRepeats = 512;

        for (auto controller : { model::Pattern::Controller::pitchBend, model::Pattern::Controller::modWheel,
                                 model::Pattern::Controller::singDynamics })
        {
            if (! generator.readsController (controller))
                continue;

            const auto points = pattern.getControllerPoints (controller);

            if (points.empty())
                continue;

            const auto type = controllerType (controller);
            const auto rest = controllerValue (controller, model::Pattern::restingValue (controller));
            int last = -1;

            auto add = [&] (double beat, float value)
            {
                const auto v = controllerValue (controller, value);

                if (v != last && beat < clipLength - 1.0e-9)
                {
                    wanted.push_back ({ type, beat, v });
                    last = v;
                }
            };

            for (int repeat = 0; repeat < maxRepeats; ++repeat)
            {
                const auto offset = repeat * patternLength;

                if (offset >= clipLength - 1.0e-9)
                    break;

                // Each repeat starts from where the curve starts, the wheel
                // at rest unless a point says otherwise at beat zero.
                add (offset, pattern.getControllerValue (controller, 0.0));

                for (size_t i = 0; i < points.size(); ++i)
                {
                    const auto& point = points[i];

                    if (point.beat >= patternLength)
                        break;

                    if (i > 0)
                    {
                        const auto& before = points[i - 1];

                        for (auto beat = before.beat + controllerStepBeats; beat < point.beat - 1.0e-9;
                             beat += controllerStepBeats)
                            add (offset + beat, pattern.getControllerValue (controller, beat));
                    }

                    add (offset + point.beat, point.value);
                }
            }

            // Back at rest just before the clip ends, inside it so it is played.
            if (last != rest)
                wanted.push_back ({ type, std::max (0.0, clipLength - controllerStepBeats / 4.0), rest });
        }

        return wanted;
    }

    bool controllersMatch (const te::MidiClip& clip, const std::vector<WantedController>& wanted)
    {
        const auto& live = clip.getSequence().getControllerEvents();

        if ((size_t) live.size() != wanted.size())
            return false;

        std::vector<bool> used (wanted.size(), false);

        for (const auto* event : live)
        {
            bool found = false;

            for (size_t i = 0; i < wanted.size() && ! found; ++i)
                if (! used[i] && wanted[i].type == event->getType() && wanted[i].value == event->getControllerValue()
                     && std::abs (wanted[i].beat - event->getBeatPosition().inBeats()) < 1.0e-6)
                    used[i] = found = true;

            if (! found)
                return false;
        }

        return true;
    }

    // A singer's clips carry no notes: a sung note starts before its beat and
    // depends on its neighbours, so each one is prepared by the singer and
    // played by a trigger placed where its sound begins (see UtauPlugin).
    // The trigger is the SysEx itself, compared byte for byte.
    struct WantedTrigger
    {
        double startBeats;
        juce::MemoryBlock data;   // the SysEx payload, without F0/F7
    };

    std::vector<WantedTrigger> wantedTriggersFor (plugins::UtauPlugin& singer, const model::Pattern& pattern,
                                                  double patternLength, double clipLength, int transpose,
                                                  double clipStartBeat, const te::TempoSequence& tempo)
    {
        std::vector<WantedTrigger> wanted;
        const auto notes = model::singing::inSingingOrder (pattern.getNotes());

        // The pitch drawn over the notes, read through for every note that
        // sounds near it (UtauPlugin::NoteContext::drawnPitch).
        const auto drawnPitch = pattern.getControllerPoints (model::Pattern::Controller::singPitch);

        auto secondsAt = [&] (double clipBeat)
        {
            return tempo.toTime (te::BeatPosition::fromBeats (clipStartBeat + clipBeat)).inSeconds();
        };

        struct Placed
        {
            double start, length;
            int pitch, velocity;
            juce::String lyric;
            plugins::UtauPlugin::Timing timing;
            int vibrato, portamentoMs;
        };

        using SingParam = model::Note::SingParam;

        // Which notes follow on from which: model::singing::linksOf, shared
        // with the phoneme band, the roll's sung line and its marking of
        // notes the voicebank cannot sing.
        constexpr int maxRepeats = 512;

        for (int repeat = 0; repeat < maxRepeats; ++repeat)
        {
            const auto offset = repeat * patternLength;

            if (offset >= clipLength - 1.0e-9)
                break;

            // Each repeat is sung on its own: its first note starts a phrase
            // whatever the last one of the repeat before did, so every repeat
            // is the same snippets and a loop costs one pattern's synthesis.
            std::vector<Placed> placed;

            for (const auto& note : notes)
            {
                const auto start = offset + note.getStart();

                if (start >= clipLength - 1.0e-9)
                    continue;

                placed.push_back ({ start, std::min (note.getLength(), clipLength - start),
                                    model::Note::clampPitch (note.getPitch() + transpose),
                                    note.getVelocity(), note.getLyric(),
                                    { note.getSingParam (SingParam::consonant), note.getSingParam (SingParam::preutter),
                                      note.getSingParam (SingParam::overlap) },
                                    note.getSingParam (SingParam::vibrato), note.getSingParam (SingParam::portamento) });
            }

            // Which note each carries on from and into: a chord's top joins
            // the line, the rest of it is sung on its own (model::singing::linksOf).
            const auto links = model::singing::linksOf (placed.size(), [&] (size_t i) { return placed[i].start; },
                                                        [&] (size_t i) { return placed[i].length; });

            // An English bank sings words a recording at a time, and where
            // each goes depends on the notes around it: placed for the whole
            // repeat at once (voice::arpasing).
            std::vector<voice::arpasing::NotePhones> phones;

            if (const auto bank = singer.getVoicebank(); bank != nullptr && bank->isArpasing())
            {
                std::vector<voice::arpasing::SungNote> sung;

                for (const auto& note : placed)
                {
                    const auto startMs = secondsAt (note.start) * 1000.0;
                    sung.push_back ({ note.lyric, startMs, secondsAt (note.start + note.length) * 1000.0 - startMs, false });
                }

                phones = model::singing::arpasingPhonesFor (sung, links);
            }

            for (size_t i = 0; i < placed.size(); ++i)
            {
                const auto& note = placed[i];
                const auto startSec = secondsAt (note.start);

                plugins::UtauPlugin::NoteContext context;
                context.lyric = note.lyric;
                context.pitch = note.pitch;
                context.velocity = note.velocity;
                context.lengthSec = secondsAt (note.start + note.length) - startSec;
                context.timing = note.timing;
                context.vibrato = note.vibrato;
                context.portamentoMs = note.portamentoMs;

                if (! phones.empty())
                {
                    if (phones[i].phones.empty())
                        continue;

                    context.phones = phones[i];
                }

                const auto& link = links[i];

                if (link.before)
                    context.pitchBefore = placed[*link.before].pitch;

                if (link.after)
                    context.pitchAfter = placed[*link.after].pitch;

                if (link.previous)
                {
                    const auto& previous = placed[*link.previous];
                    context.hasPrevious = true;
                    context.previousLyric = previous.lyric;
                    context.previousPitch = previous.pitch;
                    context.previousLengthSec = secondsAt (previous.start + previous.length) - secondsAt (previous.start);
                }

                if (link.next)
                {
                    const auto& next = placed[*link.next];
                    context.hasNext = true;
                    context.nextLyric = next.lyric;
                    context.nextPitch = next.pitch;
                    context.nextStartSec = secondsAt (next.start) - startSec;
                    context.nextTiming = next.timing;
                    context.nextPortamentoMs = next.portamentoMs;
                }

                if (! drawnPitch.empty())
                {
                    const auto patternBeatAt = [&tempo, clipStartBeat, offset] (double sec)
                    {
                        return tempo.toBeats (te::TimePosition::fromSeconds (sec)).inBeats() - clipStartBeat - offset;
                    };

                    context.drawnPitch = [&drawnPitch, patternBeatAt, startSec] (double secFromStart)
                    {
                        return (double) model::Pattern::valueOn (drawnPitch, patternBeatAt (startSec + secFromStart));
                    };

                    // What the curve is within the note's window: its ends,
                    // and every point between them.
                    const auto from = patternBeatAt (startSec - plugins::UtauPlugin::pitchLookBehindSec);
                    const auto to = patternBeatAt (startSec + plugins::UtauPlugin::pitchWindowEndSec (context));
                    std::uint64_t h = 1469598103934665603ull;
                    auto mix = [&h] (double v) { h = (h ^ (std::uint64_t) std::llround (v * 1.0e6)) * 1099511628211ull; };

                    mix (model::Pattern::valueOn (drawnPitch, from));
                    mix (model::Pattern::valueOn (drawnPitch, to));

                    // In beat order, so only the window's own points are looked at.
                    auto point = std::upper_bound (drawnPitch.begin(), drawnPitch.end(), from,
                                                   [] (double b, const model::Pattern::ControllerPoint& p) { return b < p.beat; });

                    for (; point != drawnPitch.end() && point->beat < to; ++point)
                    {
                        mix (point->beat - from);   // where it is in the window, so a moved note is a new one
                        mix (point->value);
                    }

                    context.pitchFingerprint = h;
                }

                const auto prepared = singer.prepare (context);

                if (prepared.id < 0)
                    continue;

                // Where a sound starts, in the clip's beats. A lead-in that
                // would start before the clip does starts with the clip
                // instead, that far into the note's sound.
                auto trigger = [&] (int id, double soundStartSec)
                {
                    const auto clipStartSec = secondsAt (0.0);
                    double triggerBeat = 0.0, skipSec = 0.0;

                    if (soundStartSec < clipStartSec)
                        skipSec = clipStartSec - soundStartSec;
                    else
                        triggerBeat = tempo.toBeats (te::TimePosition::fromSeconds (soundStartSec)).inBeats() - clipStartBeat;

                    const auto message = plugins::UtauPlugin::createTrigger (id, skipSec);
                    wanted.push_back ({ juce::jmax (0.0, triggerBeat),
                                        juce::MemoryBlock (message.getSysExData(), (size_t) message.getSysExDataSize()) });
                };

                trigger (prepared.id, startSec - prepared.leadSec);

                for (const auto& piece : prepared.more)
                    trigger (piece.id, startSec + piece.atSec);
            }
        }

        std::stable_sort (wanted.begin(), wanted.end(), [] (const WantedTrigger& a, const WantedTrigger& b)
        {
            return a.startBeats < b.startBeats;
        });

        return wanted;
    }

    // The modelled singer's clips, likewise triggers in place of notes, but a
    // part at a time: how a note is sung depends on its whole phrase, so the
    // singer plans each repeat of a clip's notes together (see
    // VocalModelPlugin). The part is keyed by the clip and the repeat, so the
    // same notes in the same place keep their ids, and an edit to them changes
    // what the ids sing rather than the clip.
    std::vector<WantedTrigger> wantedVocalTriggersFor (plugins::VocalModelPlugin& singer, const model::Pattern& pattern,
                                                       double patternLength, double clipLength, int transpose,
                                                       double clipStartBeat, const te::TempoSequence& tempo,
                                                       const juce::String& clipKey)
    {
        std::vector<WantedTrigger> wanted;
        const auto notes = model::singing::inSingingOrder (pattern.getNotes());

        auto secondsAt = [&] (double clipBeat)
        {
            return tempo.toTime (te::BeatPosition::fromBeats (clipStartBeat + clipBeat)).inSeconds();
        };

        const auto clipStartSec = secondsAt (0.0);
        constexpr int maxRepeats = 512;

        for (int repeat = 0; repeat < maxRepeats; ++repeat)
        {
            const auto offset = repeat * patternLength;

            if (offset >= clipLength - 1.0e-9)
                break;

            std::vector<voice::vocal::PartNote> part;

            for (const auto& note : notes)
            {
                const auto start = offset + note.getStart();

                if (start >= clipLength - 1.0e-9)
                    continue;

                voice::vocal::PartNote placed;
                placed.start = secondsAt (start);
                placed.length = secondsAt (std::min (start + note.getLength(), clipLength)) - placed.start;
                placed.midi = model::Note::clampPitch (note.getPitch() + transpose);
                placed.velocity = note.getVelocity();
                placed.lyric = note.getLyric().toStdString();
                part.push_back (placed);
            }

            const auto prepared = singer.preparePart (clipKey + "#" + juce::String (repeat), part);

            for (size_t i = 0; i < part.size() && i < prepared.size(); ++i)
            {
                if (prepared[i].id < 0)
                    continue;

                // Where its first movement is, in the clip's beats; a lead-in
                // that would start before the clip does starts with the clip
                // instead, that far into it.
                const auto soundStartSec = part[i].start - prepared[i].leadSec;
                double triggerBeat = 0.0, skipSec = 0.0;

                if (soundStartSec < clipStartSec)
                    skipSec = clipStartSec - soundStartSec;
                else
                    triggerBeat = tempo.toBeats (te::TimePosition::fromSeconds (soundStartSec)).inBeats() - clipStartBeat;

                const auto message = plugins::VocalModelPlugin::createTrigger (prepared[i].id, skipSec);
                wanted.push_back ({ juce::jmax (0.0, triggerBeat),
                                    juce::MemoryBlock (message.getSysExData(), (size_t) message.getSysExDataSize()) });
            }
        }

        std::stable_sort (wanted.begin(), wanted.end(), [] (const WantedTrigger& a, const WantedTrigger& b)
        {
            return a.startBeats < b.startBeats;
        });

        return wanted;
    }

    // A break slicer's clips: its notes, with every roll (Note::getRetrigger)
    // written out as the notes it plays, louder or softer along a crescendo
    // and higher or lower along a climb (Note::getRollStep) -- so a roll lands on the song's
    // beats at any tempo, exactly as drawn ones would -- and a trigger in
    // front of each note that plays its slice some way other than forwards,
    // or tuned up or down.
    // The trigger names the mode, the note it is for, and how long that note
    // lasts in seconds, which a tape stop and a scratch need from the start
    // and a note-on cannot say (see BreakPlugin::PlayTrigger).
    void wantedBreakContentFor (const model::Pattern& pattern, double patternLength, double clipLength,
                                int transpose, double clipStartBeat, const te::TempoSequence& tempo,
                                std::vector<WantedNote>& notes, std::vector<WantedTrigger>& triggers)
    {
        auto secondsAt = [&] (double clipBeat)
        {
            return tempo.toTime (te::BeatPosition::fromBeats (clipStartBeat + clipBeat)).inSeconds();
        };

        constexpr int maxRepeats = 512;

        // A roll at 1/64 over a long note in a long loop is a lot of notes;
        // past this the rest of the clip plays without them rather than the
        // sync grinding.
        constexpr size_t maxNotes = 20000;

        for (int repeat = 0; repeat < maxRepeats; ++repeat)
        {
            const auto offset = repeat * patternLength;

            if (offset >= clipLength - 1.0e-9)
                break;

            for (const auto& note : pattern.getNotes())
            {
                const auto noteStart = offset + note.getStart();

                if (noteStart >= clipLength - 1.0e-9)
                    continue;

                const auto noteEnd = std::min (noteStart + note.getLength(), clipLength);
                const auto pitch = model::Note::clampPitch (note.getPitch() + transpose);
                const auto mode = note.getPlayMode();
                const auto division = note.getRetrigger();
                const auto step = division > 0 ? 1.0 / division : noteEnd - noteStart;
                const auto tune = note.getTune();
                const auto climb = division > 0 ? note.getRollStep() : 0;

                // How many restarts the roll makes, for its dynamics.
                const auto count = juce::jmax (1, (int) std::ceil ((noteEnd - noteStart) / step - 1.0e-9));
                int index = 0;

                for (auto start = noteStart; start < noteEnd - 1.0e-9 && notes.size() < maxNotes; start += step, ++index)
                {
                    const auto length = std::min (step, noteEnd - start);
                    notes.push_back ({ pitch, start, length,
                                       model::Note::rollVelocity (note.getVelocity(), note.getRollDynamics(), index, count) });

                    const auto restartTune = model::Note::rollTune (tune, climb, index);

                    if (mode != model::Note::PlayMode::forward || restartTune != 0)
                    {
                        const auto ms = juce::jlimit (1, (1 << 21) - 1,
                                                      juce::roundToInt ((secondsAt (start + length) - secondsAt (start)) * 1000.0));
                        juce::MemoryBlock payload;

                        for (auto byte : { plugins::BreakPlugin::sysexId[0], plugins::BreakPlugin::sysexId[1],
                                           plugins::BreakPlugin::sysexId[2],
                                           (uint8_t) mode, (uint8_t) pitch,
                                           (uint8_t) ((ms >> 14) & 0x7f), (uint8_t) ((ms >> 7) & 0x7f),
                                           (uint8_t) (ms & 0x7f), (uint8_t) (64 + restartTune) })
                            payload.append (&byte, 1);

                        // A buzz says what it sounds and where it starts
                        // from: a ramp from a sixteenth-note roll at the
                        // tempo the note starts in, in tenths of a hertz.
                        if (mode == model::Note::PlayMode::buzz)
                        {
                            const auto target = juce::MidiMessage::getMidiNoteInHertz (note.getBuzzPitch());
                            const auto sixteenth = secondsAt (start + 0.25) - secondsAt (start);
                            const auto from = note.isBuzzRamped() && sixteenth > 0.0 ? 1.0 / sixteenth : target;
                            const auto tenths = juce::jlimit (1, (1 << 21) - 1, juce::roundToInt (from * 10.0));

                            for (auto byte : { (uint8_t) note.getBuzzPitch(),
                                               (uint8_t) ((tenths >> 14) & 0x7f), (uint8_t) ((tenths >> 7) & 0x7f),
                                               (uint8_t) (tenths & 0x7f) })
                                payload.append (&byte, 1);
                        }

                        triggers.push_back ({ start, std::move (payload) });
                    }
                }
            }
        }
    }

    // An electric bass's clips. The notes as drawn, with three adjustments
    // for how a note is reached (model::Note::getTechnique):
    //
    //   * a note slid to has its note-on brought forward by the slide's
    //     length (Note::getSlideLength), so the slide leaves the note before
    //     that early and lands on this note's own beat;
    //   * the note a hammer-on or slide leaves from is held until the next
    //     note starts -- the finger never leaves the string, and a note-off
    //     in the gap would let it go quiet just before it carries on (gaps
    //     over a beat are left alone: that far apart, it is a new phrase);
    //   * in front of every note reached some way other than plucked as
    //     usual, a trigger saying how, which note it is for and, for a slide,
    //     how long it takes in milliseconds at the tempo it starts in
    //     (see ElectricBassPlugin::sysexId).
    void wantedBassContentFor (const model::Pattern& pattern, double patternLength, double clipLength,
                               int transpose, double clipStartBeat, const te::TempoSequence& tempo,
                               std::vector<WantedNote>& notes, std::vector<WantedTrigger>& triggers)
    {
        using Technique = model::Note::Technique;

        auto secondsAt = [&] (double clipBeat)
        {
            return tempo.toTime (te::BeatPosition::fromBeats (clipStartBeat + clipBeat)).inSeconds();
        };

        struct Entry
        {
            WantedNote note;
            Technique technique;
            double slideLength;   // beats
            double slideOut;      // signed beats, 0 for none
            double drawnEnd;      // where the note ended as drawn
            bool carriedOn = false;   // a hammer or slide leaves from it
        };

        std::vector<Entry> entries;
        constexpr int maxRepeats = 512;

        for (int repeat = 0; repeat < maxRepeats; ++repeat)
        {
            const auto offset = repeat * patternLength;

            if (offset >= clipLength - 1.0e-9)
                break;

            for (const auto& note : pattern.getNotes())
            {
                const auto start = offset + note.getStart();

                if (start >= clipLength - 1.0e-9)
                    continue;

                entries.push_back ({ { model::Note::clampPitch (note.getPitch() + transpose), start,
                                       std::min (note.getLength(), clipLength - start), note.getVelocity() },
                                     note.getTechnique(), note.getSlideLength(), note.getSlideOut(),
                                     start + std::min (note.getLength(), clipLength - start) });
            }
        }

        std::sort (entries.begin(), entries.end(),
                   [] (const Entry& a, const Entry& b) { return a.note.startBeats < b.note.startBeats; });

        constexpr double maxGapBeats = 1.0;

        // Slides first: they move their notes' note-ons, which decide which
        // note is the one before which. A slide never leaves before the note
        // it leaves from has started.
        for (size_t i = 0; i < entries.size(); ++i)
        {
            auto& e = entries[i];

            if (e.technique != Technique::slide)
                continue;

            const Entry* before = nullptr;

            for (const auto& other : entries)
                if (other.note.startBeats < e.note.startBeats - 1.0e-9
                     && (before == nullptr || other.note.startBeats > before->note.startBeats))
                    before = &other;

            // Nothing to slide from, or too far back to still be ringing:
            // left where it is, so it is plucked on its beat rather than early.
            if (before == nullptr
                 || e.note.startBeats - (before->note.startBeats + before->note.lengthBeats) > maxGapBeats)
            {
                e.slideLength = 0.0;
                continue;
            }

            const auto length = std::min (e.slideLength, e.note.startBeats - before->note.startBeats - 1.0e-3);

            if (length <= 0.0)
            {
                e.slideLength = 0.0;
                continue;
            }

            e.note.startBeats -= length;
            e.note.lengthBeats += length;
            e.slideLength = length;
        }

        for (size_t i = 0; i < entries.size(); ++i)
        {
            const auto& e = entries[i];

            if (e.technique == Technique::hammer || e.technique == Technique::slide)
            {
                // Hold the note before (the one that starts last before this
                // one does) up to this one.
                Entry* before = nullptr;

                for (auto& other : entries)
                    if (other.note.startBeats < e.note.startBeats - 1.0e-9
                         && (before == nullptr || other.note.startBeats > before->note.startBeats))
                        before = &other;

                if (before != nullptr)
                {
                    if (const auto gap = e.note.startBeats - (before->note.startBeats + before->note.lengthBeats);
                        gap > 0.0 && gap <= maxGapBeats)
                        before->note.lengthBeats = e.note.startBeats - before->note.startBeats;

                    // The string carries on into this note, so it is not slid
                    // off into nothing as well.
                    if (e.note.startBeats - before->drawnEnd <= maxGapBeats)
                        before->carriedOn = true;
                }
            }
        }

        for (const auto& e : entries)
        {
            notes.push_back (e.note);

            // A slide out: a trigger part-way through the note, the slide's
            // length before it ends as drawn, saying which way and how long
            // (technique number 4, then the direction as 1 up / 0 down).
            if (std::abs (e.slideOut) > 0.0 && ! e.carriedOn)
            {
                const auto length = std::min (std::abs (e.slideOut), e.drawnEnd - e.note.startBeats);
                const auto at = e.drawnEnd - length;
                const auto ms = juce::jlimit (1, (1 << 21) - 1, juce::roundToInt ((secondsAt (e.drawnEnd) - secondsAt (at)) * 1000.0));
                juce::MemoryBlock payload;

                for (auto byte : { plugins::ElectricBassPlugin::sysexId[0], plugins::ElectricBassPlugin::sysexId[1],
                                   plugins::ElectricBassPlugin::sysexId[2], (uint8_t) 4, (uint8_t) e.note.pitch,
                                   (uint8_t) (e.slideOut > 0.0 ? 1 : 0),
                                   (uint8_t) ((ms >> 14) & 0x7f), (uint8_t) ((ms >> 7) & 0x7f), (uint8_t) (ms & 0x7f) })
                    payload.append (&byte, 1);

                if (length > 0.0)
                    triggers.push_back ({ at, std::move (payload) });
            }

            if (e.technique == Technique::automatic)
                continue;

            const auto start = e.note.startBeats;
            const auto ms = e.technique == Technique::slide && e.slideLength > 0.0
                              ? juce::jlimit (1, (1 << 21) - 1,
                                              juce::roundToInt ((secondsAt (start + e.slideLength) - secondsAt (start)) * 1000.0))
                              : 0;
            juce::MemoryBlock payload;

            for (auto byte : { plugins::ElectricBassPlugin::sysexId[0], plugins::ElectricBassPlugin::sysexId[1],
                               plugins::ElectricBassPlugin::sysexId[2], (uint8_t) e.technique, (uint8_t) e.note.pitch,
                               (uint8_t) ((ms >> 14) & 0x7f), (uint8_t) ((ms >> 7) & 0x7f), (uint8_t) (ms & 0x7f) })
                payload.append (&byte, 1);

            triggers.push_back ({ start, std::move (payload) });
        }
    }

    bool triggersMatch (const te::MidiClip& clip, const std::vector<WantedTrigger>& wanted)
    {
        const auto& live = clip.getSequence().getSysexEvents();

        if ((size_t) live.size() != wanted.size())
            return false;

        // Both sorted by beat; ties come out of the MidiList in an unspecified
        // order, so a tie is compared as a set.
        std::vector<bool> used (wanted.size(), false);

        for (const auto* event : live)
        {
            const auto message = event->getMessage();
            const juce::MemoryBlock data (message.getSysExData(), (size_t) juce::jmax (0, message.getSysExDataSize()));
            bool found = false;

            for (size_t i = 0; i < wanted.size() && ! found; ++i)
                if (! used[i] && wanted[i].data == data
                     && std::abs (wanted[i].startBeats - event->getBeatPosition().inBeats()) < 1.0e-6)
                    used[i] = found = true;

            if (! found)
                return false;
        }

        return true;
    }

    // Compared as sets: the MidiList keeps its notes sorted by start beat with
    // an unspecified order for ties, and the wanted list is in pattern order,
    // so both sides are put into one canonical order first.
    bool sequenceMatches (const te::MidiClip& clip, std::vector<WantedNote> wanted)
    {
        const auto& liveNotes = clip.getSequence().getNotes();

        if ((size_t) liveNotes.size() != wanted.size())
            return false;

        std::vector<WantedNote> live;
        live.reserve (wanted.size());

        for (const auto* note : liveNotes)
            live.push_back ({ note->getNoteNumber(), note->getStartBeat().inBeats(),
                              note->getLengthBeats().inBeats(), note->getVelocity() });

        const auto order = [] (const WantedNote& a, const WantedNote& b)
        {
            return std::tie (a.startBeats, a.pitch, a.lengthBeats, a.velocity)
                 < std::tie (b.startBeats, b.pitch, b.lengthBeats, b.velocity);
        };
        std::sort (live.begin(), live.end(), order);
        std::sort (wanted.begin(), wanted.end(), order);

        for (size_t i = 0; i < wanted.size(); ++i)
            if (live[i].pitch != wanted[i].pitch
                 || live[i].velocity != wanted[i].velocity
                 || std::abs (live[i].startBeats - wanted[i].startBeats) > 1.0e-6
                 || std::abs (live[i].lengthBeats - wanted[i].lengthBeats) > 1.0e-6)
                return false;

        return true;
    }

    // The perf probe's name for rebuilding a track's clips, by what they
    // hold: the costly compilers get a line of their own.
    const char* clipsScopeName (sync::NoteContent content)
    {
        switch (content)
        {
            case sync::NoteContent::modelledTriggers:   return "sync.clips.vocal";
            case sync::NoteContent::voicebankTriggers:  return "sync.clips.utau";
            case sync::NoteContent::breakTriggers:      return "sync.clips.break";
            case sync::NoteContent::bassTriggers:
            case sync::NoteContent::notes:              return "sync.clips";
        }

        return "sync.clips";
    }

    // Reconciles the track's MIDI clips against the playlist instead of
    // deleting and recreating them, so the common edit (notes changing inside
    // a pattern) rewrites a clip's MidiList in place. tracktion still rebuilds
    // the playback graph for that, but the clip's node survives the rebuild
    // by id, sounding notes and all (see newClipAdded in EngineSetup.h).
    //
    // Clips are matched to placements by the placement's id, stamped on the
    // clip when it is made, the way syncAudioClips does for wave clips. So a
    // deleted placement's clip is the one that goes -- and its node with it,
    // which is how the engine knows to turn off what it was sounding -- and a
    // moved placement keeps its clip. Matched positionally, as this once was,
    // a deletion rewrote every clip after it and removed the last, and a
    // note sounding in the deleted clip rang on until its neighbour's new
    // position was reached.
    void rebuildClips (const model::Song& song, const model::Generator& generator,
                       te::Edit& edit, te::AudioTrack& track,
                       const Audition* audition, double auditionLoopBeats)
    {
        struct Desired
        {
            juce::String id, name;
            te::TimeRange time;
            std::vector<WantedNote> notes;
            std::vector<WantedTrigger> triggers;
            std::vector<WantedController> controllers;
        };

        std::vector<Desired> desired;

        using Content = sync::NoteContent;
        const auto content = sync::findNoteContent (generator.getType());

        // A singer gets triggers in place of notes (see wantedTriggersFor),
        // and is told which of its notes are still in the song once they have
        // all been asked for.
        auto* singer = content == Content::voicebankTriggers
                           ? dynamic_cast<plugins::UtauPlugin*> (findInstrument (track)) : nullptr;

        if (singer != nullptr)
            singer->beginPreparing();

        auto* vocalModel = content == Content::modelledTriggers
                               ? dynamic_cast<plugins::VocalModelPlugin*> (findInstrument (track)) : nullptr;

        if (vocalModel != nullptr)
            vocalModel->beginPreparing();

        auto contentFor = [&] (Desired& want, const model::Pattern& pattern, double patternLength,
                               double clipLength, int transpose, double clipStartBeat)
        {
            switch (content)
            {
                case Content::voicebankTriggers:
                    if (singer != nullptr)
                        want.triggers = wantedTriggersFor (*singer, pattern, patternLength, clipLength, transpose,
                                                           clipStartBeat, edit.tempoSequence);
                    break;

                case Content::modelledTriggers:
                    if (vocalModel != nullptr)
                        want.triggers = wantedVocalTriggersFor (*vocalModel, pattern, patternLength, clipLength, transpose,
                                                                clipStartBeat, edit.tempoSequence, want.id);
                    break;

                case Content::breakTriggers:
                    wantedBreakContentFor (pattern, patternLength, clipLength, transpose, clipStartBeat,
                                           edit.tempoSequence, want.notes, want.triggers);
                    break;

                case Content::bassTriggers:
                    wantedBassContentFor (pattern, patternLength, clipLength, transpose, clipStartBeat,
                                          edit.tempoSequence, want.notes, want.triggers);
                    break;

                case Content::notes:
                    want.notes = wantedNotesFor (pattern, patternLength, clipLength, transpose);
                    break;
            }

            want.controllers = wantedControllersFor (generator, pattern, patternLength, clipLength);
        };

        // Pattern mode: this generator's auditioned pattern from beat zero,
        // repeated out to the shared loop length so it keeps time with the
        // longest one -- and nothing on the track of a generator without an
        // entry. The clip id carries the generator as well as the pattern:
        // ids are matched per track, but a pattern copied to another
        // generator keeps its id, and two tracks sharing a key would be one
        // rename away from confusing each other.
        if (audition != nullptr)
        {
            if (const auto* entry = audition->findEntry (generator.getId()))
                if (auto pattern = generator.findPattern (entry->patternId))
                    if (const auto length = pattern->getLengthBeats(); length > 0.0 && auditionLoopBeats > 0.0)
                    {
                        const te::BeatRange beats (te::BeatPosition(), te::BeatPosition::fromBeats (auditionLoopBeats));
                        Desired want { "audition:" + generator.getId() + ":" + pattern->getId(),
                                       pattern->getName(),
                                       edit.tempoSequence.toTime (beats), {}, {}, {} };
                        contentFor (want, *pattern, length, auditionLoopBeats, 0, 0.0);
                        desired.push_back (std::move (want));
                    }
        }
        else for (const auto& placement : song.getPlaylist().getClips())
        {
            if (placement.getGeneratorId() != generator.getId())
                continue;

            auto pattern = generator.findPattern (placement.getPatternId());
            if (! pattern)
                continue;

            const auto patternLength = pattern->getLengthBeats();
            const auto clipLength = placement.getLength (patternLength);

            if (patternLength <= 0.0 || clipLength <= 0.0)
                continue;

            // Without an id there is nothing to match a live clip by: see the
            // same check in syncAudioClips.
            jassert (placement.getId().isNotEmpty());

            if (placement.getId().isEmpty())
                continue;

            const auto startBeat = placement.getStart();
            const te::BeatRange beats (te::BeatPosition::fromBeats (startBeat),
                                       te::BeatPosition::fromBeats (startBeat + clipLength));

            Desired want { placement.getId(), pattern->getName(), edit.tempoSequence.toTime (beats), {}, {}, {} };
            contentFor (want, *pattern, patternLength, clipLength, placement.getTranspose(), startBeat);
            desired.push_back (std::move (want));
        }

        // Copy: removal mutates the list we would be walking. Anything that is
        // not the clip of a placement still on the playlist goes.
        for (auto clip : juce::Array<te::Clip*> (track.getClips()))
        {
            const auto id = getPlaylistClipId (*clip);
            const auto stillWanted = dynamic_cast<te::MidiClip*> (clip) != nullptr
                                      && id.isNotEmpty()
                                      && std::any_of (desired.begin(), desired.end(),
                                                      [&] (const Desired& d) { return d.id == id; });

            if (! stillWanted)
                clip->removeFromParent();
        }

        for (const auto& want : desired)
        {
            auto midiClip = findMidiClip (track, want.id);

            if (midiClip == nullptr)
            {
                midiClip = track.insertMIDIClip (want.name, want.time, nullptr).get();

                if (midiClip == nullptr)
                    continue;

                midiClip->state.setProperty (midiClipIdProperty, want.id, nullptr);
            }

            if (midiClip->getName() != want.name)
                midiClip->setName (want.name);

            if (! positionsMatch (midiClip->getPosition(), { want.time, te::TimeDuration() }))
                midiClip->setPosition ({ want.time, te::TimeDuration() });

            if (! sequenceMatches (*midiClip, want.notes) || ! triggersMatch (*midiClip, want.triggers)
                 || ! controllersMatch (*midiClip, want.controllers))
            {
                auto& sequence = midiClip->getSequence();
                sequence.clear (nullptr);

                for (const auto& note : want.notes)
                    sequence.addNote (note.pitch,
                                      te::BeatPosition::fromBeats (note.startBeats),
                                      te::BeatDuration::fromBeats (note.lengthBeats),
                                      note.velocity, 0, nullptr);

                for (const auto& controller : want.controllers)
                    sequence.addControllerEvent (te::BeatPosition::fromBeats (controller.beat),
                                                 controller.type, controller.value, nullptr);

                for (const auto& trigger : want.triggers)
                    sequence.addSysExEvent (juce::MidiMessage::createSysExMessage (trigger.data.getData(),
                                                                                  (int) trigger.data.getSize()),
                                            te::BeatPosition::fromBeats (trigger.startBeats), nullptr);
            }
        }

        if (singer != nullptr)
            singer->endPreparing();

        if (vocalModel != nullptr)
            vocalModel->endPreparing();
    }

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
   #endif
}

void flushSamplerLoads (te::Edit& edit)
{
    constexpr int maxAttempts = 200;

    for (int attempt = 0; attempt < maxAttempts && ! samplerSoundsAreLoaded (edit); ++attempt)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

    waitForVoiceRenders (edit, 300000);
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
                if (dynamic_cast<te::ExternalPlugin*> (instrument) == nullptr
                     && typeName != nullptr && instrument->getPluginType() == typeName)
                    generator.setInternalState (captureInternalState (*instrument, purpose), nullptr);

            continue;
        }

        if (! generator.isPlugin())
            continue;

        if (auto external = tracks[i]->pluginList.findFirstPluginOfType<te::ExternalPlugin>())
        {
            if (auto instance = external->getAudioPluginInstance())
            {
                juce::MemoryBlock block;
                instance->getStateInformation (block);
                if (! block.isEmpty())
                    generator.setPluginState (block.toBase64Encoding(), nullptr);
            }
        }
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

    if (onSynced)
    {
        perf::Scope p ("sync.onSynced");
        onSynced();
    }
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
        // length is not. syncAudioClips already only writes what differs.
        syncAudioClips (song, generator, edit, *tracks[i]);
    }

    // Automation curves are written to the engine in seconds, so a tempo
    // change moves every point's wall-clock position.
    applyAutomationOnly();

    // As are a ducker's kick notes.
    syncDuckers (song, edit);
}

void EditSync::applySendsAndReturnsOnly()
{
    syncReturns (song, edit);

    const auto generators = song.getSoundingGenerators();
    juce::Array<te::AudioTrack*> generatorTracks;

    for (auto track : te::getAudioTracks (edit))
        if (! sync::isBusTrack (*track))
            generatorTracks.add (track);

    for (int i = 0; i < (int) generators.size() && i < generatorTracks.size(); ++i)
        syncSends (song, edit, *generatorTracks[i], generators[(size_t) i]);
}

void EditSync::applyAutomationOnly()
{
    juce::Array<te::AudioTrack*> generatorTracks;

    for (auto track : te::getAudioTracks (edit))
        if (! sync::isBusTrack (*track))
            generatorTracks.add (track);

    syncAutomation (song, edit, generatorTracks);
}

void EditSync::applyMixerStateOnly()
{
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
}

} // namespace carve::sync

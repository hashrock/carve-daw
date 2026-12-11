#include "InstrumentSync.h"

#include "base/PerfProbe.h"

#include "EngineIds.h"

namespace carve::sync::detail
{

namespace
{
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

} // namespace

void removeInstruments (te::AudioTrack& track)
{
    for (auto plugin : track.pluginList.getPlugins())
        if (sync::isInstrumentPlugin (*plugin))
            plugin->deleteFromParent();
}

te::Plugin* findInstrument (te::AudioTrack& track)  { return sync::findInstrumentPlugin (track); }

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

} // namespace carve::sync::detail

namespace carve::sync
{

SoundsLoaded countSamplerSounds (te::Edit& edit)
{
    SoundsLoaded count;

    for (auto track : te::getAudioTracks (edit))
        if (auto sampler = track->pluginList.findFirstPluginOfType<te::SamplerPlugin>())
            for (int i = 0; i < sampler->getNumSounds(); ++i)
                if (detail::getSoundSource (*sampler, i).isNotEmpty())
                {
                    ++count.total;

                    if (sampler->getSoundMedia (i).isNotEmpty())
                        ++count.loaded;
                }

    return count;
}

} // namespace carve::sync

namespace carve::sync::detail
{

bool samplerSoundsAreLoaded (te::Edit& edit)
{
    const auto count = countSamplerSounds (edit);
    return count.loaded == count.total;
}

} // namespace carve::sync::detail

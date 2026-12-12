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

    // What a brand new synth should sound like. Slate's own defaults are 4OSC's
    // (so a 4OSC patch reads the same): a sine with a tenth of a second of
    // attack -- a soft pad, which is a fine place to arrive at and the wrong
    // place to start from. A note drawn in the roll to hear whether the part
    // works should speak the instant it is played, and be bright enough to
    // hear against a drum kit. Written through the parameters, as the panel
    // would, so the values the kernel reads move with the tree; and only on
    // a synth just created, since the user's later edits go to the same place.
    void applyNewSynthDefaults (plugins::SlatePlugin& synth)
    {
        using S = kernels::slate::Slate;

        auto set = [&synth] (int index, float value)
        {
            synth.getParameter ((size_t) index).setParameter (value, juce::dontSendNotification);
        };

        set (S::oscillator (0, S::waveShape), (float) S::waveSquare);

        // The bottom of the range, not zero: both ends of the envelope, so a
        // note stops when it stops and what is heard is what was drawn.
        set (S::ampAttack, S::parameters[S::ampAttack].start);
        set (S::ampRelease, S::parameters[S::ampRelease].start);

        // A low pass wide open: switched on and out of the way, so reaching
        // for Cutoff does something rather than nothing.
        set (S::filterType, (float) S::lowPass);
        set (S::filterFreq, S::parameters[S::filterFreq].end);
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

            if (auto synth = dynamic_cast<plugins::SlatePlugin*> (plugin.get()))
                applyNewSynthDefaults (*synth);
        }

        // Modelled Voice (JP) and (EN) are one plugin, told which language
        // its lyrics are in.
        if (auto singer = dynamic_cast<plugins::VocalModelPlugin*> (plugin.get()))
            singer->setEnglish (generator.isEnglishVocalModel());

        if (plugin != nullptr)
            track.pluginList.insertPlugin (plugin, 0, nullptr);
    }

    // The sampler is told its sounds on every sync, as the SF2 player is told
    // its font: they live in the model, not in the plugin's state, and an
    // unchanged list costs nothing (setSamplerSounds compares).
    void ensureSamplerInstrument (te::Edit& edit, te::AudioTrack& track,
                                  const model::Generator& generator)
    {
        auto sampler = dynamic_cast<plugins::SamplerPlugin*> (findInstrument (track));

        if (sampler == nullptr)
        {
            removeInstruments (track);

            auto plugin = edit.getPluginCache().createNewPlugin (plugins::SamplerPlugin::xmlTypeName, {});
            sampler = dynamic_cast<plugins::SamplerPlugin*> (plugin.get());

            if (sampler == nullptr)
                return;

            track.pluginList.insertPlugin (plugin, 0, nullptr);
        }

        std::vector<plugins::SamplerSoundSpec> specs;
        for (const auto& sound : generator.getSounds())
        {
            plugins::SamplerSoundSpec spec;
            spec.file = sound.getFile();
            spec.startSeconds = sound.getStartSeconds();
            spec.playedSeconds = sound.getPlayedSeconds();
            spec.rootNote = sound.getRootNote();
            spec.minNote = sound.getMinNote();
            spec.maxNote = sound.getMaxNote();
            spec.gainDb = sound.getGainDb();
            spec.pan = sound.getPan();
            specs.push_back (spec);
        }

        plugins::setSamplerSounds (*sampler, specs);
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
    // A sampler reads its files as it is told its sounds, so every sound it
    // names has been tried by now; a file that could not be read is the
    // missing-media check's to report, not something to wait for.
    SoundsLoaded count;

    for (auto track : te::getAudioTracks (edit))
        if (auto sampler = track->pluginList.findFirstPluginOfType<plugins::SamplerPlugin>())
            for (const auto& sound : plugins::getSamplerSounds (*sampler))
                if (sound.path.isNotEmpty())
                {
                    ++count.total;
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

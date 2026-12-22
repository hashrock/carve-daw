#include "LiveSync.h"

#include <algorithm>
#include <map>
#include <string_view>

#include "ClipContent.h"
#include "InstrumentTypes.h"
#include "ModelInstances.h"
#include "SongPlugins.h"
#include "SongTempo.h"
#include "plugins/BreakPlugin.h"
#include "plugins/DuckerPlugin.h"
#include "plugins/EffectTypes.h"
#include "plugins/GabberKickPlugin.h"
#include "plugins/HostedInstance.h"
#include "plugins/LiveShared.h"
#include "plugins/NoteMonitorKernel.h"
#include "plugins/SamplerPlugin.h"
#include "plugins/SoundFontPlugin.h"
#include "plugins/SfzPlugin.h"

namespace carve::sync
{

// The model spells the Ducker's type without seeing the plugins.
static_assert (std::string_view (model::Effect::duckerType) == plugins::DuckerPlugin::xmlTypeName);

namespace
{
    using plugins::LiveShared;

    // When a Kick Designer's notes start, as the ducker wants them: from the
    // kick's clips compiled as the sync compiles them for carve-core
    // (ClipContent.h), so that whatever plays -- the playlist, a placement
    // longer than its pattern, Pattern mode's looped audition -- is what
    // pumps, with no second copy of the rules that expand a placement into
    // notes.
    std::vector<plugins::ducker::Trigger> kickTriggers (const model::Song& song, const model::Generator& kick,
                                                         const TempoSequence& tempo,
                                                         const Audition* audition, double auditionLoopBeats)
    {
        std::vector<plugins::ducker::Trigger> triggers;

        for (const auto& clip : detail::compileClips (song, kick, tempo, nullptr, nullptr, audition, auditionLoopBeats))
        {
            for (const auto& note : clip.notes)
            {
                if (note.startBeats < 0.0 || note.startBeats >= clip.lengthBeats)
                    continue;

                const auto time = tempo.toSeconds (clip.startBeat + note.startBeats);
                triggers.push_back ({ time, 1.0 / tempo.beatsPerSecondAt (time) });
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

    // A ducker follows a kick's notes, not audio (EffectTypes.cpp's row).
    bool followsKick (const model::Effect& effect)
    {
        const auto* row = plugins::findEffectDescriptor (effect.getType());
        return row != nullptr && row->sidechain == plugins::EffectSidechain::kickTrigger;
    }

    // An external plugin's instance for `key`: the one kept, if it is of
    // that plugin, or a new one restored from the song's state.
    void fillHosted (const juce::String& key, const juce::PluginDescription& description,
                     const juce::String& storedState, double sampleRate)
    {
        if (auto kept = LiveShared::findObject<plugins::HostedInstance> (key);
            kept != nullptr && kept->getDescription().createIdentifierString() == description.createIdentifierString())
            return;

        auto made = std::make_shared<plugins::HostedInstance> (description, sampleRate, 512);
        if (made->isLoaded())
            made->restoreState (storedState);
        LiveShared::addObject (key, made);
    }

    // What a rate-dependent fill was last made from, per key, so a sync that
    // changed nothing of it makes nothing again.
    struct KickMade
    {
        plugins::gabber::Patch patch;
        double rate = 0.0;
        std::uint64_t revision = 0;
    };

    struct FontMade
    {
        juce::String path;
        juce::Time stamp;
        int bank = 0, program = 0;
        double rate = 0.0;
    };

    std::map<juce::String, KickMade>& kicksMade()
    {
        static std::map<juce::String, KickMade> made;
        return made;
    }

    std::map<juce::String, FontMade>& fontsMade()
    {
        static std::map<juce::String, FontMade> made;
        return made;
    }

    // As GabberKickPlugin renders it: on a new patch, or a new rate.
    void fillKick (const juce::String& key, const juce::ValueTree& state, double sampleRate)
    {
        auto patch = plugins::GabberKickPlugin::readPatch (state);
        auto shared = LiveShared::obtain<plugins::GabberKickKernel> (key);
        auto& made = kicksMade()[key];
        const auto current = shared->kicks.get();
        if (current != nullptr && made.rate > 0.0 && patch == made.patch && juce::exactlyEqual (made.rate, sampleRate))
            return;

        made.revision = std::max (made.revision, current != nullptr ? current->revision : 0) + 1;
        made.patch = patch;
        made.rate = sampleRate;
        shared->kicks.publish (plugins::GabberKickPlugin::renderKick (patch, sampleRate, made.revision));
    }

    // The font read once per file (Font::load shares it), a preset it lacks
    // falling back to its first, and a file that is not there playing
    // nothing.
    void fillSoundFont (const juce::String& key, const model::Generator& generator, double sampleRate)
    {
        const auto file = generator.getSoundFontFile();
        const FontMade wanted { file.getFullPathName(), file.getLastModificationTime(),
                                generator.getSoundFontBank(), generator.getSoundFontProgram(), sampleRate };
        auto shared = LiveShared::obtain<plugins::soundfont::SoundFontKernel> (key);
        const auto current = shared->source.get();
        if (auto found = fontsMade().find (key); found != fontsMade().end() && current != nullptr)
        {
            const auto& m = found->second;
            if (m.path == wanted.path && m.stamp == wanted.stamp && m.bank == wanted.bank
                 && m.program == wanted.program && juce::exactlyEqual (m.rate, wanted.rate))
                return;
        }
        fontsMade()[key] = wanted;

        auto font = file == juce::File() || ! file.existsAsFile() ? nullptr : plugins::soundfont::Font::load (file);
        auto bank = wanted.bank, program = wanted.program;

        // What the editor says of it (LoadReport).
        const auto report = plugins::LoadReport::obtain (key);
        auto& error = report->error;
        error = file == juce::File()    ? juce::String()
              : ! file.existsAsFile()   ? "File not found: " + file.getFileName()
              : font == nullptr         ? "Not an SF2 file this can read: " + file.getFileName()
                                        : juce::String();

        if (font != nullptr && ! font->presets.empty()
             && std::none_of (font->presets.begin(), font->presets.end(),
                              [&] (const auto& p) { return p.bank == bank && p.program == program; }))
        {
            bank = font->presets.front().bank;
            program = font->presets.front().program;
        }

        const auto serial = (current != nullptr ? current->serial : 0) + 1;
        auto source = plugins::soundfont::makeSource (font, bank, program, sampleRate, serial);
        if (source == nullptr)
        {
            error = "Out of memory loading " + file.getFileName();
            source = plugins::soundfont::makeSource (nullptr, 0, 0, 44100.0, serial);
        }
        shared->source.publish (std::move (source));
    }
} // namespace

std::optional<std::vector<plugins::ducker::Trigger>> duckerTriggersOf (const model::Song& song, const model::Effect& effect,
                                                                       const TempoSequence& tempo, const Audition* audition)
{
    if (! followsKick (effect))
        return std::nullopt;
    const auto kick = song.findDuckerTrigger (effect);
    if (! kick)
        return std::vector<plugins::ducker::Trigger>();
    return kickTriggers (song, *kick, tempo, audition, audition != nullptr ? auditionLengthBeats (song, *audition) : 0.0);
}

void syncDuckerTriggers (const model::Song& song, const Audition* audition)
{
    const auto tempo = tempoSequenceOf (song);
    const auto loopBeats = audition != nullptr ? auditionLengthBeats (song, *audition) : 0.0;
    std::map<juce::String, std::vector<plugins::ducker::Trigger>> byKick;

    forEachEffect (song, [&] (model::Effect effect)
    {
        if (! followsKick (effect))
            return;

        auto shared = LiveShared::obtain<plugins::DuckerKernel> (LiveShared::effectKey (effect.getId()));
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
}

std::set<juce::String> fillLiveShared (const model::Song& song, const Audition* audition, double sampleRate)
{
    std::set<juce::String> keys;

    for (const auto& generator : song.getGenerators())
    {
        const auto key = LiveShared::instrumentKey (generator.getId());
        const juce::String type = findInstrumentPluginType (generator.getType());

        if (type == plugins::hostedTypeName)
        {
            if (auto description = generator.getPluginDescription())
            {
                fillHosted (key, *description, generator.getPluginState(), sampleRate);
                keys.insert (key);
            }
            continue;
        }

        // A drum kit's pads, lit by what its instrument plays (CoreRender).
        if (generator.hasPads())
        {
            const auto monitorKey = LiveShared::monitorKey (generator.getId());
            LiveShared::obtain<plugins::NoteMonitorKernel> (monitorKey);
            keys.insert (monitorKey);
        }

        // Of another type now: the instance kept from when it was one goes.
        LiveShared::removeObject<plugins::HostedInstance> (key);

        if (findNoteContent (generator.getType()) == NoteContent::breakTriggers)
        {
            // Repitched to the song's opening tempo.
            const auto loopBeats = generator.isBreakRepitched()
                                       ? generator.getBreakBars() * song.getTimeSigAt (0.0).getBeatsPerBar()
                                       : 0.0;
            // What it said, for the editor (LoadReport).
            plugins::LoadReport::obtain (key)->error
                = plugins::setBreakSource (*LiveShared::obtain<kernels::breakslicer::BreakSlicer> (key),
                                           generator.getBreakFile(), generator.getBreakSlices(), loopBeats, song.getTempo());
            keys.insert (key);
        }
        else if (type == plugins::SamplerPlugin::xmlTypeName)
        {
            plugins::setSamplerSounds (*LiveShared::obtain<kernels::sampler::Sampler> (key), samplerSoundsOf (generator));
            keys.insert (key);
        }
        else if (type == plugins::SoundFontPlugin::xmlTypeName && sampleRate > 0.0)
        {
            fillSoundFont (key, generator, sampleRate);
            keys.insert (key);
        }
        else if (type == plugins::SfzPlugin::xmlTypeName)
        {
            // What it said, for the editor (LoadReport): a file that is not
            // there, or samples it names that are not.
            plugins::LoadReport::obtain (key)->error
                = plugins::setSfzSource (*LiveShared::obtain<kernels::sfz::SfzKernel> (key), generator.getSfzFile());
            keys.insert (key);
        }
        else if (type == plugins::GabberKickPlugin::xmlTypeName && sampleRate > 0.0)
        {
            const auto state = generator.keepsPluginState() ? generator.getInternalState (type) : juce::ValueTree();
            fillKick (key, state, sampleRate);
            keys.insert (key);
        }
    }

    forEachEffect (song, [&] (model::Effect effect)
    {
        const auto key = LiveShared::effectKey (effect.getId());
        if (followsKick (effect))
            keys.insert (key);
        else if (plugins::findEffectDescriptor (effect.getType()) == nullptr)
            if (auto description = effect.getPluginDescription())
            {
                fillHosted (key, *description, effect.getPluginState(), sampleRate);
                keys.insert (key);
            }
    });

    syncDuckerTriggers (song, audition);
    return keys;
}

//==============================================================================
LiveSync::LiveSync (model::Song songToWatch)
    : song (std::move (songToWatch))
{
    song.state.addListener (this);
    fill();
}

LiveSync::~LiveSync()
{
    song.state.removeListener (this);

    // The instances outlive this (LiveShared), and the next song's sync
    // may already have taken them over.
    for (const auto& key : filled)
        if (auto hosted = plugins::LiveShared::findObject<plugins::HostedInstance> (key);
            hosted != nullptr && hosted->callbacksOwner == this)
        {
            hosted->onParametersChanged = nullptr;
            hosted->onLatencyChanged = nullptr;
            hosted->onChanged = nullptr;
            hosted->callbacksOwner = nullptr;
        }
}

void LiveSync::listenToHosted()
{
    // An external plugin changes itself (its own editor, a preset inside
    // it) without the song hearing of it: what the song keeps of it is
    // stored only on a save. Told here, so the owner can compare again.
    for (const auto& key : filled)
        if (auto hosted = plugins::LiveShared::findObject<plugins::HostedInstance> (key);
            hosted != nullptr && hosted->callbacksOwner != this)
        {
            hosted->onParametersChanged = [this] { if (onHostedPluginChanged) onHostedPluginChanged (false); };
            hosted->onChanged = [this] { if (onHostedPluginChanged) onHostedPluginChanged (false); };
            hosted->onLatencyChanged = [this] { if (onHostedPluginChanged) onHostedPluginChanged (true); };
            hosted->callbacksOwner = this;
        }
}

void LiveSync::setAudition (std::optional<Audition> next)
{
    if (next == audition)
        return;
    audition = std::move (next);
    syncDuckerTriggers (song, audition ? &*audition : nullptr);
}

void LiveSync::setSampleRate (double rate)
{
    if (juce::exactlyEqual (rate, sampleRate))
        return;
    sampleRate = rate;
    fill();
}

void LiveSync::flush()
{
    if (isUpdatePending())
    {
        cancelPendingUpdate();
        fill();
    }
}

void LiveSync::fill()
{
    cancelPendingUpdate();

    // What the windows edit: a tree in the song for every plugin of Carve's.
    // Written here, it comes back as a change: cancelled, since this fill
    // is made after it.
    storeMadeUpPluginStates (song);
    cancelPendingUpdate();

    auto keys = fillLiveShared (song, audition ? &*audition : nullptr, sampleRate);

    // What the song no longer has: its kept fills go with it.
    std::set<juce::String> gone;
    std::set_difference (filled.begin(), filled.end(), keys.begin(), keys.end(), std::inserter (gone, gone.end()));
    for (const auto& key : gone)
    {
        LiveShared::removeObject<plugins::HostedInstance> (key);
        kicksMade().erase (key);
        fontsMade().erase (key);
    }
    filled = std::move (keys);
    listenToHosted();

    if (onFilled)
        onFilled();
}

} // namespace carve::sync

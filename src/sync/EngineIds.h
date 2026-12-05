#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include "plugins/DrumSynthPlugin.h"
#include "plugins/GabberKickPlugin.h"
#include "plugins/AcousticDrumsPlugin.h"
#include "plugins/ElectricBassPlugin.h"
#include "plugins/PianoPlugin.h"
#include "plugins/WavetablePlugin.h"
#include "plugins/BassModelPlugin.h"
#include "plugins/DrumModelPlugin.h"
#include "plugins/NoteMonitorPlugin.h"
#include "plugins/SoundFontPlugin.h"
#include "plugins/BreakPlugin.h"
#include "plugins/UtauPlugin.h"
#include "plugins/VocalModelPlugin.h"
#include "model/SongModel.h"

namespace te = tracktion;

namespace carve::sync
{

// Stamped by EditSync onto the tracktion plugin it builds for a model Effect.
// It is what lets a resync reconcile the chain instead of rebuilding it, and
// it is also how anything else tells an insert effect apart from the track's
// instrument -- an insert can be an ExternalPlugin too, so "is it external?"
// is not the question.
inline const juce::Identifier effectIdProperty ("carveEffectId");

inline juce::String getEffectId (const te::Plugin& plugin)
{
    return plugin.state.getProperty (effectIdProperty).toString();
}

inline bool isEffectPlugin (const te::Plugin& plugin)  { return getEffectId (plugin).isNotEmpty(); }

// The instrument plugin each generator type is played by, as the plugin's
// type name (te::Plugin::getPluginType): what EditSync builds for the type,
// and what tells a track's instrument from the other plugins on it. The
// engine's half of the type table (model/GeneratorTypes.h); a type with no
// instrument -- an audio row, a visual sampler -- has no row here.
//
// Each row also says what EditSync writes into a pattern's MIDI clip for the
// instrument: plain notes for most, or notes plus the triggers (sysex) a
// particular plugin reads. Each kind is one compiler in EditSync
// (rebuildClips' contentFor). A switch over the kind, not a list of types,
// picks it, so a kind added here is a compile warning at every place that has
// to handle it.
enum class NoteContent
{
    notes,               // the pattern's notes as they are
    voicebankTriggers,   // UtauPlugin: a trigger per sung note, no notes
    modelledTriggers,    // VocalModelPlugin: the same, planned by the model
    breakTriggers,       // BreakPlugin: notes, and a trigger per play mode
    bassTriggers         // ElectricBassPlugin: notes, and a trigger per technique
};

struct InstrumentPlugin
{
    const char* generatorType;
    const char* pluginType;
    NoteContent content = NoteContent::notes;
};

inline const std::vector<InstrumentPlugin>& getInstrumentPlugins()
{
    using G = model::Generator;

    static const std::vector<InstrumentPlugin> table
    {
        { G::synthType,         te::FourOscPlugin::xmlTypeName },
        { G::wavetableType,     plugins::WavetablePlugin::xmlTypeName },
        { G::drumSynthType,     plugins::DrumSynthPlugin::xmlTypeName },
        { G::gabberKickType,    plugins::GabberKickPlugin::xmlTypeName },
        { G::acousticDrumsType, plugins::AcousticDrumsPlugin::xmlTypeName },
        { G::drumModelType,     plugins::DrumModelPlugin::xmlTypeName },
        { G::electricBassType,  plugins::ElectricBassPlugin::xmlTypeName,  NoteContent::bassTriggers },
        { G::pianoType,         plugins::PianoPlugin::xmlTypeName },
        { G::bassModelType,     plugins::BassModelPlugin::xmlTypeName },
        { G::vocalModelType,    plugins::VocalModelPlugin::xmlTypeName,    NoteContent::modelledTriggers },
        { G::vocalModelEnType,  plugins::VocalModelPlugin::xmlTypeName,    NoteContent::modelledTriggers },   // one plugin, told the language
        { G::samplerType,       te::SamplerPlugin::xmlTypeName },
        { G::drumKitType,       te::SamplerPlugin::xmlTypeName },
        { G::soundFontType,     plugins::SoundFontPlugin::xmlTypeName },
        { G::utauType,          plugins::UtauPlugin::xmlTypeName,          NoteContent::voicebankTriggers },
        { G::breakType,         plugins::BreakPlugin::xmlTypeName,         NoteContent::breakTriggers },
        { G::pluginType,        te::ExternalPlugin::xmlTypeName },
    };

    return table;
}

// The plugin type `generatorType` is played by, or null for a type with no
// instrument (or one this build does not know).
inline const char* findInstrumentPluginType (const juce::String& generatorType)
{
    for (const auto& row : getInstrumentPlugins())
        if (generatorType == row.generatorType)
            return row.pluginType;

    return nullptr;
}

// What rebuildClips writes for `generatorType`'s instrument: plain notes for
// a type with nothing more particular in the table (or none at all).
inline NoteContent findNoteContent (const juce::String& generatorType)
{
    for (const auto& row : getInstrumentPlugins())
        if (generatorType == row.generatorType)
            return row.content;

    return NoteContent::notes;
}

// Whether a clip compiled as `content` holds times in seconds, worked out
// from the tempo when it was written -- so a tempo change has to write it
// again (a full sync), where moving the clips is enough for plain notes.
inline bool isTimedInSeconds (NoteContent content)
{
    switch (content)
    {
        // A singer's notes are synthesised (or planned, for the modelled
        // one) to their length in seconds.
        case NoteContent::voicebankTriggers:
        case NoteContent::modelledTriggers:
        // A break's triggers carry note lengths in seconds, and a repitched
        // one plays at a rate the tempo sets.
        case NoteContent::breakTriggers:
            return true;

        // A slide's trigger carries its length in milliseconds at the tempo
        // it starts in, but a tempo change has never rewritten it: it keeps
        // the old length until the next full sync.
        case NoteContent::bassTriggers:
        case NoteContent::notes:
            return false;
    }

    return false;
}

// Whether `plugin` is a track's instrument: one of the table's plugin types,
// and not an insert effect -- an insert can be an ExternalPlugin too, so the
// type alone does not say.
inline bool isInstrumentPlugin (te::Plugin& plugin)
{
    if (isEffectPlugin (plugin))
        return false;

    const auto type = plugin.getPluginType();

    for (const auto& row : getInstrumentPlugins())
        if (type == row.pluginType)
            return true;

    return false;
}

// The track's instrument: the first plugin that is one. Callers that reach
// for findFirstPluginOfType<ExternalPlugin> will pick up an external insert
// effect instead.
inline te::Plugin* findInstrumentPlugin (te::AudioTrack& track)
{
    for (auto plugin : track.pluginList.getPlugins())
        if (isInstrumentPlugin (*plugin))
            return plugin;

    return nullptr;
}

// The note monitor EditSync keeps in front of a drum kit's sampler (see
// NoteMonitorPlugin.h), or null on a track that has none. The pad grid polls
// it to light the pads.
inline plugins::NoteMonitorPlugin* findNoteMonitorPlugin (te::AudioTrack& track)
{
    return track.pluginList.findFirstPluginOfType<plugins::NoteMonitorPlugin>();
}

// Stamped onto a return bus's track so track management can tell it from a
// generator track. Matching by stamp rather than by position is what lets the
// generator sync paths never touch a return track: an index shift must never
// point the generator machinery at a track full of shared reverb.
inline const juce::Identifier returnIdProperty ("carveReturnId");

inline juce::String getReturnTrackId (const te::Track& track)
{
    return track.state.getProperty (returnIdProperty).toString();
}

inline bool isReturnTrack (const te::Track& track)  { return getReturnTrackId (track).isNotEmpty(); }

// Stamped onto a group bus's track, for the same reason a return's is: the
// generator sync walks tracks by position and must never be handed one of
// these.
inline const juce::Identifier groupIdProperty ("carveGroupId");

inline juce::String getGroupTrackId (const te::Track& track)
{
    return track.state.getProperty (groupIdProperty).toString();
}

inline bool isGroupTrack (const te::Track& track)  { return getGroupTrackId (track).isNotEmpty(); }

// Stamped onto a generator's track: which generator it is. The instrument on
// it is live, and its knobs reach the song only when they are captured, so a
// track must stay with its generator when one before it is removed or a copy
// is put in ahead of it -- matched by position, the track would be handed on
// to the next generator, sound and all.
inline const juce::Identifier generatorIdProperty ("carveGeneratorId");

inline juce::String getGeneratorTrackId (const te::Track& track)
{
    return track.state.getProperty (generatorIdProperty).toString();
}

// A generator's track, by the stamp EditSync puts on it, or null: for a
// generator with no track (a visual sampler), or before the first sync.
// Anything outside the sync that wants a generator's track asks this rather
// than counting tracks.
inline te::AudioTrack* findGeneratorTrack (te::Edit& edit, const juce::String& generatorId)
{
    if (generatorId.isEmpty())
        return nullptr;

    for (auto track : te::getAudioTracks (edit))
        if (getGeneratorTrackId (*track) == generatorId)
            return track;

    return nullptr;
}

// A track that belongs to a bus rather than to a generator -- a group or a
// return. Everything that walks generator tracks by position skips these, and
// everything that renders one track's worth of audio has to keep them.
inline bool isBusTrack (const te::Track& track)  { return isReturnTrack (track) || isGroupTrack (track); }

} // namespace carve::sync

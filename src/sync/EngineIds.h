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

// The track's instrument: the first plugin that isn't one of our insert
// effects. Callers that reach for findFirstPluginOfType<ExternalPlugin> will
// pick up an external insert effect instead.
inline te::Plugin* findInstrumentPlugin (te::AudioTrack& track)
{
    for (auto plugin : track.pluginList.getPlugins())
        if (! isEffectPlugin (*plugin)
             && (dynamic_cast<te::FourOscPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::DrumSynthPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::GabberKickPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::AcousticDrumsPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::ElectricBassPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::PianoPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::WavetablePlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::BassModelPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::DrumModelPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::SoundFontPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::UtauPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::VocalModelPlugin*> (plugin) != nullptr
                  || dynamic_cast<plugins::BreakPlugin*> (plugin) != nullptr
                  || dynamic_cast<te::SamplerPlugin*> (plugin) != nullptr
                  || dynamic_cast<te::ExternalPlugin*> (plugin) != nullptr))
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

// A track that belongs to a bus rather than to a generator -- a group or a
// return. Everything that walks generator tracks by position skips these, and
// everything that renders one track's worth of audio has to keep them.
inline bool isBusTrack (const te::Track& track)  { return isReturnTrack (track) || isGroupTrack (track); }

} // namespace carve::sync

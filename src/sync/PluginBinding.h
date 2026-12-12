#pragma once

#include <set>

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"

namespace te = tracktion;

// The song model as the one store of Carve plugins' settings: each of
// Carve's plugins in the Edit (plugins::ModelBound) is pointed at its PLUGIN
// tree in the song -- the instrument's under its generator, an effect's under
// the effect -- so the windows, presets and characters write the song, through
// the song's UndoManager, and the plugin follows the song.
namespace carve::sync
{

// Points every Carve plugin the Edit has for this song at its model tree,
// writing a tree for one the song has none for yet (a plugin just made from
// its defaults): on the end of the generator or the effect, without the undo
// manager, as the capture before a save always has. Then copies into each
// plugin whatever of its tree it does not hold yet. After every full sync.
// Returns the model id of every plugin the song plays (LiveShared's keys),
// external ones and Carve's alike: what the sync keeps shared for it.
std::set<juce::String> bindPluginStates (const model::Song&, te::Edit&, juce::UndoManager*);

// Of bindPluginStates, only the trees it writes for plugins the song has none
// for (or one stored before a migration): what carve-core reads a plugin from
// (ModelInstances), for a song no EditSync has bound -- the console renderer's,
// an analysis's. Binds nothing.
void storeMissingPluginStates (const model::Song&, te::Edit&);

// Copies a change to one model PLUGIN tree into the Carve plugin bound to it,
// if there is one: what a change to that tree (a knob, a preset, an undo)
// needs to be heard. One property, or (null) the tree's children. False if
// no live plugin is bound to the tree.
bool applyModelPluginState (te::Edit&, const juce::ValueTree& modelPluginState,
                            const juce::Identifier* property);

// The PLUGIN tree a model tree lies in (itself, or the nearest ancestor), if
// it is a plugin's stored state; invalid otherwise.
juce::ValueTree findEnclosingPluginState (const juce::ValueTree&);

} // namespace carve::sync

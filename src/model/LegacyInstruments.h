#pragma once

#include <juce_data_structures/juce_data_structures.h>

namespace carve::model
{

// Moves what a song keeps for an instrument Carve no longer has onto the one
// that replaced it. Called by Song::fromXml, so every load path gets it; not
// undoable, like the other passes there.
//
// tracktion's 4OSC (PLUGIN type "4osc") became Slate ("carveSlate"), which
// reads 4OSC's properties as they are. The one thing it reads differently is
// where LFO 1 goes: 4OSC routed it through a MODMATRIX child, Slate keeps it
// as lfoDestination1. The rest of the matrix (LFO 2, the modulation
// envelopes) has nothing to go to and is dropped, as are 4OSC's built-in
// effects, which Slate's panel never showed.
//
// Modelled Drums (generator type "drum-model", removed 2026-12-12) became
// Acoustic Drums. Both play General MIDI's kit layout, so the notes stay,
// but for the one Acoustic Drums plays as something else: Modelled Drums'
// choked crash (52) is Acoustic Drums' half-open hat, and goes to the crash
// (49). Its kit settings have nothing to go to: the kit starts from Acoustic
// Drums' defaults.
void upgradeLegacyInstruments (juce::ValueTree song);

// The same for one PLUGIN element: a 4OSC patch as a Slate one. Anything
// else comes back as it was. For a preset saved from 4OSC as much as a song.
juce::ValueTree upgradeLegacyInstrumentState (const juce::ValueTree& plugin);

} // namespace carve::model

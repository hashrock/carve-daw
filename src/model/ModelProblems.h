#pragma once

#include <vector>

#include <juce_core/juce_core.h>

#include "SongModel.h"

namespace carve::model
{

// What has to be true of a song however it was reached: the model's half of
// sync::findSyncProblems, which asks the same of the Edit built from it.
//
// Every rule here is one the model keeps on every edit and on every load,
// and one some reader of the song relies on without checking -- a clip's
// pattern looked up by id and used, a send's bus found by number, the one
// INSTRUMENT a generator's type reads. Each comes back as a sentence saying
// which node broke which rule, so a property test that finds one prints
// something to go on. An empty list is a song every reader can trust.
//
// What is not here: a value a getter clamps or sorts on the way out (a
// note's tune, a slice list in file order), which a reader cannot be misled
// by; and the rules that need the engine to state (which plugin type a
// generator's INSTRUMENT is for), which are findSyncProblems' and
// dropStaleInstrumentStates'.
//
// The property tests assert it after every step of every sequence and after
// every load, and a Debug build of the app after every sync (EditSync), where
// it costs one walk of the tree on top of the sync it rides on.
std::vector<juce::String> findModelProblems (const Song&);

} // namespace carve::model

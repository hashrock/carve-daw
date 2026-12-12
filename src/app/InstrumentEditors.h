#pragma once

#include <memory>

#include <juce_data_structures/juce_data_structures.h>

#include "InstrumentEditor.h"

namespace carve::model { class Generator; }

namespace carve::app
{

class EditorHost;

// The built-in editor for the generator's instrument, with its gestures
// wired to `host`, or null for an instrument with none of its own (a hosted
// plugin, a sampler).
//
// Picked by the instrument's plugin type, which the engine's table gives for
// the generator's type (sync/EngineIds.h). The editor edits the instrument
// by the generator's model id and its tree in the song, through `undoManager`
// (plugins/PluginTarget.h): nothing of the engine's. generator is also what
// the editor shows of the model on the way up; after that the Inst tab keeps
// it current through InstrumentEditor::refreshFromModel.
//
// A new built-in instrument's editor is a row in the table in
// InstrumentEditors.cpp; the Inst tab needs nothing else.
std::unique_ptr<InstrumentEditor> createInstrumentEditor (const model::Generator& generator,
                                                          juce::UndoManager* undoManager,
                                                          EditorHost& host);

// The PLUGIN type the editor createInstrumentEditor makes is for, or "" for a
// generator it makes none for: what tells one editor's plugin from another's.
juce::String getInstrumentEditorType (const model::Generator& generator);

} // namespace carve::app

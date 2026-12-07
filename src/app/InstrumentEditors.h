#pragma once

#include <memory>

#include <tracktion_engine/tracktion_engine.h>

#include "InstrumentEditor.h"

namespace te = tracktion;

namespace carve::model { class Generator; }

namespace carve::app
{

class EditorHost;

// The built-in editor for `instrument`, with its gestures wired to `host`,
// or null for an instrument with none of its own (a hosted plugin).
//
// Picked by the plugin rather than by the generator's type because the
// editor is built on the plugin; which plugin a type gets is the engine's
// table (sync/EngineIds.h). generator is what the editor shows of the model
// on the way up, null if there is none; after that the Inst tab keeps it
// current through InstrumentEditor::refreshFromModel.
//
// A new built-in instrument's editor is a row in the table in
// InstrumentEditors.cpp; the Inst tab needs nothing else.
std::unique_ptr<InstrumentEditor> createInstrumentEditor (te::Plugin& instrument,
                                                          const model::Generator* generator,
                                                          EditorHost& host);

} // namespace carve::app

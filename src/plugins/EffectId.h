#pragma once

#include <juce_data_structures/juce_data_structures.h>

namespace carve::plugins
{

// Stamped by EditSync onto the tracktion plugin it builds for a model Effect.
// It is what lets a resync reconcile the chain instead of rebuilding it, and
// it is also how anything else tells an insert effect apart from the track's
// instrument -- an insert can be an ExternalPlugin too, so "is it external?"
// is not the question. It lives here rather than with EditSync because it is
// a property of the plugin's own state tree, which the plugins layer (the
// presets) has to recognise without depending on the sync.
inline const juce::Identifier effectIdProperty ("carveEffectId");

} // namespace carve::plugins

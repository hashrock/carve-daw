#pragma once

#include <juce_data_structures/juce_data_structures.h>

namespace carve::plugins
{

// The model Effect's id, as songs from before carve-core stamped it on the
// plugin's own state tree. It tells an insert effect apart from the track's
// instrument -- an insert can be a hosted plugin too, so "is it external?" is
// not the question. It lives here because it is a property of the plugin's
// own state tree, which the plugins layer (the presets) has to recognise
// without depending on the sync.
inline const juce::Identifier effectIdProperty ("carveEffectId");

} // namespace carve::plugins

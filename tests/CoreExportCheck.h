#pragma once

#include <juce_core/juce_core.h>

namespace carve::test
{

// Exports and bounces rendered by carve-core (app::RenderJob with
// sync::CoreExport) against tracktion Renderer's last render of the same, as
// kept (CoreReferences.h), through
// the app's own path: the parameters ExportComponent and TrackBouncer set,
// startRenderFile and finishRenderFile into a float WAV. Per song: the whole
// mix with the master's plugins (and that it is renderWithCore's render,
// sample for sample), a range from the middle of the song, and every
// generator's stem (its track and the returns, no master). `song`: a
// .carve file, or none for the sample songs. Returns the number of failed
// checks. Only in a build with carve-core. Run by carve-render
// --check-core-export.
int runCoreExportCheck (const juce::File& song);

}

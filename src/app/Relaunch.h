#pragma once

#include <juce_core/juce_core.h>   // JUCE_MAC

namespace carve::app
{

// Starts a fresh copy of this app, for a change that only takes effect at
// launch (the language: see LanguageSettings.h). Called at the very end of
// shutdown, once the engine and every window are gone and their settings
// files are written, so the new copy reads what this one left. It waits for
// the system to have started the new copy (a few seconds at most), then
// returns and this process exits as it would have anyway.
//
// The Mac only: an iPad app cannot reopen itself, and the settings say so
// instead of offering the button.
#if JUCE_MAC
void launchNewInstance();
#endif

} // namespace carve::app

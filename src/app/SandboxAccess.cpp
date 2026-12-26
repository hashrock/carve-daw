#include "SandboxAccess.h"

#if JUCE_ANDROID
 #include "AndroidApp.h"
#endif

// Everywhere but macOS there is no App Sandbox to keep access across; the
// real thing is SandboxAccess.mm.

namespace carve::sandbox
{

bool isSandboxed()                        { return false; }
void restoreAccess (const juce::File&)    {}
void rememberAccess (const juce::File&)   {}

bool isInsideGrantedFolder (const juce::File&)  { return false; }

juce::File claimChosen (juce::URL url)
{
   #if JUCE_ANDROID
    if (! url.isLocalFile())
        return app::androidapp::chosenFile (url);
   #endif

    return url.isLocalFile() ? url.getLocalFile() : juce::File();
}

} // namespace carve::sandbox

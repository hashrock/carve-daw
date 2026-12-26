#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// The iPhone's and iPad's own two sheets: one photo out of the Photos app,
// and a file handed on to another app (or saved to Photos). Neither is there
// on the desktop, where a file is chosen and found in the Finder. Android has
// the second; its file picker lists the photos too.
#if JUCE_IOS
inline constexpr bool hasPhotos = true, hasSharing = true;

// The photo as a temporary file, which the caller deletes, or File() when
// none was chosen. The app needs no leave to see the library for this: the
// sheet is the system's, and hands over only what is picked. Called back on
// the message thread.
void choosePhoto (juce::Component& from, std::function<void (juce::File)> onChosen);

void shareFile (juce::Component& from, const juce::File&);
#else
inline constexpr bool hasPhotos = false;
inline void choosePhoto (juce::Component&, std::function<void (juce::File)>) {}

 #if JUCE_ANDROID
inline constexpr bool hasSharing = true;
void shareFile (juce::Component& from, const juce::File&);
 #else
inline constexpr bool hasSharing = false;
inline void shareFile (juce::Component&, const juce::File&) {}
 #endif
#endif

} // namespace carve::app

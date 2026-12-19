#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// A menu's window put on a level of its own, over every other window's, as
// the Mac's menus are. On iOS JUCE gives a menu the same level as any window
// that stays on top, which is all of them but the main one (useSystemTitleBar),
// and then whichever came forward last is in front. The tap that closes one
// menu and opens another brings the window forward after the second is up --
// JUCE gives the focus back when it clears the first away -- so the mixer's
// second "+ FX" menu opened behind the mixer. Nothing to do elsewhere.
#if JUCE_IOS
void keepMenuAboveWindows (juce::Component& menu);
#else
inline void keepMenuAboveWindows (juce::Component&) {}
#endif

} // namespace carve::app

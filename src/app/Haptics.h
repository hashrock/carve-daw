#pragma once

#include <juce_core/juce_core.h>

namespace carve::app
{

// A short tap felt through the glass, where there is glass: the iPad and Android. It is
// how a long press says it has turned into something else (see LongPress.h)
// when the finger is covering whatever changed on the screen. Nothing at all
// on the desktop.
#if JUCE_IOS || JUCE_ANDROID
void hapticTap();
#else
inline void hapticTap() {}
#endif

} // namespace carve::app

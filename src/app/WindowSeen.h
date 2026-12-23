#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// Whether any of the window a component is in can be seen, for work that is
// only worth doing while it is looked at. Component::isShowing() alone says
// yes for a window of a hidden app (Cmd+H) or one on another Space on the Mac,
// and always on the iPad, where the app goes on running behind the home screen
// while it plays (BACKGROUND_AUDIO_ENABLED). The Mac is asked for its own
// answer (occlusionState), which may call a window others cover seen.
// On the iPad a window is never minimised; one under another still counts as
// seen. Nothing announces all of these, so it is asked for on a timer.
#if JUCE_MAC || JUCE_IOS
bool isWindowSeen (const juce::Component&);
#else
inline bool isWindowSeen (const juce::Component& c)  { return c.isShowing(); }
#endif

} // namespace carve::app

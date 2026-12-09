#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// A message with an OK button, shown without waiting for it.
//
// JUCE's showMessageBoxAsync is asynchronous only when it is handed a
// callback. Without one, and with JUCE_MODAL_LOOPS_PERMITTED (CMakeLists.txt),
// it runs the box in a nested loop until it is dismissed. On iOS a
// FileChooser's result arrives inside a block on the main dispatch queue, and
// a loop nested there never gets the alert's button back: OK cannot be
// tapped and the app is stuck behind it (issue #155, after a UST import). So
// every box here goes out with a callback, even one with nothing to do.
inline void showMessage (juce::MessageBoxIconType icon, const juce::String& title, const juce::String& message)
{
    juce::AlertWindow::showMessageBoxAsync (icon, title, message, {}, nullptr,
                                            juce::ModalCallbackFunction::create ([] (int) {}));
}

// The same, as the platform's own alert rather than one the look and feel draws.
inline void showNativeMessage (juce::MessageBoxIconType icon, const juce::String& title, const juce::String& message)
{
    juce::NativeMessageBox::showMessageBoxAsync (icon, title, message, nullptr,
                                                 juce::ModalCallbackFunction::create ([] (int) {}));
}

} // namespace carve::app

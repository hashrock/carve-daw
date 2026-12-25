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

// A question with three answers: 1 and 2 for the first two, 0 for the last,
// which is to do nothing. The system's own alert on iOS, which puts one under
// another what a phone is too narrow for: AlertWindow keeps them in a row, and
// cuts off the last.
inline void askWithThreeAnswers (juce::MessageBoxIconType icon, const juce::String& title, const juce::String& message,
                                 const juce::String& first, const juce::String& second, const juce::String& cancel,
                                 juce::Component* over, std::function<void (int)> onAnswer)
{
#if JUCE_IOS
    juce::NativeMessageBox::showAsync (juce::MessageBoxOptions::makeOptionsYesNoCancel (icon, title, message, first, second, cancel, over),
                                       [answer = std::move (onAnswer)] (int button) { answer (button == 0 ? 1 : button == 1 ? 2 : 0); });
#else
    juce::AlertWindow::showYesNoCancelBox (icon, title, message, first, second, cancel, over,
                                           juce::ModalCallbackFunction::create (std::move (onAnswer)));
#endif
}

} // namespace carve::app

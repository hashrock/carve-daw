#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app::appclipboard
{

// Where the editors' copy and paste keep what was copied: notes in the piano
// roll, clips in the playlist.
//
// On the desktop that is the system clipboard, so a copy survives into
// another window or another document. On iOS it is a string of our own
// instead, and the system's pasteboard is never touched: iOS answers every
// read of text another app put there -- a Mac's copy arriving by Universal
// Clipboard counts -- with an "Allow Paste" prompt, and the playlist asks
// what is on the clipboard whenever its shortcut help is rebuilt, which
// brought the prompt up in the middle of unrelated taps. Notes and clips are
// only ever pasted back into this app, so nothing is lost by keeping them in
// it.
// Android, which says so on the screen each time a clipboard is read, likewise.
#if JUCE_IOS || JUCE_ANDROID
inline juce::String& inAppText()
{
    static juce::String text;
    return text;
}

inline void copyText (const juce::String& text)  { inAppText() = text; }
inline juce::String getText()                    { return inAppText(); }
#else
inline void copyText (const juce::String& text)  { juce::SystemClipboard::copyTextToClipboard (text); }
inline juce::String getText()                    { return juce::SystemClipboard::getTextFromClipboard(); }
#endif

} // namespace carve::app::appclipboard

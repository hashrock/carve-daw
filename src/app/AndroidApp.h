#pragma once

#include <juce_core/juce_core.h>

// The app's own part of the Android build: what it does as it starts, and
// where it finds what ships in the APK.
namespace carve::app::androidapp
{

// The files that ship with the app (the factory content, the notices), out of
// the APK, where nothing that wants a juce::File can read them, into the app's
// data. Done again only for another APK. Call once, before anything looks for
// them.
void unpackShippedFiles();

// Where that puts them.
juce::File shippedFiles();

// Tells the file picker what Carve's own kinds of file may be called, and sees
// to the on-screen keyboard. Once, as the app starts.
void start();

// What a FileChooser's content:// address was fetched as, or File() for one
// that was not (FileChooser.h).
juce::File chosenFile (const juce::URL&);

// The home screen, with the app left running behind it.
void leave();

} // namespace carve::app::androidapp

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

} // namespace carve::app::androidapp

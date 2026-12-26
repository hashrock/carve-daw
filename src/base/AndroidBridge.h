#pragma once

#include <juce_core/juce_core.h>

#if JUCE_ANDROID

#include <jni.h>

// What only Java can answer on Android: the static methods of CarveSupport
// (android/app/src/main/java/com/hashrock/carve/CarveSupport.java), called by
// name from any thread.
namespace carve::android
{

// From CarveSupport itself, before the app starts: a thread that did not come
// from Java cannot find the app's classes by name.
void attach (JNIEnv*, jclass support);

// A method that takes UTF-8, or any bytes, and gives UTF-8 back. Empty if it
// threw.
juce::String callForText (const char* method, const void* bytes, size_t size);

bool callForBool (const char* method);
void call (const char* method);

// A method that takes a View, given as a window's native handle
// (juce::ComponentPeer::getNativeHandle).
void callWithView (const char* method, void* view);

} // namespace carve::android

#endif

#pragma once

// Marks where our code runs on the audio thread, for RealtimeSanitizer.
//
//   void MyPlugin::applyToBuffer (const te::PluginRenderContext& rc)
//   {
//       CARVE_REALTIME_SCOPE;
//       ...
//
// In a build with -fsanitize=realtime (./run.sh --sanitize realtime ...,
// docs/DEVELOPMENT.md) everything from there to the end of the block -- our
// own code and whatever of tracktion's or JUCE's it calls -- is real-time
// context: a malloc, a lock or a blocking system call in it is reported with
// its stack. Anywhere else the macro is nothing at all.
//
// A scope rather than [[clang::nonblocking]] on the functions: the attribute
// is part of a function's type, and tracktion's virtuals (applyToBuffer) are
// declared without it, so an override that adds it either does not match or
// drags the compile-time effect analysis through every callee. The scope
// enters and leaves the sanitizer's real-time state the same way the
// attribute's instrumentation does -- __rtsan_realtime_enter/exit, which the
// runtime exports for exactly that.
//
// CARVE_NON_REALTIME_SCOPE is the way out for a call that is known to block
// and deliberately left (each use says why); RTSan stops checking until the
// end of its block.

#if defined(__has_feature)
 #if __has_feature(realtime_sanitizer)
  #define CARVE_RTSAN 1
 #endif
#endif

#ifdef CARVE_RTSAN

extern "C" void __rtsan_realtime_enter();
extern "C" void __rtsan_realtime_exit();
extern "C" void __rtsan_disable();
extern "C" void __rtsan_enable();

namespace carve::rt
{
struct RealtimeScope
{
    RealtimeScope() noexcept { __rtsan_realtime_enter(); }
    ~RealtimeScope() noexcept { __rtsan_realtime_exit(); }
    RealtimeScope (const RealtimeScope&) = delete;
    RealtimeScope& operator= (const RealtimeScope&) = delete;
};

struct NonRealtimeScope
{
    NonRealtimeScope() noexcept { __rtsan_disable(); }
    ~NonRealtimeScope() noexcept { __rtsan_enable(); }
    NonRealtimeScope (const NonRealtimeScope&) = delete;
    NonRealtimeScope& operator= (const NonRealtimeScope&) = delete;
};
} // namespace carve::rt

 #define CARVE_REALTIME_SCOPE const ::carve::rt::RealtimeScope carveRealtimeScope_
 #define CARVE_NON_REALTIME_SCOPE const ::carve::rt::NonRealtimeScope carveNonRealtimeScope_

#else

 #define CARVE_REALTIME_SCOPE static_cast<void> (0)
 #define CARVE_NON_REALTIME_SCOPE static_cast<void> (0)

#endif

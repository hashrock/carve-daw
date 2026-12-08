#pragma once

#include <atomic>
#include <chrono>

#if defined(__APPLE__)
 #include <dispatch/dispatch.h>
#else
 #include <semaphore>
#endif

namespace carve
{

// Wakes a worker thread from the audio thread. juce::WaitableEvent will not
// do for that: its signal() locks a mutex and broadcasts a condition
// variable, and the audio thread can be made to wait on the lock.
//
// signal() is an atomic exchange and, at most once per wait, a semaphore
// post -- no lock, and a system call only when the worker is asleep. Wakes
// sent before the worker gets round to waiting fold into one, as an
// auto-reset event's do.
//
// A dispatch semaphore on Apple's systems: libc++'s timed wait on a
// std::binary_semaphore polls there, sleeping 8ms at a time, unless the
// deployment target is new enough for the native wait. std's semaphore
// elsewhere, where the standard libraries wait natively.
class RealtimeWake
{
public:
    RealtimeWake() = default;
    ~RealtimeWake()
    {
       #if defined(__APPLE__)
        dispatch_release (semaphore);
       #endif
    }

    RealtimeWake (const RealtimeWake&) = delete;
    RealtimeWake& operator= (const RealtimeWake&) = delete;

    // Any thread, the audio thread included.
    void signal() noexcept
    {
        if (pending.exchange (true))
            return;

       #if defined(__APPLE__)
        dispatch_semaphore_signal (semaphore);
       #else
        semaphore.release();
       #endif
    }

    // The worker: true when signalled, false after the timeout. Whatever was
    // signalled before this returns true is visible to the caller.
    bool wait (int milliseconds) noexcept
    {
       #if defined(__APPLE__)
        const auto woken = dispatch_semaphore_wait (semaphore,
                                                    dispatch_time (DISPATCH_TIME_NOW,
                                                                   (int64_t) milliseconds * (int64_t) NSEC_PER_MSEC)) == 0;
       #else
        const auto woken = semaphore.try_acquire_for (std::chrono::milliseconds (milliseconds));
       #endif

        if (woken)
            pending.store (false);

        return woken;
    }

private:
    std::atomic<bool> pending { false };

   #if defined(__APPLE__)
    dispatch_semaphore_t semaphore = dispatch_semaphore_create (0);
   #else
    std::binary_semaphore semaphore { 0 };
   #endif
};

} // namespace carve

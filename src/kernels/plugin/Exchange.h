#pragma once

#include <memory>
#include <utility>
#include <vector>

#include <juce_core/juce_core.h>

namespace carve::kernels
{

// One value built off the audio thread (from a plugin's ValueTree, on the
// message thread) and handed to the audio thread without it waiting or
// letting go of the last reference: the non-float state a kernel plays from.
// The pattern of Wavetable's TableExchange, for any T.
//
// publish() any time; the audio thread takes the newest with pickUp() at the
// start of a block, or keeps the one it had if a publish is under way.
template <typename T>
class Exchange
{
public:
    // Not the audio thread.
    void publish (std::shared_ptr<const T> value)
    {
        std::shared_ptr<const T> old;

        {
            const juce::SpinLock::ScopedLockType sl (lock);
            old = std::exchange (published, std::move (value));
        }

        const auto now = juce::Time::getMillisecondCounter();

        if (old != nullptr)
            retired.emplace_back (std::move (old), now);

        // Gone once nobody else -- the audio thread included -- holds one.
        std::erase_if (retired, [now] (const auto& r) { return r.first.use_count() == 1 && now - r.second > 500; });
    }

    // Not the audio thread: what was last published.
    std::shared_ptr<const T> get() const
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        return published;
    }

    // Audio thread: the newest, or what it had while a publish is under way.
    // Null until something is published.
    const T* pickUp() noexcept
    {
        {
            const juce::SpinLock::ScopedTryLockType sl (lock);

            if (sl.isLocked() && live != published)
                live = published;
        }

        return live.get();
    }

    // Audio thread, for a kernel that keeps hold of the value past the block
    // (a voice still playing an older one): the same, as the shared pointer.
    // Letting go of it there never frees it: publish() keeps every value it
    // replaced until nobody else holds one.
    const std::shared_ptr<const T>& pickUpShared() noexcept
    {
        pickUp();
        return live;
    }

private:
    mutable juce::SpinLock lock;
    std::shared_ptr<const T> published, live;
    std::vector<std::pair<std::shared_ptr<const T>, juce::uint32>> retired;
};

} // namespace carve::kernels

#pragma once

#include <vector>

#include <carve_singing.h>
#include <juce_core/juce_core.h>

// Text to and from carve-core.
namespace carve::voice::core
{

// Lives as long as the string itself stands.
inline CarveText text (const juce::String& s)  { return { s.toRawUTF8(), s.getNumBytesAsUTF8() }; }

inline juce::String string (CarveText t)  { return juce::String::fromUTF8 (t.text, (int) t.len); }

// What `write` leaves in a buffer of `capacity` bytes.
template <typename Write>
juce::String written (size_t capacity, Write&& write)
{
    std::vector<char> buffer (capacity, 0);
    write (buffer.data(), buffer.size());
    return juce::String::fromUTF8 (buffer.data());
}

} // namespace carve::voice::core

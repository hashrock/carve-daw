#pragma once

#include <juce_core/juce_core.h>

namespace carve::text
{

// Text from a file handed out in Japan -- a voicebank's oto.ini, a readme, the
// names in a zip or a drawing: Shift_JIS from Windows, or UTF-8 from newer
// tools, with nothing to say which. Valid UTF-8 is taken as UTF-8 (a BOM is
// dropped); anything else is decoded as Shift_JIS (cp932).
juce::String decode (const void* bytes, size_t size);

} // namespace carve::text

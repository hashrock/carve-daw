#include "Korean.h"

#include "CoreText.h"

namespace carve::voice::korean
{

juce::String hangulOf (const juce::String& lyric)
{
    // Three bytes a syllable: at least one of the lyric's own each, but for
    // the one that a blank lyric is.
    return core::written (juce::jmax ((size_t) 1, lyric.getNumBytesAsUTF8()) * 3 + 1,
                          [&] (char* out, size_t size) { carve_korean_hangul_of (core::text (lyric), out, size); });
}

bool isExtender (const juce::String& lyric)  { return carve_korean_is_extender (core::text (lyric)); }

bool sings (const Voicebank& bank, const juce::String& lyric, int midiNote, int colour)
{
    return carve_korean_sings (bank.getCore(), core::text (lyric), midiNote, colour);
}

} // namespace carve::voice::korean

#pragma once

#include <juce_core/juce_core.h>

namespace carve::test
{

// The video export, end to end, without a song: two seconds of a test card
// (red over blue, a white bar sweeping left to right) with a tone under it,
// written by whatever encoder this build has (src/export/VideoEncoder.h) to
// `destination` -- its extension replaced by the format's own.
//
// The picture is there to be checked from outside: the top-left pixel of
// any frame red, the bottom-left blue, says the video is the right way up
// and its colours not swapped. Run by carve-render --check-video.
//
// Then the same upright, as a short video, in 720x1280 beside it as
// "<name>-portrait"; and the same again, stopped a third of the way through,
// which has to leave no file behind.
//
// Returns 0 when the file is written, 1 when the encoder failed, and 2 when
// this machine has no encoder (the reason is printed).
int runVideoExportCheck (const juce::File& destination);

}

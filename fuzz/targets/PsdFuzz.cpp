// A character drawn in layers (.psd, .psb), as the app opens one through
// carve-core (carve-core/src/psd): the header, the colour profile, the
// records of the layers with their names, masks and groups, which of them are
// shown, and their pixels unpacked and put together.
//
// The input is the file. What it says its size is costs nothing until it is
// painted, so only a corner is, and the far one.

#include <algorithm>
#include <memory>
#include <vector>

#include <carve_psd.h>

#include "FuzzSupport.h"

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    char error[128] = {};
    const std::unique_ptr<CarvePsd, void (*) (CarvePsd*)> psd (carve_psd_open (data, size, error, sizeof (error)), carve_psd_free);

    if (psd == nullptr)
    {
        CARVE_FUZZ_CHECK (error[0] != 0);
        return 0;
    }

    const auto width = carve_psd_width (psd.get()), height = carve_psd_height (psd.get());
    const auto count = carve_psd_layers (psd.get());
    CARVE_FUZZ_CHECK (width > 0 && height > 0 && count > 0);

    for (int i = 0; i < count; ++i)
    {
        CarvePsdLayer layer;
        CARVE_FUZZ_CHECK (carve_psd_layer (psd.get(), i, &layer));
        // A group comes after what is in it, so walking up always ends.
        CARVE_FUZZ_CHECK (layer.parent == -1 || (layer.parent > i && layer.parent < count));
        CARVE_FUZZ_CHECK (layer.width >= 0 && layer.height >= 0);

        if (layer.name_is_utf8)
            CARVE_FUZZ_CHECK (juce::CharPointer_UTF8::isValidString ((const char*) layer.name, (int) layer.name_len));
    }

    // Not std::vector<bool>, which has no bools to point at.
    const auto shown = std::make_unique<bool[]> ((size_t) count);
    carve_psd_shown_at_first (psd.get(), shown.get());

    const auto w = std::min (width, 48), h = std::min (height, 80);
    std::vector<uint32_t> pixels ((size_t) (w * h));

    auto paint = [&] (int left, int top)
    {
        CARVE_FUZZ_CHECK (carve_psd_paint (psd.get(), shown.get(), left, top, w, h, pixels.data(), w));

        // Multiplied by its alpha, no colour is over it.
        for (const auto p : pixels)
            CARVE_FUZZ_CHECK (std::max ({ (p >> 16) & 0xff, (p >> 8) & 0xff, p & 0xff }) <= p >> 24);
    };

    paint (0, 0);

    for (int i = 0; i < std::min (count, 4); ++i)
    {
        carve_psd_choose (psd.get(), shown.get(), i);
        CARVE_FUZZ_CHECK (shown[(size_t) i]);
        paint (width - w, height - h);
    }

    return 0;
}

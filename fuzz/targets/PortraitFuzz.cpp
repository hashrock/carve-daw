// A singer's portrait in the zip it is handed out in (src/visual/Portrait.h):
// the characters found in it, its readmes, and each character opened -- the
// names of its parts read for mouths and eyes, YMM4's preset.ini and the
// .ini beside a picture -- and drawn. The drawings themselves are PsdFuzz's;
// here they come through the zip, with whatever its directory says of them.

#include <algorithm>
#include <fstream>

#include "FuzzSupport.h"
#include "visual/Portrait.h"

using namespace carve;

namespace
{

// One per process (libFuzzer's -jobs run several), gone when it exits.
struct ScratchFile
{
    juce::File file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("carve-fuzz-portrait-" + juce::String (juce::Time::currentTimeMillis())
                                         + "-" + juce::String (juce::Random::getSystemRandom().nextInt()) + ".zip");

    ~ScratchFile()  { file.deleteFile(); }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    if (size > 256 * 1024)
        return 0;

    static const ScratchFile scratch;

    {
        std::ofstream out (scratch.file.getFullPathName().toStdString(), std::ios::binary | std::ios::trunc);
        out.write (reinterpret_cast<const char*> (data), (std::streamsize) size);
    }

    (void) visual::findPortraitNotes (scratch.file);
    const auto sources = visual::findPortraits (scratch.file);

    for (size_t s = 0; s < std::min<size_t> (sources.size(), 4); ++s)
    {
        auto problem = visual::PortraitDrawing::Problem::none;
        const auto drawing = visual::PortraitDrawing::open (scratch.file, sources[s], problem);
        CARVE_FUZZ_CHECK ((drawing != nullptr) == (problem == visual::PortraitDrawing::Problem::none));

        if (drawing == nullptr)
            continue;

        const auto count = (int) drawing->getParts().size();
        auto look = drawing->getGuess().look;

        for (const auto part : look.mouths)
            CARVE_FUZZ_CHECK (part >= -1 && part < count);

        CARVE_FUZZ_CHECK (look.eyesOpen < count && look.eyesClosed < count);

        // A few bytes can say a canvas is forty million pixels.
        if (drawing->getSize().getWidth() > 256 || drawing->getSize().getHeight() > 256)
            continue;

        CARVE_FUZZ_CHECK (drawing->getSize().contains (drawing->getMovingArea (look)));

        for (int round = 0; round < 2; ++round)
        {
            const visual::PortraitPicture picture (*drawing, look);

            if (picture.isValid())
            {
                const auto small = picture.shrunkTo (7);
                const auto shown = small.at (visual::MouthShape::a, true);
                CARVE_FUZZ_CHECK (shown.getWidth() == small.getWidth() && shown.getHeight() == small.getHeight());
            }

            // Then a look somebody might pick by hand: any part at all.
            look.mouths[0] = count - 1;
            look.eyesOpen = 0;
        }
    }

    return 0;
}

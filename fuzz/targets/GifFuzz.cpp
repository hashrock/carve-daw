// A GIF dropped on a visual sampler or placed as a picture clip, as
// visual::decodeMedia reads one: a flipbook (a GIF that carries its drawing
// in an application extension, Flipbook::fromGif) rendered frame by frame,
// and anything else through the animated-GIF decoder at the size the media
// cache asks for.
//
// JUCE's own image loader, decodeMedia's fallback for a GIF this decoder
// cannot read, is left out: on the Mac it is the system's ImageIO.

#include "FuzzSupport.h"
#include "visual/Flipbook.h"
#include "visual/GifDecoder.h"
#include "visual/MediaCache.h"

using namespace carve;

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    if (size > 512 * 1024)
        return 0;

    if (visual::Flipbook::isFlipbookData (data, size))
    {
        bool damaged = false;

        if (const auto book = visual::Flipbook::fromGif (data, size, &damaged))
        {
            CARVE_FUZZ_CHECK (book->getNumFrames() >= 1 && book->getNumFrames() <= visual::Flipbook::maxFrames);

            // decodeMedia renders every frame; a few, including both ends,
            // reach the same code without a thousand renders an input.
            const auto last = book->getNumFrames() - 1;

            for (int frame : { 0, 1, last / 2, last - 1, last, last + 1 })
            {
                const auto image = book->render (frame);
                CARVE_FUZZ_CHECK (image.getWidth() == visual::Flipbook::width
                                  && image.getHeight() == visual::Flipbook::height);
            }

            // Opened in the flipbook editor and saved again (a short one:
            // the encoder writes every frame): still a flipbook, with as
            // many frames.
            if (! damaged && book->getNumFrames() <= 4)
            {
                const auto saved = book->toGif (0.1);
                const auto again = visual::Flipbook::fromGif (saved.getData(), saved.getSize());
                CARVE_FUZZ_CHECK (again.has_value());
                CARVE_FUZZ_CHECK (again->getNumFrames() == book->getNumFrames());
            }
        }

        return 0;
    }

    const auto animation = visual::decodeGif (data, size, visual::MediaCache::maxWidth, visual::MediaCache::maxHeight);

    CARVE_FUZZ_CHECK (animation.frames.size() == animation.delaysSeconds.size());

    for (size_t i = 0; i < animation.frames.size(); ++i)
    {
        const auto& frame = animation.frames[i];
        CARVE_FUZZ_CHECK (frame.isValid());
        CARVE_FUZZ_CHECK (frame.getWidth() <= visual::MediaCache::maxWidth
                          && frame.getHeight() <= visual::MediaCache::maxHeight);
        CARVE_FUZZ_CHECK (animation.delaysSeconds[i] > 0.0);
    }

    return 0;
}

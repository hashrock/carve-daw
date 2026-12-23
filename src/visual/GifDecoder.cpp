#include "GifDecoder.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace carve::visual
{

namespace
{
    struct Reader
    {
        const uint8_t* data;
        size_t size, pos = 0;

        bool has (size_t n) const  { return pos + n <= size; }
        int byte()                 { return has (1) ? data[pos++] : -1; }
        int word()                 { const int lo = byte(), hi = byte(); return lo < 0 || hi < 0 ? -1 : lo | (hi << 8); }
        void skip (size_t n)       { pos = std::min (size, pos + n); }

        // A run of sub-blocks (length byte, then that many bytes), up to the
        // zero-length terminator.
        void skipSubBlocks()
        {
            for (;;)
            {
                const int n = byte();

                if (n <= 0)
                    return;

                skip ((size_t) n);
            }
        }

        std::vector<uint8_t> readSubBlocks()
        {
            std::vector<uint8_t> out;

            for (;;)
            {
                const int n = byte();

                if (n <= 0 || ! has ((size_t) n))
                    return out;

                out.insert (out.end(), data + pos, data + pos + n);
                pos += (size_t) n;
            }
        }
    };

    using Palette = std::array<juce::PixelARGB, 256>;

    void readPalette (Reader& in, Palette& palette, int entries)
    {
        for (int i = 0; i < entries; ++i)
        {
            const int r = in.byte(), g = in.byte(), b = in.byte();
            palette[(size_t) i] = juce::PixelARGB (255, (juce::uint8) juce::jmax (0, r),
                                                   (juce::uint8) juce::jmax (0, g), (juce::uint8) juce::jmax (0, b));
        }
    }

    // The LZW stream of one image, decoded to palette indices -- as many as
    // the image has pixels, padded with zero when the stream ends early.
    std::vector<uint8_t> decodeLzw (const std::vector<uint8_t>& stream, int minCodeSize, size_t pixelCount)
    {
        std::vector<uint8_t> out;
        out.reserve (pixelCount);

        if (minCodeSize < 2 || minCodeSize > 8)
        {
            out.resize (pixelCount, 0);
            return out;
        }

        const int clearCode = 1 << minCodeSize;
        const int endCode = clearCode + 1;

        // Each code is a prefix code plus one byte; the string is rebuilt
        // backwards into `stack`.
        std::array<int, 4096> prefix {};
        std::array<uint8_t, 4096> suffix {};
        std::array<uint8_t, 4097> stack {};

        int codeSize = minCodeSize + 1;
        int nextCode = endCode + 1;
        int previous = -1;
        uint8_t firstOfPrevious = 0;

        for (int i = 0; i < clearCode; ++i)
            suffix[(size_t) i] = (uint8_t) i;

        uint32_t bits = 0;
        int bitCount = 0;
        size_t inPos = 0;

        while (out.size() < pixelCount)
        {
            while (bitCount < codeSize && inPos < stream.size())
            {
                bits |= (uint32_t) stream[inPos++] << bitCount;
                bitCount += 8;
            }

            if (bitCount < codeSize)
                break;

            const int code = (int) (bits & ((1u << codeSize) - 1));
            bits >>= codeSize;
            bitCount -= codeSize;

            if (code == clearCode)
            {
                codeSize = minCodeSize + 1;
                nextCode = endCode + 1;
                previous = -1;
                continue;
            }

            if (code == endCode)
                break;

            if (previous < 0)
            {
                if (code >= clearCode)
                    break;

                out.push_back ((uint8_t) code);
                previous = code;
                firstOfPrevious = (uint8_t) code;
                continue;
            }

            int current = code;
            size_t depth = 0;

            if (code >= nextCode)
            {
                // The KwKwK case: the code being defined right now.
                if (code > nextCode)
                    break;

                stack[depth++] = firstOfPrevious;
                current = previous;
            }

            while (current >= clearCode && depth < stack.size() - 1)
            {
                stack[depth++] = suffix[(size_t) current];
                current = prefix[(size_t) current];
            }

            stack[depth++] = (uint8_t) current;
            const auto first = (uint8_t) current;

            while (depth > 0 && out.size() < pixelCount)
                out.push_back (stack[--depth]);

            if (nextCode < 4096)
            {
                prefix[(size_t) nextCode] = previous;
                suffix[(size_t) nextCode] = first;
                ++nextCode;

                if (nextCode == (1 << codeSize) && codeSize < 12)
                    ++codeSize;
            }

            previous = code;
            firstOfPrevious = first;
        }

        out.resize (pixelCount, 0);
        return out;
    }

    juce::Image shrinkToFit (const juce::Image& image, int maxWidth, int maxHeight)
    {
        const int w = image.getWidth(), h = image.getHeight();

        if (w <= maxWidth && h <= maxHeight)
            return image;

        const auto scale = std::min ((double) maxWidth / w, (double) maxHeight / h);
        return image.rescaled (juce::jmax (1, juce::roundToInt (w * scale)),
                               juce::jmax (1, juce::roundToInt (h * scale)),
                               juce::Graphics::mediumResamplingQuality);
    }
}

DecodedAnimation decodeGif (const void* rawData, size_t size, int maxWidth, int maxHeight)
{
    DecodedAnimation result;

    readGifFrames (rawData, size, [&] (const GifFrame& frame)
    {
        result.frames.push_back (shrinkToFit (frame.canvas.createCopy(), maxWidth, maxHeight));
        result.delaysSeconds.push_back (frame.delaySeconds);
        return true;
    });

    return result;
}

void readGifFrames (const void* rawData, size_t size, const std::function<bool (const GifFrame&)>& onFrame)
{
    // The largest canvas, and the largest frame, decoded: past this a GIF is
    // not a picture anyone made to be shown.
    constexpr int maxSide = 8192;

    Reader in { static_cast<const uint8_t*> (rawData), size };

    if (size < 13 || std::memcmp (rawData, "GIF8", 4) != 0)
        return;

    in.skip (6);
    const int canvasWidth = in.word(), canvasHeight = in.word();
    const int packed = in.byte();
    const int background = in.byte();
    in.byte();   // aspect ratio

    if (canvasWidth <= 0 || canvasHeight <= 0 || canvasWidth > maxSide || canvasHeight > maxSide || packed < 0)
        return;

    Palette globalPalette {};
    const bool hasGlobalPalette = (packed & 0x80) != 0;

    if (hasGlobalPalette)
        readPalette (in, globalPalette, 2 << (packed & 7));

    juce::ignoreUnused (background);   // browsers clear to transparent, and so do we

    // The canvas each frame is drawn onto, and what disposal restores.
    juce::Image canvas (juce::Image::ARGB, canvasWidth, canvasHeight, true, juce::SoftwareImageType());
    juce::Image saved;

    int delayCentis = 0, transparentIndex = -1, disposal = 0;

    for (;;)
    {
        const int block = in.byte();

        if (block < 0 || block == 0x3b)
            break;

        if (block == 0x21)
        {
            const int label = in.byte();

            if (label == 0xf9)
            {
                const int length = in.byte();
                const int flags = in.byte();
                delayCentis = in.word();
                const int index = in.byte();
                in.skip ((size_t) juce::jmax (0, length - 4));
                in.skipSubBlocks();

                disposal = (flags >> 2) & 7;
                transparentIndex = (flags & 1) != 0 ? index : -1;
            }
            else
            {
                in.skipSubBlocks();
            }

            continue;
        }

        if (block != 0x2c)
            break;

        const int left = in.word(), top = in.word(), width = in.word(), height = in.word();
        const int imagePacked = in.byte();

        if (height < 0 || imagePacked < 0)
            break;

        Palette palette = globalPalette;

        if ((imagePacked & 0x80) != 0)
            readPalette (in, palette, 2 << (imagePacked & 7));
        else if (! hasGlobalPalette)
            break;

        const bool interlaced = (imagePacked & 0x40) != 0;
        const int minCodeSize = in.byte();
        const auto stream = in.readSubBlocks();

        if (width <= 0 || height <= 0)
            continue;

        // A frame bigger than any canvas is broken in the same way: its
        // descriptor (two bytes a side) can claim 65535 x 65535, four billion
        // pixels, and the decoder set out to make every one of them for a
        // canvas of a few hundred. A file broken after its first frame keeps
        // the frames it got.
        if (width > maxSide || height > maxSide)
            break;

        // Interlaced images store rows in four passes.
        auto rowFor = [&] (int stored)
        {
            if (! interlaced)
                return stored;

            const int pass1 = (height + 7) / 8, pass2 = (height + 3) / 8, pass3 = (height + 1) / 4;

            if (stored < pass1)                  return stored * 8;
            stored -= pass1;
            if (stored < pass2)                  return 4 + stored * 8;
            stored -= pass2;
            if (stored < pass3)                  return 2 + stored * 4;
            stored -= pass3;
            return 1 + stored * 2;
        };

        // Only as far into the image as its last row that lands on the
        // canvas: the rest would be decoded to be thrown away.
        int storedRows = 0;

        for (int stored = 0; stored < height; ++stored)
            if (const int y = top + rowFor (stored); y >= 0 && y < canvasHeight)
                storedRows = stored + 1;

        const auto indices = decodeLzw (stream, minCodeSize, (size_t) width * (size_t) storedRows);

        if (disposal == 3)
            saved = canvas.createCopy();

        {
            juce::Image::BitmapData bitmap (canvas, juce::Image::BitmapData::readWrite);

            for (int stored = 0; stored < storedRows; ++stored)
            {
                const int y = top + rowFor (stored);

                if (y < 0 || y >= canvasHeight)
                    continue;

                for (int x = 0; x < width; ++x)
                {
                    const int cx = left + x;

                    if (cx < 0 || cx >= canvasWidth)
                        continue;

                    const int index = indices[(size_t) stored * (size_t) width + (size_t) x];

                    if (index == transparentIndex)
                        continue;

                    auto colour = palette[(size_t) index];
                    colour.premultiply();
                    *reinterpret_cast<juce::PixelARGB*> (bitmap.getPixelPointer (cx, y)) = colour;
                }
            }
        }

        // Browsers play a delay under two hundredths as a tenth of a second;
        // so does every GIF made with that in mind.
        if (! onFrame ({ canvas, delayCentis < 2 ? 0.1 : delayCentis / 100.0, palette }))
            return;

        if (disposal == 2)
        {
            canvas.clear (juce::Rectangle<int> (left, top, width, height));
        }
        else if (disposal == 3 && saved.isValid())
        {
            canvas = saved;
            saved = {};
        }

        delayCentis = 0;
        transparentIndex = -1;
        disposal = 0;
    }
}

} // namespace carve::visual

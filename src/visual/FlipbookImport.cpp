#include "FlipbookImport.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

#include "GifDecoder.h"

namespace carve::visual
{

namespace
{
    using Index = Flipbook::Index;

    std::uint32_t keyOf (juce::PixelARGB p)
    {
        return ((std::uint32_t) p.getRed() << 16) | ((std::uint32_t) p.getGreen() << 8) | p.getBlue();
    }

    juce::Colour colourOf (std::uint32_t key)  { return juce::Colour (0xff000000u | key); }

    // How many of each colour there are, near enough to choose a palette by:
    // in boxes of 8 a side, with what is in each added up.
    struct Histogram
    {
        struct Box
        {
            juce::int64 count = 0;
            std::array<juce::int64, 3> sum {};
        };

        std::vector<Box> boxes { 32768 };

        void add (std::uint32_t key)
        {
            const auto r = (key >> 16) & 0xff, g = (key >> 8) & 0xff, b = key & 0xff;
            auto& box = boxes[((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)];
            ++box.count;
            box.sum[0] += r;
            box.sum[1] += g;
            box.sum[2] += b;
        }
    };

    // Median cut: the box with the most to tell apart is halved, along its
    // longest side, where half of what it holds is on either side, until
    // there are as many as there are places.
    Flipbook::Palette choosePalette (const Histogram& histogram)
    {
        struct Point
        {
            std::array<double, 3> at;
            juce::int64 count;
        };

        std::vector<Point> points;

        for (const auto& box : histogram.boxes)
            if (box.count > 0)
                points.push_back ({ { (double) box.sum[0] / (double) box.count, (double) box.sum[1] / (double) box.count,
                                      (double) box.sum[2] / (double) box.count }, box.count });

        struct Range
        {
            size_t begin, end;
            int axis = 0;
            double weight = 0.0;   // what splitting it is worth
        };

        const auto measured = [&points] (size_t begin, size_t end)
        {
            Range range { begin, end };
            double widest = 0.0;
            juce::int64 count = 0;

            for (size_t i = begin; i < end; ++i)
                count += points[i].count;

            for (size_t axis = 0; axis < 3; ++axis)
            {
                const auto [low, high] = std::minmax_element (points.begin() + (std::ptrdiff_t) begin, points.begin() + (std::ptrdiff_t) end,
                                                              [axis] (const Point& a, const Point& b) { return a.at[axis] < b.at[axis]; });

                if (const auto side = high->at[axis] - low->at[axis]; side > widest)
                {
                    widest = side;
                    range.axis = (int) axis;
                }
            }

            range.weight = end - begin > 1 ? widest * std::sqrt ((double) count) : 0.0;
            return range;
        };

        std::vector<Range> ranges;

        if (! points.empty())
            ranges.push_back (measured (0, points.size()));

        while (ranges.size() < (size_t) Flipbook::maxColours)
        {
            const auto widest = std::max_element (ranges.begin(), ranges.end(),
                                                  [] (const Range& a, const Range& b) { return a.weight < b.weight; });

            if (widest == ranges.end() || widest->weight <= 0.0)
                break;

            const auto range = *widest;
            const auto axis = (size_t) range.axis;
            std::sort (points.begin() + (std::ptrdiff_t) range.begin, points.begin() + (std::ptrdiff_t) range.end,
                       [axis] (const Point& a, const Point& b) { return a.at[axis] < b.at[axis]; });

            juce::int64 total = 0, before = 0;

            for (size_t i = range.begin; i < range.end; ++i)
                total += points[i].count;

            auto cut = range.begin + 1;

            for (; cut < range.end - 1; ++cut)
                if ((before += points[cut - 1].count) * 2 >= total)
                    break;

            *widest = measured (range.begin, cut);
            ranges.push_back (measured (cut, range.end));
        }

        Flipbook::Palette palette;

        for (const auto& range : ranges)
        {
            std::array<double, 3> sum {};
            double count = 0.0;

            for (size_t i = range.begin; i < range.end; ++i)
            {
                count += (double) points[i].count;

                for (size_t axis = 0; axis < 3; ++axis)
                    sum[axis] += points[i].at[axis] * (double) points[i].count;
            }

            const auto channel = [&] (size_t axis) { return (juce::uint8) juce::roundToInt (sum[axis] / count); };
            palette.push_back (juce::Colour (channel (0), channel (1), channel (2)));
        }

        // Dark to light, so that one can be found among them.
        std::sort (palette.begin(), palette.end(), [] (juce::Colour a, juce::Colour b)
        {
            return a.getPerceivedBrightness() < b.getPerceivedBrightness();
        });

        return palette;
    }

    // The speed, and how many times over each frame goes at it.
    struct Timing
    {
        int frameRate = Flipbook::defaultFrameRate;
        std::vector<int> repeats;
    };

    // The shortest frame's time is one frame, unless that makes more of them
    // than fit: then the next shortest's, and so on. With none that does, each
    // frame goes in once.
    Timing timingFor (const std::vector<double>& delays)
    {
        auto candidates = delays;
        std::sort (candidates.begin(), candidates.end());
        candidates.erase (std::unique (candidates.begin(), candidates.end()), candidates.end());

        Timing timing;

        for (auto candidate : candidates)
        {
            const auto rate = 1.0 / juce::jlimit (1.0 / Flipbook::maxFrameRate, 1.0, candidate);   // a second is as slow as one plays
            juce::int64 total = 0;
            timing.repeats.clear();

            for (const auto delay : delays)
            {
                timing.repeats.push_back (juce::jmax (1, juce::roundToInt (delay * rate)));
                total += timing.repeats.back();
            }

            if (total <= Flipbook::maxFrames)
                break;

            timing.repeats.clear();
        }

        if (timing.repeats.empty())
            timing.repeats.assign (delays.size(), 1);

        // The whole then takes as long as it did, as near as a whole number
        // of frames a second comes: hundredths of 8, 9, 8 are twelve.
        const auto seconds = std::accumulate (delays.begin(), delays.end(), 0.0);
        const auto frames = std::accumulate (timing.repeats.begin(), timing.repeats.end(), 0.0);
        timing.frameRate = juce::jlimit (1, Flipbook::maxFrameRate, juce::roundToInt (frames / seconds));
        return timing;
    }

    // Where a picture goes on the canvas.
    juce::Rectangle<int> placeOnCanvas (int w, int h, juce::Rectangle<int> canvas)
    {
        const int cw = canvas.getWidth(), ch = canvas.getHeight();
        int placedWidth, placedHeight;

        if (const auto times = juce::jmin (cw / w, ch / h); times >= 1)
        {
            placedWidth = w * times;
            placedHeight = h * times;
        }
        else
        {
            const auto scale = juce::jmin ((double) cw / w, (double) ch / h);
            placedWidth = juce::jlimit (1, cw, juce::roundToInt (w * scale));
            placedHeight = juce::jlimit (1, ch, juce::roundToInt (h * scale));
        }

        return { (cw - placedWidth) / 2, (ch - placedHeight) / 2, placedWidth, placedHeight };
    }

    // The colour a canvas pixel shows of the picture: the pixel it is part
    // of, or, made smaller, the mean of those it covers (clear where most of
    // them are). `x` and `y` are within `placed`.
    std::optional<std::uint32_t> sample (const juce::Image::BitmapData& picture, juce::Rectangle<int> placed, int x, int y)
    {
        const auto pixelAt = [&picture] (int px, int py)
        {
            return *reinterpret_cast<const juce::PixelARGB*> (picture.getPixelPointer (px, py));
        };

        const auto left = (int) ((juce::int64) x * picture.width / placed.getWidth());
        const auto top = (int) ((juce::int64) y * picture.height / placed.getHeight());

        if (placed.getWidth() >= picture.width && placed.getHeight() >= picture.height)
        {
            const auto p = pixelAt (left, top);
            return p.getAlpha() == 0 ? std::nullopt : std::optional (keyOf (p));
        }

        const auto right = juce::jlimit (left + 1, picture.width, (int) ((juce::int64) (x + 1) * picture.width / placed.getWidth()));
        const auto bottom = juce::jlimit (top + 1, picture.height, (int) ((juce::int64) (y + 1) * picture.height / placed.getHeight()));
        juce::int64 r = 0, g = 0, b = 0, painted = 0;

        for (int py = top; py < bottom; ++py)
            for (int px = left; px < right; ++px)
                if (const auto p = pixelAt (px, py); p.getAlpha() != 0)
                {
                    r += p.getRed();
                    g += p.getGreen();
                    b += p.getBlue();
                    ++painted;
                }

        if (painted * 2 < (juce::int64) (right - left) * (bottom - top))
            return std::nullopt;

        const auto mean = [painted] (juce::int64 sum) { return (std::uint32_t) ((sum + painted / 2) / painted); };
        return (mean (r) << 16) | (mean (g) << 8) | mean (b);
    }
} // namespace

Flipbook::Shape canvasFor (int gifWidth, int gifHeight, Flipbook::Shape wanted)
{
    const auto w = (juce::int64) gifWidth, h = (juce::int64) gifHeight;

    if (w * Flipbook::shortSide >= h * Flipbook::longSide)
        return Flipbook::Shape::landscape;

    if (h * Flipbook::shortSide >= w * Flipbook::longSide)
        return Flipbook::Shape::portrait;

    return wanted;
}

std::optional<FlipbookImport> importGif (const void* data, size_t size, const std::function<bool (double)>& onProgress, Flipbook::Shape wanted)
{
    constexpr size_t numKeys = 1 << 24;
    const auto carryOn = [&onProgress] (double progress) { return ! onProgress || onProgress (progress); };

    if (! carryOn (0.0))
        return std::nullopt;

    // Once through for what is in it: how long each frame is held, and every
    // colour seen, in the order the GIF's own tables have them -- a pixel
    // artist's palette is in an order that means something.
    std::vector<double> delays;
    std::vector<bool> seen (numKeys, false);
    std::vector<std::uint32_t> order;
    Histogram histogram;
    int numColours = 0, width = 0, height = 0, numFrames = 0;
    bool stopped = false;

    readGifFrames (data, size, [&] (const GifFrame& frame)
    {
        // Frames past the longest are only counted.
        if (++numFrames > Flipbook::maxFrames)
            return ! (stopped = ! carryOn (0.4));

        delays.push_back (frame.delaySeconds);
        width = frame.canvas.getWidth();
        height = frame.canvas.getHeight();

        const juce::Image::BitmapData pixels (frame.canvas, juce::Image::BitmapData::readOnly);
        std::vector<std::uint32_t> found;

        for (int y = 0; y < height; ++y)
        {
            const auto* line = reinterpret_cast<const juce::PixelARGB*> (pixels.getLinePointer (y));

            for (int x = 0; x < width; ++x)
            {
                if (line[x].getAlpha() == 0)
                    continue;

                const auto key = keyOf (line[x]);
                histogram.add (key);

                if (! seen[key])
                {
                    seen[key] = true;
                    found.push_back (key);
                }
            }
        }

        numColours += (int) found.size();

        // New ones are from this frame's table; anything older was drawn,
        // and so seen, before.
        if (! found.empty() && order.size() <= (size_t) Flipbook::maxColours)
        {
            std::sort (found.begin(), found.end());

            for (const auto entry : frame.colourTable)
                if (const auto at = std::lower_bound (found.begin(), found.end(), keyOf (entry)); at != found.end() && *at == keyOf (entry)
                     && std::find (order.begin(), order.end(), *at) == order.end())
                    order.push_back (*at);
        }

        return ! (stopped = ! carryOn (0.4 * (1.0 - 1.0 / (1.0 + (double) delays.size() / 50.0))));
    });

    if (stopped || delays.empty())
        return std::nullopt;

    const bool reduced = numColours > Flipbook::maxColours;
    Flipbook::Palette palette;

    if (reduced)
        palette = choosePalette (histogram);
    else
        for (const auto key : order)
            palette.push_back (colourOf (key));

    FlipbookImport result { Flipbook (palette, canvasFor (width, height, wanted)), numColours, reduced, numFrames - (int) delays.size() };
    auto& book = result.book;

    const auto timing = timingFor (delays);
    book.setFrameRate (timing.frameRate);

    // And again for the pictures. Each colour is looked for in the palette
    // once: the table remembers which it was.
    const auto placed = placeOnCanvas (width, height, book.getCanvas());
    std::vector<Index> indexOf (numKeys, Flipbook::clear);
    std::vector<Index> cell;
    Flipbook::Cell last;
    size_t source = 0;
    int next = 0;

    readGifFrames (data, size, [&] (const GifFrame& frame)
    {
        if (source >= timing.repeats.size())
            return false;

        cell.assign ((size_t) Flipbook::numPixels, Flipbook::clear);
        bool painted = false;
        const juce::Image::BitmapData pixels (frame.canvas, juce::Image::BitmapData::readOnly);

        for (int y = 0; y < placed.getHeight(); ++y)
            for (int x = 0; x < placed.getWidth(); ++x)
                if (const auto key = sample (pixels, placed, x, y))
                {
                    auto& index = indexOf[*key];

                    if (index == Flipbook::clear)
                        index = Flipbook::nearestColour (palette, colourOf (*key));

                    cell[(size_t) ((placed.getY() + y) * book.getWidth() + placed.getX() + x)] = index;
                    painted = true;
                }

        // A picture that stays as it was is the same cell: no memory, and
        // no more of the file than a line.
        auto pixelsNow = painted ? std::make_shared<const Flipbook::Pixels> (cell) : nullptr;

        if (last != nullptr && pixelsNow != nullptr && *last == *pixelsNow)
            pixelsNow = nullptr;
        else
            last = pixelsNow;

        const Flipbook::Cell shown = painted ? last : nullptr;

        for (int i = 0; i < timing.repeats[source]; ++i, ++next)
        {
            if (next > 0)
                book.insertFrame (next);

            book.pasteFrame (next, { shown });
        }

        ++source;
        return ! (stopped = ! carryOn (0.4 + 0.6 * (double) source / (double) timing.repeats.size()));
    });

    if (stopped)
        return std::nullopt;

    return result;
}

} // namespace carve::visual

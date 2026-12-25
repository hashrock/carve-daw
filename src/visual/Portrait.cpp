#include "Portrait.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "PortraitDrawings.h"

namespace carve::visual
{

namespace
{
    bool isDrawing (const juce::String& path)
    {
        return path.endsWithIgnoreCase (".psd") || path.endsWithIgnoreCase (".psb");
    }

    juce::String nameOf (const juce::String& path)
    {
        const auto parts = zip::partsOf (path);
        return parts.isEmpty() ? juce::String() : parts[parts.size() - 1];
    }

    // How much of each pixel of the smaller picture each of the larger's
    // covers, one way: from `first` on, adding up to 1.
    struct Span
    {
        int first = 0;
        std::vector<float> weights;
    };

    std::vector<Span> spansOf (juce::Range<int> wanted, double scale, int length)
    {
        std::vector<Span> spans;

        for (int i = wanted.getStart(); i < wanted.getEnd(); ++i)
        {
            const auto from = juce::jlimit (0.0, (double) length, i / scale), to = juce::jlimit (from, (double) length, (i + 1) / scale);
            Span span { juce::jmin ((int) from, length - 1), {} };
            const auto last = juce::jmax (span.first + 1, (int) std::ceil (to));
            double total = 0.0;

            for (int at = span.first; at < juce::jmin (last, length); ++at)
            {
                const auto covered = juce::jmax (1.0e-6, juce::jmin (to, at + 1.0) - juce::jmax (from, (double) at));
                span.weights.push_back ((float) covered);
                total += covered;
            }

            for (auto& w : span.weights)
                w /= (float) total;

            spans.push_back (std::move (span));
        }

        return spans;
    }

    // `wanted` of the picture made `scale` as large, every pixel the average
    // of what it covers. JUCE's own scaling looks at four pixels or so, which
    // at a third of the size leaves out most of a line drawing's lines.
    juce::Image shrunk (const juce::Image& picture, juce::Rectangle<int> wanted, double scale)
    {
        juce::Image result (juce::Image::ARGB, wanted.getWidth(), wanted.getHeight(), true, juce::SoftwareImageType());
        const juce::Image::BitmapData from (picture, juce::Image::BitmapData::readOnly);
        const juce::Image::BitmapData to (result, juce::Image::BitmapData::writeOnly);
        const auto across = spansOf (wanted.getHorizontalRange(), scale, picture.getWidth());
        const auto down = spansOf (wanted.getVerticalRange(), scale, picture.getHeight());
        std::vector<float> sums;

        for (int y = 0; y < wanted.getHeight(); ++y)
        {
            const auto& rows = down[(size_t) y];
            sums.assign ((size_t) wanted.getWidth() * 4, 0.0f);

            for (size_t r = 0; r < rows.weights.size(); ++r)
            {
                const auto* line = from.getLinePointer (rows.first + (int) r);

                for (size_t x = 0; x < across.size(); ++x)
                {
                    const auto* pixel = line + across[x].first * 4;

                    for (const auto weight : across[x].weights)
                    {
                        for (size_t c = 0; c < 4; ++c)
                            sums[x * 4 + c] += weight * rows.weights[r] * (float) pixel[c];

                        pixel += 4;
                    }
                }
            }

            auto* line = to.getLinePointer (y);

            for (size_t i = 0; i < sums.size(); ++i)
                line[i] = (juce::uint8) (sums[i] + 0.5f);
        }

        return result;
    }

    void copyInto (juce::Image& whole, const juce::Image& part, juce::Point<int> at)
    {
        const juce::Image::BitmapData to (whole, at.x, at.y, part.getWidth(), part.getHeight(), juce::Image::BitmapData::writeOnly);
        const juce::Image::BitmapData from (part, juce::Image::BitmapData::readOnly);

        for (int y = 0; y < part.getHeight(); ++y)
            std::copy_n (from.getLinePointer (y), (size_t) part.getWidth() * 4, to.getLinePointer (y));
    }
}

//==============================================================================
std::vector<PortraitSource> findPortraits (const juce::File& file)
{
    if (isDrawing (file.getFileName()))
        return { { PortraitSource::Kind::layers, {}, file.getFileNameWithoutExtension() } };

    std::vector<PortraitSource> found;

    // The parts that have pictures, by the folder they are in.
    std::map<juce::String, juce::StringArray> folders;

    for (const auto& entry : zip::readEntries (file))
    {
        if (entry.isDirectory || zip::isMacMetadata (entry.path))
            continue;

        if (isDrawing (entry.path))
        {
            found.push_back ({ PortraitSource::Kind::layers, entry.path, nameOf (entry.path).upToLastOccurrenceOf (".", false, false) });
        }
        else if (entry.path.endsWithIgnoreCase (".png"))
        {
            auto parts = zip::partsOf (entry.path);

            if (parts.size() < 2)
                continue;

            const auto part = parts[parts.size() - 2];
            parts.removeRange (parts.size() - 2, 2);
            folders[parts.isEmpty() ? juce::String() : parts.joinIntoString ("/") + "/"].addIfNotAlreadyThere (part);
        }
    }

    for (const auto& [folder, inside] : folders)
        if (inside.contains (pictureparts::mouth()) && inside.contains (pictureparts::eyes()))
            found.push_back ({ PortraitSource::Kind::pictures, folder,
                               folder.isEmpty() ? file.getFileNameWithoutExtension() : nameOf (folder) });

    return found;
}

std::vector<zip::Entry> findPortraitNotes (const juce::File& zipFile)
{
    std::vector<zip::Entry> notes;

    if (isDrawing (zipFile.getFileName()))
        return notes;

    for (const auto& entry : zip::readEntries (zipFile))
    {
        const auto extension = entry.path.fromLastOccurrenceOf (".", true, false).toLowerCase();

        if (! entry.isDirectory && ! zip::isMacMetadata (entry.path)
             && juce::StringArray { ".txt", ".md", ".pdf", ".html", ".htm", ".rtf" }.contains (extension))
            notes.push_back (entry);
    }

    return notes;
}

std::unique_ptr<PortraitDrawing> PortraitDrawing::open (const juce::File& file, const PortraitSource& source, Problem& problem)
{
    problem = Problem::none;
    return source.kind == PortraitSource::Kind::pictures ? openPictures (file, source.path, problem)
                                                         : openLayers (file, source.path, problem);
}

//==============================================================================
PortraitPicture::PortraitPicture (const PortraitDrawing& drawing, const PortraitLook& look)
{
    const auto whole = drawing.paint (look, MouthShape::closed, false, drawing.getSize());
    const auto figure = getOpaqueBounds (whole);

    if (figure.isEmpty())
        return;

    body = whole.getClippedImage (figure).createCopy();
    moving = drawing.getMovingArea (look).getIntersection (figure);

    for (size_t eyes = 0; eyes < faces.size(); ++eyes)
        for (size_t mouth = 0; mouth < faces[eyes].size(); ++mouth)
            if (! moving.isEmpty())
                faces[eyes][mouth] = drawing.paint (look, (MouthShape) mouth, eyes == 1, moving);

    moving -= figure.getPosition();
}

juce::Image PortraitPicture::at (MouthShape mouth, bool eyesClosed) const
{
    const auto& face = faces[eyesClosed ? 1 : 0][(size_t) mouth];

    if (! face.isValid())
        return body;

    // In place of what is there, not over it: hair's soft edges are in both.
    auto figure = body.createCopy();
    copyInto (figure, face, moving.getPosition());
    return figure;
}

PortraitPicture PortraitPicture::shrunkTo (int height) const
{
    if (! isValid() || height <= 0 || height >= getHeight())
        return *this;

    const auto scale = (double) height / getHeight();
    const juce::Rectangle<int> all (juce::jmax (1, juce::roundToInt (getWidth() * scale)), height);

    PortraitPicture small;
    small.body = shrunk (body, all, scale);

    if (moving.isEmpty())
        return small;

    // Whole pixels of the small one, each averaged over what it covers of the
    // whole figure: no seam round what moves.
    small.moving = (moving.toDouble() * scale).getSmallestIntegerContainer().getIntersection (all);
    auto figure = body.createCopy();

    for (size_t eyes = 0; eyes < faces.size(); ++eyes)
    {
        for (size_t mouth = 0; mouth < faces[eyes].size(); ++mouth)
        {
            copyInto (figure, faces[eyes][mouth], moving.getPosition());
            small.faces[eyes][mouth] = shrunk (figure, small.moving, scale);
        }
    }

    return small;
}

//==============================================================================
bool isBlinkingAt (double seconds)
{
    constexpr double every = 4.0, shut = 0.12;

    if (seconds < 0.0)
        return false;

    // Somewhere in the middle of each stretch of four seconds, and where is
    // different for each: a blink on the dot is a machine's.
    const auto turn = (juce::int64) (seconds / every);
    auto mixed = (juce::uint64) turn * 0x9e3779b97f4a7c15ull + 0x632be59bd9b4e019ull;
    mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9ull;
    mixed ^= mixed >> 31;
    const auto start = (double) turn * every + 1.0 + 2.0 * (double) (mixed % 1024) / 1024.0;
    return seconds >= start && seconds < start + shut;
}

} // namespace carve::visual

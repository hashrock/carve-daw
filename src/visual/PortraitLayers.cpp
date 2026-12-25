#include <algorithm>
#include <cmath>
#include <optional>

#include <carve_psd.h>

#include "base/JapaneseText.h"
#include "PortraitDrawings.h"

namespace carve::visual
{

namespace
{

// Which layers are shown, as carve-core takes them: std::vector<bool> has no
// bools to point at.
struct Shown
{
    explicit Shown (size_t count) : size (count), layers (std::make_unique<bool[]> (count)) {}
    Shown (const Shown& other) : Shown (other.size)  { std::copy_n (other.layers.get(), size, layers.get()); }
    Shown& operator= (const Shown&) = delete;

    bool& operator[] (int i)        { return layers[(size_t) i]; }
    bool operator[] (int i) const   { return layers[(size_t) i]; }

    size_t size;
    std::unique_ptr<bool[]> layers;
};

struct Free
{
    void operator() (CarvePsd* p) const  { carve_psd_free (p); }
};

using File = std::unique_ptr<CarvePsd, Free>;

class LayeredDrawing : public PortraitDrawing
{
public:
    explicit LayeredDrawing (File opened) : psd (std::move (opened)), atFirst ((size_t) carve_psd_layers (psd.get()))
    {
        size = { carve_psd_width (psd.get()), carve_psd_height (psd.get()) };
        carve_psd_shown_at_first (psd.get(), atFirst.layers.get());

        for (int i = 0; i < (int) atFirst.size; ++i)
        {
            CarvePsdLayer layer {};
            carve_psd_layer (psd.get(), i, &layer);
            const auto name = layer.name_is_utf8 ? juce::String::fromUTF8 ((const char*) layer.name, (int) layer.name_len)
                                                 : text::decode (layer.name, layer.name_len);
            parts.push_back ({ name, layer.parent, layer.is_group });
            layers.push_back (layer);
        }

        guessed = guess::fromLayers (parts, std::vector<bool> (atFirst.layers.get(), atFirst.layers.get() + atFirst.size),
                                     [this] (int i) { return outlineOf (i); });
    }

    bool isApproximate (const PortraitLook& look) const override
    {
        for (const auto& shown : getMoments (look))
            for (int i = 0; i < (int) atFirst.size; ++i)
                if (layers[(size_t) i].unsupported != 0 && isSeen (shown, i))
                    return true;

        return false;
    }

    juce::Rectangle<int> getMovingArea (const PortraitLook& look) const override
    {
        const auto moments = getMoments (look);
        juce::Rectangle<int> area;

        for (int i = 0; i < (int) atFirst.size; ++i)
            if (! parts[(size_t) i].isGroup
                 && std::any_of (moments.begin(), moments.end(), [&] (const Shown& m) { return isSeen (m, i) != isSeen (moments.front(), i); }))
                area = area.getUnion (getBounds (i));

        return area;
    }

    juce::Image paint (const PortraitLook& look, MouthShape mouth, bool eyesClosed, juce::Rectangle<int> area) const override
    {
        return paint (getMoment (look, mouth, eyesClosed), area);
    }

private:
    juce::Image paint (const Shown& shown, juce::Rectangle<int> area) const
    {
        juce::Image picture (juce::Image::ARGB, area.getWidth(), area.getHeight(), true, juce::SoftwareImageType());
        const juce::Image::BitmapData to (picture, juce::Image::BitmapData::writeOnly);
        carve_psd_paint (psd.get(), shown.layers.get(), area.getX(), area.getY(), area.getWidth(), area.getHeight(),
                         reinterpret_cast<uint32_t*> (to.data), to.lineStride / 4);
        return picture;
    }

    juce::Rectangle<int> getBounds (int i) const
    {
        const auto& layer = layers[(size_t) i];

        // In a file that has been damaged, an edge can be anywhere.
        const auto clamped = [] (juce::int64 at, int most) { return (int) juce::jlimit<juce::int64> (0, most, at); };
        return juce::Rectangle<int>::leftTopRightBottom (clamped (layer.left, size.getWidth()), clamped (layer.top, size.getHeight()),
                                                         clamped ((juce::int64) layer.left + layer.width, size.getWidth()),
                                                         clamped ((juce::int64) layer.top + layer.height, size.getHeight()));
    }

    // Shown, and in groups that all are.
    bool isSeen (const Shown& shown, int i) const
    {
        for (; i >= 0; i = parts[(size_t) i].parent)
            if (! shown[i])
                return false;

        return true;
    }

    guess::Outline outlineOf (int i) const
    {
        Shown alone (atFirst.size);

        for (int at = i; at >= 0; at = parts[(size_t) at].parent)
            alone[at] = true;

        const auto area = getBounds (i);

        if (area.isEmpty())
            return {};

        const auto picture = paint (alone, area);
        const juce::Image::BitmapData pixels (picture, juce::Image::BitmapData::readOnly);
        juce::Rectangle<int> outline;
        int painted = 0;

        for (int y = 0; y < area.getHeight(); ++y)
        {
            for (int x = 0; x < area.getWidth(); ++x)
            {
                if (reinterpret_cast<const uint32_t*> (pixels.getLinePointer (y))[x] >> 24 > 127)
                {
                    outline = outline.isEmpty() ? juce::Rectangle<int> (x, y, 1, 1) : outline.getUnion ({ x, y, 1, 1 });
                    ++painted;
                }
            }
        }

        if (painted == 0)
            return {};

        return { outline.getWidth(), outline.getHeight(), (float) painted / (float) (outline.getWidth() * outline.getHeight()) };
    }

    bool isInside (int part, int group) const
    {
        for (; part >= 0; part = parts[(size_t) part].parent)
            if (part == group)
                return true;

        return false;
    }

    // Shows one of a look's parts in place of the others.
    void choose (Shown& shown, int part, int group, std::initializer_list<int> others) const
    {
        if (! juce::isPositiveAndBelow (part, (int) atFirst.size))
            return;

        for (const auto other : others)
            if (juce::isPositiveAndBelow (other, (int) atFirst.size) && other != part)
                shown[other] = false;

        // Of the mouths in a group of mouths one is shown, marked as choices
        // or not. Where the part was found by hand somewhere else, what is
        // beside it may be the body.
        if (group >= 0 && part != group && isInside (part, group))
        {
            for (int at = part; at != group; at = parts[(size_t) at].parent)
            {
                if (isMarked (at))
                    continue;

                for (int i = 0; i < (int) atFirst.size; ++i)
                    if (parts[(size_t) i].parent == parts[(size_t) at].parent && ! isKept (i))
                        shown[i] = false;
            }
        }

        carve_psd_choose (psd.get(), shown.layers.get(), part);
    }

    bool isMarked (int i) const  { return parts[(size_t) i].name.startsWithChar ('*'); }

    // Always shown (PSDTool's !).
    bool isKept (int i) const
    {
        const auto& name = parts[(size_t) i].name;
        return name.startsWithChar ('!') && ! name.startsWith ("!?");
    }

    Shown getMoment (const PortraitLook& look, MouthShape mouth, bool eyesClosed) const
    {
        Shown shown (atFirst);
        const auto& m = look.mouths;
        choose (shown, eyesClosed && look.eyesClosed >= 0 ? look.eyesClosed : look.eyesOpen, guessed.eyeGroup,
                { look.eyesOpen, look.eyesClosed });
        choose (shown, m[(size_t) mouth], guessed.mouthGroup, { m[0], m[1], m[2], m[3], m[4], m[5] });
        return shown;
    }

    std::vector<Shown> getMoments (const PortraitLook& look) const
    {
        std::vector<Shown> moments;

        for (const auto eyesClosed : { false, true })
            for (int mouth = 0; mouth < numMouthShapes; ++mouth)
                moments.push_back (getMoment (look, (MouthShape) mouth, eyesClosed));

        return moments;
    }

    File psd;
    Shown atFirst;
    std::vector<CarvePsdLayer> layers;
};

} // namespace

std::unique_ptr<PortraitDrawing> openLayers (const juce::File& file, const juce::String& path, PortraitDrawing::Problem& problem)
{
    using Problem = PortraitDrawing::Problem;

    // More than any that is handed out: they are ten megabytes or so.
    constexpr juce::int64 largest = 512 * 1024 * 1024;
    std::optional<juce::MemoryBlock> bytes;

    if (path.isEmpty())
    {
        juce::MemoryBlock whole;

        if (file.getSize() <= largest && file.loadFileAsData (whole))
            bytes = std::move (whole);
    }
    else
    {
        const auto entries = zip::readEntries (file);
        const auto entry = std::find_if (entries.begin(), entries.end(), [&] (const auto& e) { return e.path == path; });

        if (entry != entries.end())
            bytes = zip::readEntry (file, *entry, largest);
    }

    problem = Problem::cannotRead;

    if (! bytes)
        return {};

    char error[128] {};
    File psd (carve_psd_open (static_cast<const uint8_t*> (bytes->getData()), bytes->getSize(), error, sizeof (error)));

    if (psd == nullptr)
    {
        // The reasons worth telling apart are the ones the user can do
        // something about in a painting program (psd/read.rs).
        const juce::String reason (error);

        if (reason == "the picture is too large")
            problem = Problem::tooLarge;
        else if (reason == "only RGB with 8 bits a channel can be read")
            problem = Problem::notRgb8;
        else if (reason == "the file has no layers")
            problem = Problem::noLayers;

        return {};
    }

    problem = Problem::none;
    return std::make_unique<LayeredDrawing> (std::move (psd));
}

} // namespace carve::visual

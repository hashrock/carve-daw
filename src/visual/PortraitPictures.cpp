#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

#include "base/JapaneseText.h"
#include "PortraitDrawings.h"

namespace carve::visual
{

namespace
{

juce::String u8 (const char* text)  { return juce::String (juce::CharPointer_UTF8 (text)); }

// The most a picture may be: PNG's header can ask for four billion a side.
constexpr juce::int64 mostPixels = 40'000'000, mostBytes = 64 * 1024 * 1024;

// How a picture goes over those behind it, from the .ini beside it. The
// numbers are YMM4's; one not here is painted as it is.
enum class Blend { normal = 0, add = 1, subtract = 2, multiply = 3, screen = 4, overlay = 5, lighten = 6, darken = 7 };

float blended (Blend blend, float under, float over)
{
    switch (blend)
    {
        case Blend::add:       return juce::jmin (1.0f, under + over);
        case Blend::subtract:  return juce::jmax (0.0f, under - over);
        case Blend::multiply:  return under * over;
        case Blend::screen:    return under + over - under * over;
        case Blend::overlay:   return under <= 0.5f ? 2.0f * under * over : 1.0f - 2.0f * (1.0f - under) * (1.0f - over);
        case Blend::lighten:   return juce::jmax (under, over);
        case Blend::darken:    return juce::jmin (under, over);
        case Blend::normal:    break;
    }

    return over;
}

// One picture, cut to what is painted of it: every part is as large as the
// whole character, and a mouth is a few thousand pixels of that.
struct Picture
{
    juce::Image image;
    juce::Rectangle<int> area;     // of the character
    float opacity = 1.0f;
    Blend blend = Blend::normal;
    bool approximate = false;
};

void paintOver (const juce::Image::BitmapData& to, juce::Rectangle<int> area, const Picture& picture)
{
    const auto shared = picture.area.getIntersection (area);

    if (shared.isEmpty())
        return;

    const juce::Image::BitmapData from (picture.image, juce::Image::BitmapData::readOnly);

    for (int y = shared.getY(); y < shared.getBottom(); ++y)
    {
        auto* under = to.getPixelPointer (shared.getX() - area.getX(), y - area.getY());
        const auto* over = from.getPixelPointer (shared.getX() - picture.area.getX(), y - picture.area.getY());

        for (int x = 0; x < shared.getWidth(); ++x, under += 4, over += 4)
        {
            // Blue, green, red, alpha; the colours multiplied by the alpha.
            const auto alpha = (float) over[3] / 255.0f * picture.opacity, behind = (float) under[3] / 255.0f;

            if (alpha <= 0.0f)
                continue;

            for (int c = 0; c < 3; ++c)
            {
                const auto s = juce::jmin (1.0f, (float) over[c] / (float) over[3]);
                const auto u = behind > 0.0f ? juce::jmin (1.0f, (float) under[c] / (float) under[3]) : 0.0f;
                const auto made = alpha * (1.0f - behind) * s + alpha * behind * blended (picture.blend, u, s) + (1.0f - alpha) * behind * u;
                under[c] = (juce::uint8) (made * 255.0f + 0.5f);
            }

            under[3] = (juce::uint8) ((alpha + behind - alpha * behind) * 255.0f + 0.5f);
        }
    }
}

class PictureDrawing : public PortraitDrawing
{
public:
    PictureDrawing (const juce::File& zipFile, const juce::String& folder) : file (zipFile)
    {
        for (const auto& entry : zip::readEntries (file))
        {
            if (entry.isDirectory || zip::isMacMetadata (entry.path) || ! entry.path.startsWith (folder))
                continue;

            const auto inside = zip::partsOf (entry.path.substring (folder.length()));

            if (inside.size() == 1 && inside[0].equalsIgnoreCase ("preset.ini"))
                preset = readPreset (textOf (entry));
            else if (inside.size() == 2)
                files[inside[0]].push_back ({ inside[1], entry });
        }

        for (auto& [part, list] : files)
            std::sort (list.begin(), list.end(), [] (const auto& a, const auto& b) { return a.name.compareNatural (b.name) < 0; });

        guessed.mouthGroup = addGroup (pictureparts::mouth());
        guessed.eyeGroup = addGroup (pictureparts::eyes());

        // From the back to the front.
        for (const auto* part : { "後3", "後2", "後1", "後", "体", "顔色" })
            addStill (behindFace, u8 (part));

        for (const auto* part : { "眉", "髪", "他1", "他2", "他3" })
            addStill (beforeFace, u8 (part));

        if (! behindFace.empty())
            size = sizes.front();
    }

    bool open()
    {
        if (size.isEmpty())
            return false;

        guessMouths();
        guessEyes();
        return guessed.look.hasMouth();
    }

    bool isApproximate (const PortraitLook&) const override
    {
        const auto isSo = [] (const auto& picture) { return picture->approximate; };
        return std::any_of (behindFace.begin(), behindFace.end(), isSo) || std::any_of (beforeFace.begin(), beforeFace.end(), isSo);
    }

    juce::Rectangle<int> getMovingArea (const PortraitLook& look) const override
    {
        juce::Rectangle<int> area;

        for (const auto part : look.mouths)
            if (const auto picture = get (part))
                area = area.getUnion (picture->area);

        for (const auto part : { look.eyesOpen, look.eyesClosed })
            if (const auto picture = get (part))
                area = area.getUnion (picture->area);

        return area.getIntersection (size);
    }

    juce::Image paint (const PortraitLook& look, MouthShape mouth, bool eyesClosed, juce::Rectangle<int> area) const override
    {
        juce::Image result (juce::Image::ARGB, area.getWidth(), area.getHeight(), true, juce::SoftwareImageType());
        const juce::Image::BitmapData to (result, juce::Image::BitmapData::readWrite);

        for (const auto& picture : behindFace)
            paintOver (to, area, *picture);

        for (const auto part : { look.mouths[(size_t) mouth], eyesClosed && look.eyesClosed >= 0 ? look.eyesClosed : look.eyesOpen })
            if (const auto picture = get (part))
                paintOver (to, area, *picture);

        for (const auto& picture : beforeFace)
            paintOver (to, area, *picture);

        return result;
    }

private:
    struct File
    {
        juce::String name;
        zip::Entry entry;
    };

    static std::map<juce::String, juce::String> readPreset (const juce::String& text)
    {
        std::map<juce::String, juce::String> values;
        int sections = 0;

        // The first look in it is the character as it is.
        for (const auto& line : juce::StringArray::fromLines (text))
        {
            if (line.trimStart().startsWithChar ('[') && ++sections > 1)
                break;

            if (line.containsChar ('='))
                values[line.upToFirstOccurrenceOf ("=", false, false).trim()] = line.fromFirstOccurrenceOf ("=", false, false).trim();
        }

        return values;
    }

    juce::String textOf (const zip::Entry& entry) const
    {
        const auto bytes = zip::readEntry (file, entry, 1 << 20);
        return bytes ? text::decode (bytes->getData(), bytes->getSize()) : juce::String();
    }

    // A file of a part's folder, whatever the case its ending is in.
    const File* find (const juce::String& part, const juce::String& name) const
    {
        const auto list = files.find (part);

        if (list != files.end())
            for (const auto& each : list->second)
                if (each.name.equalsIgnoreCase (name))
                    return &each;

        return nullptr;
    }

    std::optional<Picture> read (const juce::String& part, const File& each) const
    {
        const auto bytes = zip::readEntry (file, each.entry, mostBytes);

        if (! bytes || bytes->getSize() < 24)
            return {};

        // Its size stands where every PNG has it, and is looked at before
        // room is made for that many pixels.
        const auto* header = static_cast<const juce::uint8*> (bytes->getData());
        const auto width = (juce::int64) juce::ByteOrder::bigEndianInt (header + 16);
        const auto height = (juce::int64) juce::ByteOrder::bigEndianInt (header + 20);

        if (header[1] != 'P' || width <= 0 || height <= 0 || width > 30000 || height > 30000 || width * height > mostPixels)
            return {};

        juce::MemoryInputStream in (*bytes, false);
        auto whole = juce::PNGImageFormat().decodeImage (in);

        if (! whole.isValid())
            return {};

        whole = juce::SoftwareImageType().convert (whole.convertedToFormat (juce::Image::ARGB));
        const auto painted = getOpaqueBounds (whole);

        Picture picture;
        picture.image = painted.isEmpty() ? juce::Image() : whole.getClippedImage (painted).createCopy();
        sizes.push_back (whole.getBounds());

        // One of another size than the rest is put in the middle.
        const auto middle = sizes.front().getCentre() - whole.getBounds().getCentre();
        picture.area = painted + middle;

        if (const auto* ini = find (part, each.name.upToLastOccurrenceOf (".", false, false) + ".ini"))
        {
            for (const auto& line : juce::StringArray::fromLines (textOf (ini->entry)))
            {
                const auto key = line.upToFirstOccurrenceOf ("=", false, false).trim();
                const auto value = line.fromFirstOccurrenceOf ("=", false, false).trim();

                if (key.equalsIgnoreCase ("opacity"))
                {
                    const auto opacity = value.getFloatValue();
                    picture.opacity = std::isfinite (opacity) ? juce::jlimit (0.0f, 1.0f, opacity) : 1.0f;
                }
                else if (key.equalsIgnoreCase ("blend"))
                {
                    const auto number = value.getIntValue();
                    picture.approximate = ! juce::isPositiveAndNotGreaterThan (number, (int) Blend::darken);
                    picture.blend = picture.approximate ? Blend::normal : (Blend) number;
                }
            }
        }

        return picture;
    }

    // The name a part looks like at first: the preset's, or the plain one.
    juce::String getFirstName (const juce::String& part) const
    {
        if (const auto chosen = preset.find (part); chosen != preset.end())
            if (const auto name = chosen->second.upToLastOccurrenceOf (".", false, false); find (part, name + ".png") != nullptr)
                return name;

        for (const auto* name : { "デフォルト", "普通", "通常" })
            if (find (part, u8 (name) + ".png") != nullptr)
                return u8 (name);

        for (const auto& each : files.at (part))
            if (each.name.endsWithIgnoreCase (".png"))
                return each.name.dropLastCharacters (4);

        return {};
    }

    void addStill (std::vector<std::shared_ptr<const Picture>>& to, const juce::String& key)
    {
        // 他1 to 他3 are three from the folder 他.
        const auto part = key.trimCharactersAtEnd ("123");

        if (files.find (part) == files.end())
            return;

        const File* chosen = nullptr;

        // What a face can do without -- a blush, a drop of sweat -- only when
        // the preset puts it there.
        if (const auto named = preset.find (key); named != preset.end())
            chosen = find (part, named->second);
        else if (part == key && key != u8 ("顔色"))
            chosen = find (part, getFirstName (part) + ".png");

        if (chosen != nullptr)
            if (auto picture = read (part, *chosen))
                to.push_back (std::make_shared<const Picture> (std::move (*picture)));
    }

    int addGroup (const juce::String& part)
    {
        const auto group = (int) parts.size();
        parts.push_back ({ part, -1, true });
        partFiles.push_back (nullptr);

        if (const auto list = files.find (part); list != files.end())
        {
            for (const auto& each : list->second)
            {
                if (! each.name.endsWithIgnoreCase (".png"))
                    continue;

                parts.push_back ({ each.name.dropLastCharacters (4), group, false });
                partFiles.push_back (&each);
            }
        }

        return group;
    }

    // Read when it is first wanted, and kept: most of a character's mouths
    // are never sung.
    std::shared_ptr<const Picture> get (int part) const
    {
        if (! juce::isPositiveAndBelow (part, (int) parts.size()) || partFiles[(size_t) part] == nullptr)
            return {};

        if (const auto known = pictures.find (part); known != pictures.end())
            return known->second;

        auto picture = read (parts[(size_t) parts[(size_t) part].parent].name, *partFiles[(size_t) part]);
        return pictures[part] = picture ? std::make_shared<const Picture> (std::move (*picture)) : nullptr;
    }

    int findPart (int group, const juce::String& name) const
    {
        for (int i = 0; i < (int) parts.size(); ++i)
            if (parts[(size_t) i].parent == group && parts[(size_t) i].name.equalsIgnoreCase (name))
                return i;

        return -1;
    }

    // `name`, `name.0`, `name.1`...: one opening or shutting, shut first.
    // Which end is which differs between characters, so by the pictures.
    std::vector<int> getStages (int group, const juce::String& name) const
    {
        std::vector<std::pair<int, int>> byHeight;

        for (int i = 0; i < (int) parts.size(); ++i)
        {
            const auto& part = parts[(size_t) i];

            if (part.parent != group || ! part.name.startsWithIgnoreCase (name))
                continue;

            const auto rest = part.name.substring (name.length());

            if (rest.isNotEmpty() && ! (rest.startsWithChar ('.') && rest.length() > 1 && rest.substring (1).containsOnly ("0123456789")))
                continue;

            if (const auto picture = get (i))
                byHeight.emplace_back (picture->area.getHeight(), i);
        }

        std::stable_sort (byHeight.begin(), byHeight.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });

        // The plain one is the same picture as one of the numbered.
        std::vector<int> stages;

        for (const auto& [height, i] : byHeight)
            if (stages.empty() || ! isSamePicture (stages.back(), i))
                stages.push_back (i);

        return stages;
    }

    bool isSamePicture (int a, int b) const
    {
        const auto first = get (a), second = get (b);

        // One with nothing on it has no pixels to look at.
        if (first->area.isEmpty() || second->area.isEmpty())
            return first->area.isEmpty() && second->area.isEmpty();

        if (first->area != second->area)
            return false;

        const juce::Image::BitmapData one (first->image, juce::Image::BitmapData::readOnly), other (second->image, juce::Image::BitmapData::readOnly);

        for (int y = 0; y < one.height; ++y)
            if (! std::equal (one.getLinePointer (y), one.getLinePointer (y) + one.width * 4, other.getLinePointer (y)))
                return false;

        return true;
    }

    guess::Outline outlineOf (int part) const
    {
        const auto picture = get (part);

        if (picture == nullptr || picture->area.isEmpty())
            return {};

        const juce::Image::BitmapData pixels (picture->image, juce::Image::BitmapData::readOnly);
        int painted = 0;

        for (int y = 0; y < pixels.height; ++y)
            for (int x = 0; x < pixels.width; ++x)
                painted += pixels.getPixelPointer (x, y)[3] > 127 ? 1 : 0;

        return { pixels.width, pixels.height, (float) painted / (float) (pixels.width * pixels.height) };
    }

    // The five vowels of a mouth drawn with them: name.a, name.i...
    std::array<int, 5> getVowels (const juce::String& name) const
    {
        std::array<int, 5> vowels {};

        for (size_t v = 0; v < vowels.size(); ++v)
            vowels[v] = findPart (guessed.mouthGroup, name + "." + juce::String::charToString ("aiueo"[v]));

        return vowels;
    }

    void guessMouths()
    {
        auto name = getFirstName (pictureparts::mouth());

        // With nothing to say which is the character's own, one that has the vowels.
        if (preset.find (pictureparts::mouth()) == preset.end())
        {
            for (const auto& part : parts)
            {
                if (part.parent != guessed.mouthGroup || ! part.name.endsWithIgnoreCase (".a"))
                    continue;

                const auto stem = part.name.dropLastCharacters (2);
                const auto vowels = getVowels (stem);

                if (std::count (vowels.begin(), vowels.end(), -1) == 0)
                {
                    name = stem;
                    break;
                }
            }
        }

        const auto vowels = getVowels (name);
        std::copy (vowels.begin(), vowels.end(), guessed.look.mouths.begin());

        if (const auto stages = getStages (guessed.mouthGroup, name); stages.size() > 1)
        {
            guess::fillByStages (guessed.look, stages);
            return;
        }

        // A mouth that does not move by itself: from all of them, as a drawing's.
        std::vector<int> all;

        for (int i = 0; i < (int) parts.size(); ++i)
        {
            if (parts[(size_t) i].parent != guessed.mouthGroup)
                continue;

            all.push_back (i);

            if (const auto vowel = guess::vowelNamed (guess::plainName (parts[(size_t) i].name)))
                if (guessed.look.mouths[(size_t) *vowel] < 0)
                    guessed.look.mouths[(size_t) *vowel] = i;
        }

        guess::fillByOutline (guessed.look, all, parts, [this] (int i) { return outlineOf (i); });
    }

    void guessEyes()
    {
        const auto name = getFirstName (pictureparts::eyes());

        if (const auto stages = getStages (guessed.eyeGroup, name); ! stages.empty())
        {
            guessed.look.eyesOpen = stages.back();

            if (stages.size() > 1)
                guessed.look.eyesClosed = stages.front();
        }

        if (guessed.look.eyesClosed >= 0)
            return;

        for (int i = 0, bestRank = 100; i < (int) parts.size(); ++i)
        {
            if (parts[(size_t) i].parent != guessed.eyeGroup)
                continue;

            if (const auto rank = guess::closedEyesRank (guess::plainName (parts[(size_t) i].name)); rank >= 0 && rank < bestRank)
            {
                guessed.look.eyesClosed = i;
                bestRank = rank;
            }
        }
    }

    juce::File file;
    std::map<juce::String, std::vector<File>> files;             // by part
    std::map<juce::String, juce::String> preset;
    std::vector<const File*> partFiles;                          // for each of parts
    std::vector<std::shared_ptr<const Picture>> behindFace, beforeFace;
    mutable std::map<int, std::shared_ptr<const Picture>> pictures;
    mutable std::vector<juce::Rectangle<int>> sizes;             // of the pictures read; the first is the character's
};

} // namespace

juce::Rectangle<int> getOpaqueBounds (const juce::Image& argb)
{
    const juce::Image::BitmapData pixels (argb, juce::Image::BitmapData::readOnly);
    int left = pixels.width, right = 0, top = pixels.height, bottom = 0;

    for (int y = 0; y < pixels.height; ++y)
    {
        const auto* line = pixels.getLinePointer (y);

        for (int x = 0; x < pixels.width; ++x)
        {
            if (line[x * 4 + 3] != 0)
            {
                left = juce::jmin (left, x);
                right = juce::jmax (right, x + 1);
                top = juce::jmin (top, y);
                bottom = y + 1;
            }
        }
    }

    return left < right ? juce::Rectangle<int>::leftTopRightBottom (left, top, right, bottom) : juce::Rectangle<int>();
}

std::unique_ptr<PortraitDrawing> openPictures (const juce::File& file, const juce::String& folder, PortraitDrawing::Problem& problem)
{
    auto drawing = std::make_unique<PictureDrawing> (file, folder);

    if (drawing->open())
        return drawing;

    problem = PortraitDrawing::Problem::cannotRead;
    return {};
}

} // namespace carve::visual

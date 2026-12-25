#include "ShortPortrait.h"

#include <algorithm>
#include <cmath>

#include "AppSettings.h"

namespace carve::app
{

namespace
{
    constexpr const char* chosenKey = "shortVideoPortrait";
    constexpr const char* infoName = "portrait.json";

    juce::var toVar (const visual::PortraitLook& look)
    {
        juce::Array<juce::var> numbers;

        for (const auto part : look.mouths)
            numbers.add (part);

        numbers.add (look.eyesOpen);
        numbers.add (look.eyesClosed);
        return numbers;
    }

    visual::PortraitLook lookFrom (const juce::var& numbers)
    {
        visual::PortraitLook look;
        const auto at = [&numbers] (int i) { return i < numbers.size() ? (int) numbers[i] : -1; };

        for (int i = 0; i < visual::numMouthShapes; ++i)
            look.mouths[(size_t) i] = at (i);

        look.eyesOpen = at (visual::numMouthShapes);
        look.eyesClosed = at (visual::numMouthShapes + 1);
        return look;
    }

    // The copy is never changed, so a part's number stays its own; a .json
    // that was is still not to be believed.
    visual::PortraitLook onlyParts (visual::PortraitLook look, const visual::PortraitDrawing& drawing)
    {
        const auto check = [count = (int) drawing.getParts().size()] (int& part)
        {
            if (! juce::isPositiveAndBelow (part, count))
                part = -1;
        };

        for (auto& part : look.mouths)
            check (part);

        check (look.eyesOpen);
        check (look.eyesClosed);
        return look;
    }

    float within (double value, float low, float high, float otherwise)
    {
        return std::isfinite (value) ? juce::jlimit (low, high, (float) value) : otherwise;
    }
}

ShortPortrait::ShortPortrait() = default;

ShortPortrait::~ShortPortrait()
{
    alive.reset();
    thread.removeAllJobs (true, 20000);
}

juce::File ShortPortrait::getFolder()
{
    return AppSettings::getFolder().getChildFile ("Portraits");
}

std::vector<ShortPortrait::Kept> ShortPortrait::readAll()
{
    std::vector<Kept> found;

    for (const auto& folder : getFolder().findChildFiles (juce::File::findDirectories, false))
    {
        const auto info = juce::JSON::parse (folder.getChildFile (infoName));
        const auto fileName = info["file"].toString();

        if (fileName.isEmpty() || fileName != juce::File::createLegalFileName (fileName))
            continue;

        Kept kept;
        kept.id = folder.getFileName();
        kept.file = folder.getChildFile (fileName);
        kept.source.kind = info["kind"].toString() == "pictures" ? visual::PortraitSource::Kind::pictures : visual::PortraitSource::Kind::layers;
        kept.source.path = info["path"].toString();
        kept.source.name = kept.name = info["name"].toString();
        kept.credit = info["credit"].toString();
        kept.look = lookFrom (info["look"]);
        kept.size = within (info["size"], visual::ShortVideo::smallestPortrait, visual::ShortVideo::largestPortrait, kept.size);
        kept.position = within (info["position"], 0.0f, 1.0f, kept.position);

        if (kept.file.existsAsFile())
            found.push_back (std::move (kept));
    }

    std::sort (found.begin(), found.end(), [] (const auto& a, const auto& b) { return a.name.compareNatural (b.name) < 0; });
    return found;
}

bool ShortPortrait::write (const Kept& kept)
{
    auto* info = new juce::DynamicObject();
    const juce::var holder (info);
    info->setProperty ("file", kept.file.getFileName());
    info->setProperty ("kind", kept.source.kind == visual::PortraitSource::Kind::pictures ? "pictures" : "layers");
    info->setProperty ("path", kept.source.path);
    info->setProperty ("name", kept.name);
    info->setProperty ("credit", kept.credit);
    info->setProperty ("look", toVar (kept.look));
    info->setProperty ("size", kept.size);
    info->setProperty ("position", kept.position);
    return kept.file.getSiblingFile (infoName).replaceWithText (juce::JSON::toString (holder));
}

juce::String ShortPortrait::describe (visual::PortraitDrawing::Problem problem, const juce::String& fileName)
{
    using Problem = visual::PortraitDrawing::Problem;

    const auto words = [problem]
    {
        switch (problem)
        {
            case Problem::tooLarge:     return TRANS ("The drawing in <file> is too large to read.");
            case Problem::notRgb8:      return TRANS ("Only drawings in RGB with 8 bits a channel can be read, and <file> is another kind.");
            case Problem::noLayers:     return TRANS ("The drawing in <file> has no layers, so there is no mouth to move.");
            case Problem::none:
            case Problem::cannotRead:   break;
        }

        return TRANS ("Could not read the character in <file>.");
    }();

    return words.replace ("<file>", fileName);
}

ShortPortrait::Opened ShortPortrait::open (const Kept& kept, visual::PortraitDrawing::Problem& problem)
{
    Opened result;
    result.drawing = visual::PortraitDrawing::open (kept.file, kept.source, problem);

    if (result.drawing == nullptr)
        return {};

    const auto look = onlyParts (kept.look, *result.drawing);
    result.picture = std::make_shared<const visual::PortraitPicture> (*result.drawing, look);
    result.approximate = result.drawing->isApproximate (look);
    result.notes = visual::findPortraitNotes (kept.file);

    if (! result.picture->isValid())
    {
        problem = visual::PortraitDrawing::Problem::cannotRead;
        return {};
    }

    return result;
}

void ShortPortrait::run (std::function<std::function<void()>()> work)
{
    ++numJobs;
    changed();

    thread.addJob ([this, work = std::move (work), stillThere = std::weak_ptr<bool> (alive)]
    {
        auto finish = work();

        juce::MessageManager::callAsync ([this, stillThere, finish = std::move (finish)]
        {
            if (stillThere.expired())
                return;

            --numJobs;

            if (finish != nullptr)
                finish();

            changed();
        });
    });
}

void ShortPortrait::changed()
{
    if (onChange != nullptr)
        onChange();
}

void ShortPortrait::problem (const juce::String& words)
{
    if (onProblem != nullptr)
        onProblem (words);
}

const ShortPortrait::Kept* ShortPortrait::getChosen() const
{
    return const_cast<ShortPortrait*> (this)->findChosen();
}

ShortPortrait::Kept* ShortPortrait::findChosen()
{
    const auto found = std::find_if (all.begin(), all.end(), [this] (const auto& kept) { return kept.id == chosenId; });
    return found != all.end() ? &*found : nullptr;
}

void ShortPortrait::openLast()
{
    if (std::exchange (openedLast, true))
        return;

    all = readAll();
    chosenId = AppSettings::get().getValue (chosenKey);

    if (getChosen() != nullptr)
        openChosen();
}

void ShortPortrait::choose (const juce::String& id)
{
    chosenId = id;
    AppSettings::get().setValue (chosenKey, id);
    openChosen();
}

void ShortPortrait::openChosen()
{
    opened = {};
    forVideo.reset();
    const auto number = ++latest;

    const auto* chosen = getChosen();

    if (chosen == nullptr)
    {
        changed();
        return;
    }

    run ([this, kept = *chosen, number]() -> std::function<void()>
    {
        auto why = visual::PortraitDrawing::Problem::none;
        auto result = open (kept, why);

        return [this, result = std::move (result), why, number, name = kept.file.getFileName()]
        {
            if (number != latest)
                return;

            opened = result;

            if (opened.picture == nullptr)
            {
                // Not in use, then; still in the list, to try again or to
                // take off it.
                chosenId.clear();
                problem (describe (why, name));
            }
        };
    });
}

void ShortPortrait::remove (const juce::String& id)
{
    const auto found = std::find_if (all.begin(), all.end(), [&id] (const auto& kept) { return kept.id == id; });

    if (found == all.end())
        return;

    const auto folder = found->file.getParentDirectory();
    all.erase (found);

    if (chosenId == id)
        choose ({});

    // On the thread, after whatever it may still be reading from it.
    run ([folder]() -> std::function<void()>
    {
        folder.deleteRecursively();
        return {};
    });
}

void ShortPortrait::look (const juce::File& file, std::function<void (std::vector<visual::PortraitSource>)> found)
{
    run ([this, file, found = std::move (found)]() -> std::function<void()>
    {
        auto sources = visual::findPortraits (file);

        return [this, sources = std::move (sources), found, name = file.getFileName()]
        {
            if (sources.empty())
                problem (TRANS ("There is no character to use in <file>. It needs a PSD drawing in layers, or picture folders made for YMM4, in a zip or alone.")
                             .replace ("<file>", name));
            else
                found (sources);
        };
    });
}

void ShortPortrait::add (const juce::File& file, const visual::PortraitSource& source, std::function<void()> done)
{
    for (const auto& kept : all)
    {
        if (kept.source.path == source.path && kept.source.kind == source.kind && kept.source.name == source.name
             && kept.file.getSize() == file.getSize() && kept.file.hasIdenticalContentTo (file))
        {
            choose (kept.id);
            run ([done]() -> std::function<void()> { return done; });
            return;
        }
    }

    const auto number = ++latest;

    run ([this, file, source, number, done = std::move (done)]() -> std::function<void()>
    {
        Kept kept;
        kept.id = juce::Uuid().toString();
        kept.source = source;
        kept.name = kept.credit = source.name;

        const auto folder = getFolder().getChildFile (kept.id);
        const auto extension = file.getFileExtension().toLowerCase();
        kept.file = folder.getChildFile ("portrait" + extension);

        if (folder.createDirectory().failed() || ! file.copyFileTo (kept.file))
        {
            folder.deleteRecursively();
            return [this, name = file.getFileName()]
            {
                problem (TRANS ("Could not keep a copy of <file>. Is there room left on this device?").replace ("<file>", name));
            };
        }

        // From the copy: what is not drawn yet is read later, from where it
        // was opened.
        auto why = visual::PortraitDrawing::Problem::none;
        const auto drawing = visual::PortraitDrawing::open (kept.file, source, why);
        Opened result;

        if (drawing != nullptr)
        {
            kept.look = drawing->getGuess().look;
            result = open (kept, why);
        }

        if (result.picture == nullptr || ! write (kept))
        {
            folder.deleteRecursively();
            return [this, words = describe (why, file.getFileName())] { problem (words); };
        }

        return [this, kept, result = std::move (result), number, done]
        {
            all.push_back (kept);

            if (number != latest)
                return;

            chosenId = kept.id;
            AppSettings::get().setValue (chosenKey, kept.id);
            opened = result;
            forVideo.reset();

            if (done != nullptr)
                done();
        };
    });
}

void ShortPortrait::setLook (const visual::PortraitLook& look)
{
    auto* chosen = findChosen();

    if (chosen == nullptr || opened.drawing == nullptr || chosen->look == look)
        return;

    chosen->look = onlyParts (look, *opened.drawing);
    write (*chosen);

    const auto number = ++latest;

    run ([this, drawing = opened.drawing, wanted = chosen->look, number]() -> std::function<void()>
    {
        auto picture = std::make_shared<const visual::PortraitPicture> (*drawing, wanted);
        const auto approximate = drawing->isApproximate (wanted);

        return [this, picture, approximate, number]
        {
            if (number != latest || ! picture->isValid())
                return;

            opened.picture = picture;
            opened.approximate = approximate;
            forVideo.reset();
        };
    });
}

void ShortPortrait::setPlace (float size, float position)
{
    if (auto* chosen = findChosen())
    {
        chosen->size = size;
        chosen->position = position;
        write (*chosen);
        changed();
    }
}

void ShortPortrait::setCredit (const juce::String& credit)
{
    if (auto* chosen = findChosen(); chosen != nullptr && chosen->credit != credit)
    {
        chosen->credit = credit;
        write (*chosen);
    }
}

std::shared_ptr<const visual::PortraitPicture> ShortPortrait::getPictureForVideo (visual::VideoSize size) const
{
    const auto* chosen = getChosen();

    if (chosen == nullptr || opened.picture == nullptr)
        return {};

    if (const auto height = juce::roundToInt (chosen->size * (float) size.height); forVideo == nullptr || height != forVideoHeight)
    {
        forVideo = std::make_shared<const visual::PortraitPicture> (opened.picture->shrunkTo (height));
        forVideoHeight = height;
    }

    return forVideo;
}

} // namespace carve::app

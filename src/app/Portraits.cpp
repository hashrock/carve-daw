#include "Portraits.h"

#include <algorithm>
#include <cmath>
#include <set>

#include <juce_cryptography/juce_cryptography.h>

#include "AppSettings.h"
#include "Localisation.h"
#include "visual/PortraitShelf.h"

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

    // On the thread, which is waited for as the app quits.
    std::vector<juce::File> listCharacterFiles (const juce::File& folder)
    {
        std::vector<juce::File> files;
        const auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();

        for (const auto& entry : juce::RangedDirectoryIterator (folder, true, "*", juce::File::findFiles))
        {
            if (job != nullptr && job->shouldExit())
                break;

            if (entry.getFile().hasFileExtension ("zip;psd;psb"))
                files.push_back (entry.getFile());
        }

        return files;
    }

    float within (double value, float low, float high, float otherwise)
    {
        return std::isfinite (value) ? juce::jlimit (low, high, (float) value) : otherwise;
    }
}

model::VisualLook::Portrait Portraits::Kept::getReference() const
{
    return { hash, source.path, fileName, name, file.getSize() };
}

Portraits::Portraits() : all (readAll())
{
    announceKnown();
}

Portraits::~Portraits()
{
    alive.reset();
    thread.removeAllJobs (true, 20000);
}

juce::File Portraits::getFolder()
{
    return AppSettings::getFolder().getChildFile ("Portraits");
}

std::vector<Portraits::Kept> Portraits::readAll()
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
        kept.size = within (info["size"], model::VisualLook::smallestPortrait, model::VisualLook::largestPortrait, kept.size);
        kept.position = within (info["position"], 0.0f, 1.0f, kept.position);
        kept.down = within (info["down"], 0.0f, 1.0f, kept.down);

        if (! kept.file.existsAsFile())
            continue;

        kept.fileName = info["fileName"].toString();
        kept.hash = info["hash"].toString();

        // Kept by a build from before songs named them.
        if (kept.hash.isEmpty() || kept.fileName.isEmpty())
        {
            kept.hash = juce::SHA256 (kept.file).toHexString();
            kept.fileName = kept.name + kept.file.getFileExtension();
            write (kept);
        }

        found.push_back (std::move (kept));
    }

    std::sort (found.begin(), found.end(), [] (const auto& a, const auto& b) { return a.name.compareNatural (b.name) < 0; });
    return found;
}

bool Portraits::write (const Kept& kept)
{
    auto* info = new juce::DynamicObject();
    const juce::var holder (info);
    info->setProperty ("file", kept.file.getFileName());
    info->setProperty ("fileName", kept.fileName);
    info->setProperty ("hash", kept.hash);
    info->setProperty ("kind", kept.source.kind == visual::PortraitSource::Kind::pictures ? "pictures" : "layers");
    info->setProperty ("path", kept.source.path);
    info->setProperty ("name", kept.name);
    info->setProperty ("credit", kept.credit);
    info->setProperty ("look", toVar (kept.look));
    info->setProperty ("size", kept.size);
    info->setProperty ("position", kept.position);
    info->setProperty ("down", kept.down);
    return kept.file.getSiblingFile (infoName).replaceWithText (juce::JSON::toString (holder));
}

juce::String Portraits::describe (visual::PortraitDrawing::Problem problem, const juce::String& fileName)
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

Portraits::Opened Portraits::open (const Kept& kept, visual::PortraitDrawing::Problem& problem)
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

void Portraits::run (std::function<std::function<void()>()> work)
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

void Portraits::changed()
{
    listeners.call ([] (Listener& l) { l.portraitsChanged(); });
}

void Portraits::announceKnown() const
{
    std::set<juce::String> keys;

    for (const auto& kept : all)
        keys.insert (kept.getReference().getKey());

    visual::getSharedPortraitShelf().setKnown (std::move (keys));
}

const Portraits::Kept* Portraits::find (const juce::String& id) const
{
    const auto found = std::find_if (all.begin(), all.end(), [&id] (const auto& kept) { return kept.id == id; });
    return found != all.end() ? &*found : nullptr;
}

const Portraits::Kept* Portraits::find (const model::VisualLook::Portrait& reference) const
{
    if (reference.isEmpty())
        return nullptr;

    const auto found = std::find_if (all.begin(), all.end(), [&reference] (const auto& kept)
    {
        return kept.hash == reference.hash && kept.source.path == reference.path;
    });
    return found != all.end() ? &*found : nullptr;
}

Portraits::Kept* Portraits::findKept (const juce::String& id)
{
    return const_cast<Kept*> (find (id));
}

const Portraits::Kept* Portraits::getUsual() const
{
    return find (AppSettings::get().getValue (chosenKey));
}

void Portraits::setUsual (const juce::String& id)
{
    AppSettings::get().setValue (chosenKey, id);
}

const Portraits::Opened* Portraits::getOpened (const juce::String& id) const
{
    const auto state = states.find (id);
    return state != states.end() && state->second.opened.picture != nullptr ? &state->second.opened : nullptr;
}

juce::String Portraits::getProblem (const juce::String& id) const
{
    const auto state = states.find (id);
    return state != states.end() ? state->second.problem : juce::String();
}

void Portraits::finishOpening (const juce::String& id, Opened opened)
{
    const auto* kept = find (id);

    if (kept == nullptr)
        return;   // taken off the list meanwhile

    visual::getSharedPortraitShelf().put (kept->getReference().getKey(), opened.picture);
    auto& state = states[id];
    state.wanted = true;
    state.problem.clear();
    state.opened = std::move (opened);
}

void Portraits::want (const juce::String& id)
{
    const auto* kept = find (id);

    // Once: one that cannot be read is not tried again at every look.
    if (kept == nullptr || std::exchange (states[id].wanted, true))
        return;

    run ([this, copy = *kept, number = ++states[id].latest]() -> std::function<void()>
    {
        auto why = visual::PortraitDrawing::Problem::none;
        auto result = open (copy, why);

        return [this, result = std::move (result), why, number, id = copy.id, name = copy.fileName]
        {
            if (number != states[id].latest)
                return;

            if (result.picture != nullptr)
                finishOpening (id, result);
            else
                states[id].problem = describe (why, name);
        };
    });
}

void Portraits::wantAllOf (const model::Song& song)
{
    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (const auto* kept = find (model::VisualLook (clip.state).getPortrait()))
            want (juce::String (kept->id));
}

bool Portraits::isReading (const model::Song& song) const
{
    const auto clips = song.getPlaylist().getVisualClips();
    return std::any_of (clips.begin(), clips.end(), [this] (const auto& clip)
    {
        const auto* kept = find (model::VisualLook (clip.state).getPortrait());
        return kept != nullptr && getOpened (kept->id) == nullptr && getProblem (kept->id).isEmpty();
    });
}

void Portraits::letGoOfAllBut (const model::Song& song)
{
    std::set<juce::String> used;

    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (const auto* kept = find (model::VisualLook (clip.state).getPortrait()))
            used.insert (kept->id);

    for (const auto& kept : all)
        if (! used.contains (kept.id) && states.erase (kept.id) > 0)
            visual::getSharedPortraitShelf().remove (kept.getReference().getKey());
}

juce::StringArray Portraits::getCredits (const model::Song& song) const
{
    juce::StringArray credits;

    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (const auto* kept = find (model::VisualLook (clip.state).getPortrait()); kept != nullptr && kept->credit.trim().isNotEmpty())
            credits.addIfNotAlreadyThere (kept->credit.trim());

    return credits;
}

void Portraits::remove (const juce::String& id)
{
    const auto* kept = find (id);

    if (kept == nullptr)
        return;

    const auto folder = kept->file.getParentDirectory();
    visual::getSharedPortraitShelf().remove (kept->getReference().getKey());

    if (getUsual() == kept)
        setUsual ({});

    states.erase (id);
    all.erase (all.begin() + (kept - all.data()));
    announceKnown();

    // On the thread, after whatever it may still be reading from it.
    run ([folder]() -> std::function<void()>
    {
        folder.deleteRecursively();
        return {};
    });
}

void Portraits::look (const juce::File& file, std::function<void (std::vector<visual::PortraitSource>)> found, OnProblem problem)
{
    run ([file, found = std::move (found), problem = std::move (problem)]() -> std::function<void()>
    {
        auto sources = visual::findPortraits (file);

        return [sources = std::move (sources), found, problem, name = file.getFileName()]
        {
            if (! sources.empty())
                found (sources);
            else if (problem != nullptr)
                problem (TRANS ("There is no character to use in <file>. It needs a PSD drawing in layers, or picture folders made for YMM4, in a zip or alone.")
                             .replace ("<file>", name));
        };
    });
}

void Portraits::add (const juce::File& file, const visual::PortraitSource& source, std::function<void (juce::String)> done, OnProblem problem)
{
    run ([this, file, source, done = std::move (done), problem = std::move (problem)]() -> std::function<void()>
    {
        Kept kept;
        kept.id = juce::Uuid().toString();
        kept.source = source;
        kept.name = kept.credit = source.name;
        kept.fileName = file.getFileName();

        const auto folder = getFolder().getChildFile (kept.id);
        kept.file = folder.getChildFile ("portrait" + file.getFileExtension().toLowerCase());

        const auto giveUp = [folder, problem] (const juce::String& words) -> std::function<void()>
        {
            folder.deleteRecursively();
            return [problem, words]
            {
                if (problem != nullptr)
                    problem (words);
            };
        };

        if (folder.createDirectory().failed() || ! file.copyFileTo (kept.file))
            return giveUp (TRANS ("Could not keep a copy of <file>. Is there room left on this device?").replace ("<file>", kept.fileName));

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

        kept.hash = juce::SHA256 (kept.file).toHexString();

        if (result.picture == nullptr || ! write (kept))
            return giveUp (describe (why, kept.fileName));

        return [this, kept, folder, result = std::move (result), done]
        {
            auto id = kept.id;

            if (const auto* same = find (kept.getReference()))
            {
                id = same->id;
                run ([folder]() -> std::function<void()> { folder.deleteRecursively(); return {}; });

                if (getOpened (id) == nullptr)
                    want (id);
            }
            else
            {
                all.push_back (kept);
                announceKnown();
                finishOpening (id, result);
            }

            if (done != nullptr)
                done (id);
        };
    });
}

void Portraits::setLook (const juce::String& id, const visual::PortraitLook& look)
{
    auto* kept = findKept (id);
    const auto* opened = getOpened (id);

    if (kept == nullptr || opened == nullptr || kept->look == look)
        return;

    kept->look = onlyParts (look, *opened->drawing);
    write (*kept);

    run ([this, id, now = *opened, wanted = kept->look, number = ++states[id].latest]() -> std::function<void()>
    {
        auto changedLook = now;
        changedLook.picture = std::make_shared<const visual::PortraitPicture> (*now.drawing, wanted);
        changedLook.approximate = now.drawing->isApproximate (wanted);

        return [this, id, changedLook, number]
        {
            if (number == states[id].latest && changedLook.picture->isValid())
                finishOpening (id, changedLook);
        };
    });
}

void Portraits::setPlace (const juce::String& id, float size, float position, float down)
{
    if (auto* kept = findKept (id); kept != nullptr && (! juce::exactlyEqual (kept->size, size) || ! juce::exactlyEqual (kept->position, position)
                                                        || ! juce::exactlyEqual (kept->down, down)))
    {
        kept->size = size;
        kept->position = position;
        kept->down = down;
        write (*kept);
        changed();
    }
}

void Portraits::setCredit (const juce::String& id, const juce::String& credit)
{
    if (auto* kept = findKept (id); kept != nullptr && kept->credit != credit)
    {
        kept->credit = credit;
        write (*kept);
    }
}

//==============================================================================
std::vector<model::VisualClip> Portraits::findMissing (const model::Song& song) const
{
    std::vector<model::VisualClip> missing;
    std::set<juce::String> seen;

    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (const auto wanted = model::VisualLook (clip.state).getPortrait();
            ! wanted.isEmpty() && find (wanted) == nullptr && seen.insert (wanted.getKey()).second)
            missing.push_back (clip);

    return missing;
}

void Portraits::relink (const model::Song& song, const model::VisualLook::Portrait& missing, const Kept& found)
{
    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (model::VisualLook look (clip.state); look.getPortrait().getKey() == missing.getKey())
            look.setPortrait (found.getReference(), nullptr);
}

void Portraits::findInFolder (const model::Song& song, const juce::File& folder, bool onlyTheSame, std::function<void()> done)
{
    std::vector<model::VisualLook::Portrait> missing;

    for (const auto& clip : findMissing (song))
        missing.push_back (model::VisualLook (clip.state).getPortrait());

    if (missing.empty() || ! folder.isDirectory())
    {
        if (done != nullptr)
            done();

        return;
    }

    struct Found
    {
        model::VisualLook::Portrait wanted;
        juce::File file;
        visual::PortraitSource source;
    };

    run ([this, song, missing, folder, onlyTheSame, done = std::move (done)]() -> std::function<void()>
    {
        const auto files = listCharacterFiles (folder);
        std::vector<Found> found;

        for (const auto& wanted : missing)
        {
            // The very same one wherever it is, before one of its name: that
            // may be a later version.
            auto file = std::find_if (files.begin(), files.end(), [&wanted] (const auto& f)
            {
                return f.getSize() == wanted.bytes && juce::SHA256 (f).toHexString() == wanted.hash;
            });

            if (file == files.end() && ! onlyTheSame)
                file = std::find_if (files.begin(), files.end(), [&wanted] (const auto& f) { return f.getFileName() == wanted.fileName; });

            if (file == files.end())
                continue;

            const auto sources = visual::findPortraits (*file);
            const auto same = std::find_if (sources.begin(), sources.end(), [&wanted] (const auto& source) { return source.path == wanted.path; });

            // Which of several others is the user's to say (PortraitChooser).
            if (same != sources.end())
                found.push_back ({ wanted, *file, *same });
            else if (sources.size() == 1)
                found.push_back ({ wanted, *file, sources.front() });
        }

        return [this, song, found, done]
        {
            if (found.empty())
            {
                if (done != nullptr)
                    done();

                return;
            }

            const auto left = std::make_shared<int> ((int) found.size());
            const auto oneLess = [left, done]
            {
                if (--*left == 0 && done != nullptr)
                    done();
            };

            for (const auto& one : found)
                add (one.file, one.source, [this, song, wanted = one.wanted, oneLess] (const juce::String& id)
                {
                    if (const auto* kept = find (id))
                        relink (song, wanted, *kept);

                    oneLess();
                }, [oneLess] (const juce::String&) { oneLess(); });
        };
    });
}

} // namespace carve::app

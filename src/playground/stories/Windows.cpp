// The small windows: About and the third-party notices, the bounce progress,
// the missing-files list and the sound library. Each window's content is a
// component of its own (the window only wraps it), so the content is what is
// shown -- no window is opened.

#include "app/BounceProgressWindow.h"
#include "app/LegalNotices.h"
#include "app/MissingMediaWindow.h"
#include "model/VisualSampler.h"
#include "app/SoundLibraryWindow.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;

CARVE_STORY ("Windows", "About")
{
    story.add ("Default", []
    {
        return std::make_unique<AboutContent> ("Carve", "0.9.3", [] {});
    });

    story.add ("With sound credits", []
    {
        return std::make_unique<AboutContent> ("Carve", "0.9.3", [] {}, [] {});
    });

    story.add ("Long version", []
    {
        return std::make_unique<AboutContent> ("Carve", "0.10.0-beta.12 (build 20261205.1432, a3f9c2e)", [] {}, [] {});
    });
}

CARVE_STORY ("Windows", "Notices")
{
    story.add ("Third-party notices", []
    {
        return std::make_unique<NoticesContent>();
    });
}

namespace
{
    // The window's content alone: the window itself would be a window on
    // screen. The progress is fixed, so the bar is the same in every snapshot.
    std::unique_ptr<juce::Component> bounce (const juce::String& what, float progress)
    {
        using Content = BounceProgressWindow::Content;
        return std::make_unique<Content> (what, [progress] { return progress; });
    }
}

CARVE_STORY ("Windows", "BounceProgress")
{
    // juce::ProgressBar eases towards its value at 0.08% a millisecond: the
    // snapshot waits for it to get there.
    story.add ("Starting", [] { return bounce ("Drums", 0.0f); });
    story.add ("Halfway", [] { return bounce ("Lead", 0.5f); }, 800);
    story.add ("Long name", [] { return bounce ("Vocal take 3 (comped, with breaths and the second chorus doubled)", 0.8f); }, 1200);
}

namespace
{
    // A song whose sounds and clips name files that are not there.
    class MissingMediaHarness : public juce::Component
    {
    public:
        explicit MissingMediaHarness (int numMissing, bool withCharacter = false)
        {
            const juce::File gone ("/Volumes/Old Drive/Samples");
            const char* const names[] = { "kick.wav", "snare.wav", "hat closed.wav", "hat open.wav", "clap.wav",
                                          "Vocal take 3 (comped, breaths kept, second chorus doubled).wav",
                                          "bass DI.aif", "pad.flac", "riser.wav", "crash.wav", "tom low.wav",
                                          "tom high.wav" };

            auto kit = song.addGenerator ("Kit", model::Generator::drumKitType, nullptr);

            for (int i = 0; i < numMissing; ++i)
                kit.addSound (gone.getChildFile (names[(size_t) i % std::size (names)]), nullptr);

            if (withCharacter)
            {
                auto row = song.addGenerator ("Character", model::Generator::visualPortraitType, nullptr);
                model::VisualLook (song.getPlaylist().addVisualClip (row, {}, 0.0, 4.0, nullptr).state)
                    .setPortrait ({ "abc", {}, "Somebody_v1.2.zip", "Somebody" }, nullptr);
            }

            content = std::make_unique<MissingMediaComponent> (song, [] {});
            addAndMakeVisible (*content);
            setSize (content->getWidth(), content->getHeight());
        }

        void resized() override  { content->setBounds (getLocalBounds()); }

    private:
        model::Song song = model::Song::create ("Playground");
        std::unique_ptr<MissingMediaComponent> content;
    };
}

CARVE_STORY ("Windows", "MissingMedia")
{
    story.add ("One file", [] { return std::make_unique<MissingMediaHarness> (1); });
    story.add ("Several", [] { return std::make_unique<MissingMediaHarness> (6); });
    story.add ("Many (scrolls)", [] { return std::make_unique<MissingMediaHarness> (12); });
    story.add ("And a character", [] { return std::make_unique<MissingMediaHarness> (1, true); });
}

namespace
{
    // A library rooted in a temporary folder, its list read from a file
    // there rather than from the server: library.json as the server would
    // send it, and some packs "installed" as folders with a pack.json.
    juce::String packJson (const char* id, const char* kind, const char* name, const char* nameEn,
                           const char* author, juce::int64 size)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", id);
        o->setProperty ("kind", kind);
        o->setProperty ("name", juce::String::fromUTF8 (name));
        o->setProperty ("nameEn", nameEn);
        o->setProperty ("version", "1.2.0");
        o->setProperty ("author", juce::String::fromUTF8 (author));
        o->setProperty ("homepage", "https://example.com/" + juce::String (id));
        o->setProperty ("description", juce::String::fromUTF8 (
            "A clear, bright voice recorded at 44.1 kHz, CV and VCV. "
            "Good for pop; sings English lyrics through the arpasing aliases."));
        o->setProperty ("licenseSummary", "Free for any use, credit required. Redistribution allowed unchanged.");
        o->setProperty ("credit", juce::String::fromUTF8 (author));
        o->setProperty ("entry", juce::String (kind) == "soundfont" ? juce::String (id) + ".sf2" : juce::String (id));
        o->setProperty ("url", "https://example.com/" + juce::String (id) + ".zip");
        o->setProperty ("size", size);
        o->setProperty ("installedSize", size * 2);
        o->setProperty ("sha256", juce::String::repeatedString ("0", 64));
        return juce::JSON::toString (juce::var (o), true);
    }

    struct LibraryOptions
    {
        bool listed = true;        // the list file is there (else: offline)
        int installed = 2;         // the first n packs have a folder
        bool empty = false;        // a list with no packs in it
    };

    class SoundLibraryHarness : public juce::Component
    {
    public:
        explicit SoundLibraryHarness (LibraryOptions options)
            : root (juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getChildFile ("carve-playground-library")
                        .getNonexistentChildFile ("root", "", false))
        {
            root.createDirectory();

            const juce::String packs[] = {
                packJson ("adachi-rei", "voicebank", "足立レイ", "Adachi Rei", "名無し工房", 62'300'000),
                packJson ("kasane-teto", "voicebank", "重音テト", "Kasane Teto", "線 / TWINDRILL", 180'000'000),
                packJson ("namine-ritsu", "voicebank", "波音リツ", "Namine Ritsu", "カノン", 410'000'000),
                packJson ("generaluser-gs", "soundfont", "GeneralUser GS", "GeneralUser GS", "S. Christian Collins", 31'000'000),
                packJson ("fluid-r3", "soundfont", "FluidR3 GM", "FluidR3 GM", "Frank Wen", 148'000'000),
            };

            juce::StringArray entries;

            if (! options.empty)
                for (auto& p : packs)
                    entries.add (p);

            const auto list = "{ \"schema\": 1, \"packs\": [" + entries.joinIntoString (",") + "] }";
            const auto listFile = root.getSiblingFile (root.getFileName() + "-list.json");

            if (options.listed)
                listFile.replaceWithText (list);

            for (int i = 0; i < options.installed && i < (int) std::size (packs); ++i)
            {
                const auto pack = juce::JSON::parse (packs[i]);
                const auto folder = root.getChildFile (pack["id"].toString());
                folder.createDirectory();
                folder.getChildFile ("pack.json").replaceWithText (packs[i]);
                folder.getChildFile (pack["entry"].toString()).createDirectory();
            }

            library = std::make_unique<SoundLibrary> (root, juce::URL (listFile));
            content = std::make_unique<SoundLibraryComponent> (*library, [] (SoundLibrary::Kind, const juce::File&) {});
            addAndMakeVisible (*content);
            setSize (content->getWidth(), content->getHeight());
        }

        ~SoundLibraryHarness() override
        {
            content = nullptr;
            library = nullptr;
            root.getParentDirectory().deleteRecursively();
        }

        void resized() override  { content->setBounds (getLocalBounds()); }

        SoundLibraryComponent& getContent()  { return *content; }

    private:
        juce::File root;
        std::unique_ptr<SoundLibrary> library;
        std::unique_ptr<SoundLibraryComponent> content;
    };
}

CARVE_STORY ("Windows", "SoundLibrary")
{
    story.add ("Two installed", [] { return std::make_unique<SoundLibraryHarness> (LibraryOptions {}); });
    story.add ("Nothing installed", [] { return std::make_unique<SoundLibraryHarness> (LibraryOptions { .installed = 0 }); });
    story.add ("Selected (installed)", []
    {
        auto h = std::make_unique<SoundLibraryHarness> (LibraryOptions {});
        h->getContent().select ("kasane-teto");
        return h;
    });
    story.add ("For a UST's singers", []
    {
        auto h = std::make_unique<SoundLibraryHarness> (LibraryOptions {});
        h->getContent().describeVoicebankUse = [] { return TRANS ("Sing with This (<n> parts with no voicebank)").replace ("<n>", "3"); };
        h->getContent().setVoicebanksOnly (true);
        return h;
    });
    // One pane at a time: the list, then the pack tapped.
    story.add ("Phone: list", []
    {
        auto h = std::make_unique<SoundLibraryHarness> (LibraryOptions {});
        h->setSize (390, 696);
        return h;
    });
    story.add ("Phone: a pack", []
    {
        auto h = std::make_unique<SoundLibraryHarness> (LibraryOptions {});
        h->setSize (390, 696);
        h->getContent().select ("kasane-teto");
        return h;
    });
    story.add ("Offline", [] { return std::make_unique<SoundLibraryHarness> (LibraryOptions { .listed = false, .installed = 1 }); });
    story.add ("Empty list", [] { return std::make_unique<SoundLibraryHarness> (LibraryOptions { .installed = 0, .empty = true }); });
}

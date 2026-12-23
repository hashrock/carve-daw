// The UI playground: the app's components one at a time, with made-up data,
// without the engine or a song. See docs/ui-playground.md.
//
//   carve-playground                              the window: stories down the left
//   carve-playground --list                       every story and its variants
//   carve-playground --story PhonemeBand          open on a story (its name, or Group/Name)
//   carve-playground --story Knob --variant Sizes and on one of its variants
//   carve-playground --story Knob --snapshot k.png
//                                                 write that variant as a PNG and quit,
//                                                 without opening a window
//   carve-playground --snapshot-all dir/          every variant of every story, as PNGs,
//                                                 and dir/index.html showing them all
//   --chrome      a snapshot of the whole playground (the list, the bar and
//                 the stage) rather than the story alone: what the window shows
//   --scale 1|2   pixels per point in a snapshot (default 2)
//   --lang en|ja  the language of TRANS() strings (default en); en,ja with
//                 --snapshot-all writes each variant in both, as Name.en.png
//                 and Name.ja.png
//   --accent rrggbb  the accent colour picked in Settings (default the app's orange)

#include <optional>
#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AccentColour.h"
#include "app/AppSettings.h"
#include "app/Fonts.h"
#include "app/LiveTweaksWatcher.h"
#include "app/Localisation.h"
#include "playground/Story.h"

namespace carve::playground
{

namespace
{
    const juce::Colour stageColour (0xff1e1e22);     // the app's window background
    const juce::Colour chromeColour (0xff16161a);

    // What setLanguage last chose, for the playground's menu to show.
    bool japanese = false;

    void setLanguage (const juce::String& language)
    {
        japanese = app::localisation::wantsJapanese (language);

        if (japanese)
            juce::LocalisedStrings::setCurrentMappings (
                new juce::LocalisedStrings (app::localisation::japaneseTable(), false));
        else
            juce::LocalisedStrings::setCurrentMappings (nullptr);
    }

    // The story --story names: its whole path or its name alone, ignoring case.
    int findStory (const juce::String& wanted)
    {
        const auto& stories = allStories();

        for (size_t i = 0; i < stories.size(); ++i)
            if (stories[i].getPath().equalsIgnoreCase (wanted) || stories[i].name.equalsIgnoreCase (wanted))
                return (int) i;

        return -1;
    }

    int findVariant (const Story& story, const juce::String& wanted)
    {
        for (size_t i = 0; i < story.variants.size(); ++i)
            if (story.variants[i].name.equalsIgnoreCase (wanted))
                return (int) i;

        return -1;
    }

    // `language` is empty unless the snapshots are in more than one.
    juce::String fileNameFor (const Story& story, const Variant& variant, const juce::String& language = {})
    {
        return juce::File::createLegalFileName (story.group + "-" + story.name + "-" + variant.name)
                   .replaceCharacter (' ', '_') + (language.isNotEmpty() ? "." + language : juce::String()) + ".png";
    }
}

//==============================================================================
// One variant's component, centred on the app's background with a margin
// round it. Larger than the space it is given, it is shown at its own size
// inside a scrolling viewport (see Playground).
class Stage : public juce::Component
{
public:
    static constexpr int margin = 16;

    explicit Stage (std::unique_ptr<juce::Component> c) : content (std::move (c))
    {
        setOpaque (true);

        if (content != nullptr)
        {
            addAndMakeVisible (*content);
            setSize (content->getWidth() + 2 * margin, content->getHeight() + 2 * margin);
        }
        else
        {
            setSize (200, 100);
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (stageColour);

        if (content != nullptr)
        {
            // Where the component's own bounds end: an outline for the ones
            // that do not paint all of themselves.
            g.setColour (juce::Colours::white.withAlpha (0.08f));
            g.drawRect (content->getBounds().expanded (1));
        }
    }

    void resized() override
    {
        if (content != nullptr)
            content->setTopLeftPosition ((getWidth() - content->getWidth()) / 2,
                                         juce::jmax (margin, (getHeight() - content->getHeight()) / 2));
    }

    juce::Component* getContent() const  { return content.get(); }

private:
    std::unique_ptr<juce::Component> content;
};

//==============================================================================
class Playground : public juce::Component,
                   private juce::ListBoxModel
{
public:
    Playground()
    {
        list.setModel (this);
        list.setRowHeight (26);
        list.setColour (juce::ListBox::backgroundColourId, chromeColour);
        list.setWantsKeyboardFocus (true);
        addAndMakeVisible (list);

        variantBox.onChange = [this] { showVariant (variantBox.getSelectedItemIndex()); };
        addAndMakeVisible (variantBox);

        languageBox.addItem ("English", 1);
        languageBox.addItem (juce::String::fromUTF8 ("日本語"), 2);
        languageBox.setSelectedId (japanese ? 2 : 1, juce::dontSendNotification);
        languageBox.onChange = [this]
        {
            setLanguage (languageBox.getSelectedId() == 2 ? "ja" : "en");
            showVariant (variantIndex);   // made again: most components read TRANS() once, as they are built
        };
        addAndMakeVisible (languageBox);

        rebuildButton.setTooltip ("Make the component again from its factory (Cmd+R)");
        rebuildButton.onClick = [this] { showVariant (variantIndex); };
        addAndMakeVisible (rebuildButton);

        title.setFont (juce::FontOptions (15.0f, juce::Font::bold));
        title.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8ec));
        addAndMakeVisible (title);

        sizeLabel.setFont (juce::FontOptions (13.0f));
        sizeLabel.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
        sizeLabel.setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (sizeLabel);

        viewport.setScrollBarsShown (true, true);
        addAndMakeVisible (viewport);

        setSize (1280, 800);
    }

    ~Playground() override
    {
        viewport.setViewedComponent (nullptr);
    }

    void showStory (int index, int variant = 0)
    {
        if (! juce::isPositiveAndBelow (index, (int) allStories().size()))
            return;

        storyIndex = index;
        list.selectRow (index, false, true);

        const auto& story = allStories()[(size_t) index];
        title.setText (story.getPath(), juce::dontSendNotification);

        variantBox.clear (juce::dontSendNotification);

        for (size_t i = 0; i < story.variants.size(); ++i)
            variantBox.addItem (story.variants[i].name, (int) i + 1);

        variantBox.setSelectedItemIndex (juce::jlimit (0, juce::jmax (0, (int) story.variants.size() - 1), variant),
                                         juce::dontSendNotification);
        showVariant (variantBox.getSelectedItemIndex());
    }

    void showVariant (int index)
    {
        if (! juce::isPositiveAndBelow (storyIndex, (int) allStories().size()))
            return;

        const auto& story = allStories()[(size_t) storyIndex];

        if (! juce::isPositiveAndBelow (index, (int) story.variants.size()))
            return;

        variantIndex = index;

        // The old one goes first: a variant may share something static with
        // the next (a temporary file, say).
        viewport.setViewedComponent (nullptr);
        stage = std::make_unique<Stage> (story.variants[(size_t) index].make());
        viewport.setViewedComponent (stage.get(), false);
        layoutStage();

        if (auto* c = stage->getContent())
            sizeLabel.setText (juce::String (c->getWidth()) + " x " + juce::String (c->getHeight()),
                               juce::dontSendNotification);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress ('r', juce::ModifierKeys::commandModifier, 0))
        {
            showVariant (variantIndex);
            return true;
        }

        // [ and ] step through the variants, as the list's arrows step through the stories.
        if (key.getTextCharacter() == '[' || key.getTextCharacter() == ']')
        {
            const auto n = variantBox.getNumItems();

            if (n > 0)
            {
                variantBox.setSelectedItemIndex ((variantIndex + (key.getTextCharacter() == ']' ? 1 : n - 1)) % n,
                                                 juce::sendNotificationSync);
            }

            return true;
        }

        return false;
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (chromeColour);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        list.setBounds (area.removeFromLeft (240));

        auto bar = area.removeFromTop (40).reduced (8, 6);
        title.setBounds (bar.removeFromLeft (260));
        languageBox.setBounds (bar.removeFromRight (100));
        bar.removeFromRight (6);
        rebuildButton.setBounds (bar.removeFromRight (80));
        bar.removeFromRight (6);
        variantBox.setBounds (bar.removeFromLeft (220));
        sizeLabel.setBounds (bar);

        viewport.setBounds (area);
        layoutStage();
    }

private:
    void layoutStage()
    {
        if (stage == nullptr)
            return;

        // At least the visible area, so a small component sits in the middle
        // of it; at most its own size plus the margin, so a big one scrolls.
        const auto* c = stage->getContent();
        const auto w = c != nullptr ? c->getWidth() + 2 * Stage::margin : 200;
        const auto h = c != nullptr ? c->getHeight() + 2 * Stage::margin : 100;
        stage->setSize (juce::jmax (w, viewport.getMaximumVisibleWidth()),
                        juce::jmax (h, viewport.getMaximumVisibleHeight()));
    }

    int getNumRows() override  { return (int) allStories().size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, (int) allStories().size()))
            return;

        const auto& story = allStories()[(size_t) row];

        if (selected)
            g.fillAll (juce::Colour (0xff3a3a46));

        g.setFont (juce::FontOptions (13.0f));
        g.setColour (juce::Colour (0xff70707a));
        g.drawText (story.group, 10, 0, 80, height, juce::Justification::centredLeft, true);
        g.setColour (juce::Colour (0xffe8e8ec));
        g.drawText (story.name, 92, 0, width - 96, height, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged (int lastRowSelected) override
    {
        if (lastRowSelected >= 0 && lastRowSelected != storyIndex)
            showStory (lastRowSelected);
    }

    juce::ListBox list { "Stories" };
    juce::ComboBox variantBox, languageBox;
    juce::TextButton rebuildButton { "Rebuild" };
    juce::Label title, sizeLabel;
    juce::Viewport viewport;
    std::unique_ptr<Stage> stage;
    int storyIndex = -1, variantIndex = 0;
};

//==============================================================================
class PlaygroundApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override     { return "Carve UI Playground"; }
    const juce::String getApplicationVersion() override  { return "0"; }
    bool moreThanOneInstanceAllowed() override            { return true; }

    void initialise (const juce::String&) override
    {
        // The settings files the app's components keep (the browser's, the
        // piano roll's): in a folder of the playground's own, never the
        // user's, which a story clears before it draws.
        carve::app::AppSettings::useFolder (juce::File::getSpecialLocation (juce::File::tempDirectory)
                                                .getChildFile ("carve-playground-prefs"));

        const auto args = getCommandLineParameterArray();
        const auto option = [&args] (const juce::String& name) -> juce::String
        {
            const auto i = args.indexOf (name);
            return i >= 0 && i + 1 < args.size() ? args[i + 1] : juce::String();
        };

        // English unless asked: a snapshot should not depend on whose machine took it.
        language = option ("--lang");

        if (language.isEmpty())
            language = std::getenv ("CARVE_LANG") != nullptr ? juce::String (std::getenv ("CARVE_LANG")) : "en";

        // Several, comma-separated, for --snapshot-all; the first otherwise.
        languages = juce::StringArray::fromTokens (language, ",", {});
        languages.trim();
        languages.removeEmptyStrings();

        if (languages.isEmpty())
            languages.add ("en");

        language = languages[0];
        setLanguage (language);
        currentLanguage = language;
        app::setAccent (app::accentFromSetting (option ("--accent")));
        juce::Desktop::getInstance().setDefaultLookAndFeel (&lookAndFeel);

        if (args.contains ("--list"))
        {
            for (auto& story : allStories())
            {
                juce::StringArray names;

                for (auto& v : story.variants)
                    names.add (v.name);

                std::printf ("%s\t%s\n", story.getPath().toRawUTF8(), names.joinIntoString (" | ").toRawUTF8());
            }

            finish (0);
            return;
        }

        scale = juce::jlimit (0.5f, 4.0f, option ("--scale").isNotEmpty() ? option ("--scale").getFloatValue() : 2.0f);

        auto storyIndex = 0, variantIndex = 0;

        if (const auto wanted = option ("--story"); wanted.isNotEmpty())
        {
            storyIndex = findStory (wanted);

            if (storyIndex < 0)
            {
                std::fprintf (stderr, "No story called \"%s\" (--list shows them)\n", wanted.toRawUTF8());
                finish (1);
                return;
            }

            if (const auto v = option ("--variant"); v.isNotEmpty())
            {
                variantIndex = findVariant (allStories()[(size_t) storyIndex], v);

                if (variantIndex < 0)
                {
                    std::fprintf (stderr, "Story \"%s\" has no variant \"%s\"\n", wanted.toRawUTF8(), v.toRawUTF8());
                    finish (1);
                    return;
                }
            }
        }

        withChrome = args.contains ("--chrome");
        const auto snapshot = option ("--snapshot");
        const auto snapshotAll = option ("--snapshot-all");

        if (snapshot.isNotEmpty() || snapshotAll.isNotEmpty())
        {
           #if JUCE_MAC
            juce::Process::setDockIconVisible (false);
           #endif

            if (snapshotAll.isNotEmpty())
            {
                const auto& stories = allStories();
                const auto several = languages.size() > 1;
                indexFolder = juce::File::getCurrentWorkingDirectory().getChildFile (snapshotAll);

                for (auto& story : stories)
                    for (auto& variant : story.variants)
                        for (auto& lang : languages)
                            jobs.push_back ({ &story, &variant,
                                              indexFolder.getChildFile (fileNameFor (story, variant, several ? lang : juce::String())),
                                              lang });
            }
            else
            {
                const auto& story = allStories()[(size_t) storyIndex];
                jobs.push_back ({ &story, &story.variants[(size_t) variantIndex],
                                  juce::File::getCurrentWorkingDirectory().getChildFile (snapshot), language });
            }

            nextJob();
            return;
        }

        window = std::make_unique<Window> (getApplicationName());
        window->playground.showStory (storyIndex, variantIndex);

        // Edit a LIVE() value in a component's source, save, and the story
        // redraws with it (src/base/LiveTweaks.h). Not for snapshots: those
        // are drawn once from what was built.
        liveTweaks.emplace (juce::File (CARVE_SOURCE_ROOT));
    }

    void shutdown() override
    {
        liveTweaks.reset();
        window = nullptr;
        pending = nullptr;
        juce::Desktop::getInstance().setDefaultLookAndFeel (nullptr);
        juce::LocalisedStrings::setCurrentMappings (nullptr);
    }

    void systemRequestedQuit() override  { quit(); }

private:
    struct Window : juce::DocumentWindow
    {
        explicit Window (const juce::String& name)
            : juce::DocumentWindow (name, chromeColour, juce::DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentNonOwned (&playground, true);
            setResizable (true, false);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
            playground.grabKeyboardFocus();
        }

        void closeButtonPressed() override  { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }

        Playground playground;
    };

    struct Job
    {
        const Story* story;
        const Variant* variant;
        juce::File file;
        juce::String language;
    };

    // Snapshots one at a time, each after a short wait: a component may post
    // its first layout or its first repaint (a timer, an async update) rather
    // than doing it in its constructor.
    void nextJob()
    {
        if (jobs.empty())
        {
            if (indexFolder != juce::File())
                writeIndex();

            finish (failures > 0 ? 1 : 0);
            return;
        }

        const auto& next = jobs.front();

        // Before the component is made: most read TRANS() as they are built.
        if (next.language != currentLanguage)
        {
            currentLanguage = next.language;
            setLanguage (currentLanguage);
        }

        if (withChrome)
        {
            auto playground = std::make_unique<Playground>();
            const auto& stories = allStories();
            const auto storyIndex = (int) (next.story - stories.data());
            const auto variantIndex = (int) (next.variant - next.story->variants.data());
            playground->showStory (storyIndex, variantIndex);
            pending = std::move (playground);
        }
        else
        {
            pending = std::make_unique<Stage> (next.variant->make());
        }

        pending->setVisible (true);

        juce::Timer::callAfterDelay (next.variant->settleMs, [this]
        {
            const auto job = jobs.front();
            jobs.erase (jobs.begin());

            const auto image = pending->createComponentSnapshot (pending->getLocalBounds(), true, scale);
            pending = nullptr;

            job.file.getParentDirectory().createDirectory();
            job.file.deleteFile();
            juce::FileOutputStream out (job.file);
            juce::PNGImageFormat png;

            if (out.openedOk() && png.writeImageToStream (image, out))
            {
                written.push_back ({ job.story->getPath(), job.variant->name, job.language,
                                     job.file.getFileName(), image.getWidth(), image.getHeight() });
                std::printf ("%s\t%dx%d\t%s\n", job.story->getPath().toRawUTF8(), image.getWidth(),
                             image.getHeight(), job.file.getFullPathName().toRawUTF8());
            }
            else
            {
                std::fprintf (stderr, "Could not write %s\n", job.file.getFullPathName().toRawUTF8());
                ++failures;
            }

            std::fflush (stdout);
            nextJob();
        });
    }

    // A page with every snapshot --snapshot-all wrote, a heading per story,
    // so the lot can be looked over in a browser at once.
    void writeIndex()
    {
        const auto escape = [] (const juce::String& text) { return text.replace ("&", "&amp;").replace ("<", "&lt;"); };
        juce::String html;
        html << "<!DOCTYPE html>\n<meta charset=\"utf-8\">\n<title>carve-playground snapshots</title>\n"
             << "<style>body{background:#16161a;color:#e8e8ec;font:13px -apple-system,sans-serif;margin:16px}"
             << "h2{font-size:15px;margin:28px 0 8px;border-bottom:1px solid #333}figure{display:inline-block;"
             << "vertical-align:top;margin:0 12px 12px 0}figcaption{color:#8a8a94;margin-bottom:4px}"
             << "img{display:block;max-width:100%;zoom:" << juce::String (1.0f / scale) << "}</style>\n"
             << "<h1>carve-playground: " << juce::String ((int) written.size()) << " snapshots</h1>\n";

        juce::String lastStory;

        for (auto& w : written)
        {
            if (w.story != lastStory)
            {
                html << "<h2>" << escape (w.story) << "</h2>\n";
                lastStory = w.story;
            }

            const auto caption = w.variant + (languages.size() > 1 ? " [" + w.language + "]" : juce::String())
                               + " (" + juce::String (juce::roundToInt ((float) w.width / scale)) + "x"
                               + juce::String (juce::roundToInt ((float) w.height / scale)) + ")";
            html << "<figure><figcaption>" << escape (caption)
                 << "</figcaption><img src=\"" << juce::URL::addEscapeChars (w.file, false) << "\"></figure>\n";
        }

        indexFolder.getChildFile ("index.html").replaceWithText (html, false, false, "\n");
    }

    void finish (int exitCode)
    {
        setApplicationReturnValue (exitCode);
        quit();
    }

    app::CarveLookAndFeel lookAndFeel;
    std::unique_ptr<Window> window;
    std::optional<app::LiveTweaksWatcher> liveTweaks;
    juce::String language;
    float scale = 2.0f;
    std::vector<Job> jobs;
    juce::StringArray languages;
    juce::String currentLanguage;
    juce::File indexFolder;

    struct Written
    {
        juce::String story, variant, language, file;
        int width, height;
    };

    std::vector<Written> written;
    std::unique_ptr<juce::Component> pending;
    bool withChrome = false;
    int failures = 0;
};

} // namespace carve::playground

START_JUCE_APPLICATION (carve::playground::PlaygroundApplication)

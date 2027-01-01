// Every instrument's Inst tab and every effect's window at a phone's width:
// nothing past the right edge, where a finger could not reach it.
//
// With CARVE_EDITOR_SHOTS=<folder> each is also written there as a PNG, at
// the phones' widths, an iPad's and the size it opens at on a Mac. These are
// the real editors on a real song, which the playground does not link.

#include <catch2/catch_test_macros.hpp>

#include "MessagePump.h"
#include "app/AppSettings.h"
#include "app/EditorHost.h"
#include "app/EffectParameterWindow.h"
#include "app/EffectPreviewSource.h"
#include "app/Fonts.h"
#include "app/GeneratorWindow.h"
#include "model/SongModel.h"
#include "plugins/LiveShared.h"
#include "plugins/UtauSinger.h"
#include "sync/SongPlugins.h"

#if JUCE_MAC
 #include <objc/runtime.h>
#endif

using namespace carve;
using G = model::Generator;

namespace
{
    // Hears every gesture and does nothing about it.
    struct NoHost : app::EditorHost
    {
        void selectPattern (const juce::String&) override {}
        void createPattern() override {}
        void clonePattern() override {}
        void showPatternMenu (juce::Rectangle<int>, const std::function<void (juce::PopupMenu&)>&) override {}
        void padClicked (int, juce::Rectangle<int>) override {}
        void padFilesDropped (int, const juce::StringArray&) override {}
        void setPadParameterForSelected (int, int, double) override {}
        bool canImportAudioFiles (const juce::StringArray&) const override { return false; }
        void sampleFilesDropped (const juce::StringArray&) override {}
        void chooseSampleForSelected() override {}
        void chooseSoundFontForSelected() override {}
        void soundFontDroppedOnSelected (const juce::File&) override {}
        void setSoundFontPresetForSelected (int, int) override {}
        void chooseSfzForSelected() override {}
        void sfzDroppedOnSelected (const juce::File&) override {}
        void chooseVoicebankForSelected() override {}
        void chooseVoicebankZipForSelected() override {}
        void voicebankDroppedOnSelected (const juce::File&) override {}
        void setVoiceStyleValueForSelected (const juce::Identifier&, double) override {}
        void setVoiceColourForSelected (const juce::String&) override {}
        void openSoundLibrary() override {}
        void getVoiceForSelected() override {}
        void chooseBreakForSelected() override {}
        void breakDroppedOnSelected (const juce::File&) override {}
        void setBreakCutsForSelected (const std::vector<double>&) override {}
        void moveBreakCutForSelected (int, double) override {}
        void addBreakCutForSelected (double) override {}
        void removeBreakCutForSelected (int) override {}
        void setBreakBarsForSelected (int) override {}
        void setBreakRepitchForSelected (bool) override {}
        int sendBreakSlicesToKit (const std::vector<int>&, const juce::String&) override { return 0; }
        std::vector<std::pair<juce::String, juce::String>> getDrumKits() const override { return {}; }
        double getBeatsPerBar() const override { return 4.0; }
        std::vector<app::RecentMediaList::Item> getRecentMedia (app::MediaKind) const override { return {}; }
        void recentMediaChosen (app::MediaKind, const juce::File&) override {}
    };

    // What sticks out of `root`, or has no room at all. Shown or not: what an
    // editor with nothing loaded hides is laid out all the same. Down is not
    // looked at, as every one of these scrolls that way.
    void findStrays (juce::Component& root, juce::Component& parent, juce::StringArray& strays)
    {
        for (auto* child : parent.getChildren())
        {
            const auto area = root.getLocalArea (child, child->getLocalBounds());

            // Its own arrows and bars, which it hides by leaving them empty.
            if (dynamic_cast<juce::ScrollBar*> (child) != nullptr || area.isEmpty())
                continue;

            if (area.getX() < 0 || area.getRight() > root.getWidth())
                strays.add (juce::String (typeid (*child).name()) + " \"" + child->getName() + "\" " + area.toString());
            else
                findStrays (root, *child, strays);
        }
    }

    void write (juce::Component& shown, const juce::String& name)
    {
        const auto folder = juce::SystemStats::getEnvironmentVariable ("CARVE_EDITOR_SHOTS", {});
        if (folder.isEmpty())
            return;

        const auto file = juce::File (folder).getChildFile (name + ".png");
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat().writeImageToStream (shown.createComponentSnapshot (shown.getLocalBounds(), true, 2.0f), out);
    }

    // The phones' widths: a small one's, an SE's and the usual one's.
    constexpr int phoneWidths[] = { 320, 375, 390 };

    void check (juce::Component& shown, const juce::String& name, int phoneHeight = 700)
    {
        for (const auto width : phoneWidths)
        {
            shown.setSize (width, phoneHeight);
            juce::StringArray strays;
            findStrays (shown, shown, strays);
            INFO (name << " at " << width << ":\n" << strays.joinIntoString ("\n"));
            CHECK (strays.isEmpty());
            write (shown, "phone" + juce::String (width) + "/" + name);

            // And as far down as a tab scrolls.
            shown.setSize (width, 1500);
            write (shown, "whole" + juce::String (width) + "/" + name);
        }
    }

    juce::TextButton* findButton (juce::Component& under, const juce::String& text)
    {
        for (auto* child : under.getChildren())
        {
            if (auto* button = dynamic_cast<juce::TextButton*> (child); button != nullptr && button->isVisible() && button->getButtonText() == text)
                return button;

            if (auto* found = findButton (*child, text))
                return found;
        }

        return nullptr;
    }

    struct Look
    {
        Look()   { juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel); }
        ~Look()  { juce::LookAndFeel::setDefaultLookAndFeel (nullptr); }
        app::CarveLookAndFeel lookAndFeel;
    };
}

TEST_CASE ("Every instrument fits across a phone", "[narrow-editors]")
{
    const Look look;

    for (const auto* type : { G::synthType, G::drumSynthType, G::gabberKickType, G::acousticDrumsType, G::electricBassType,
                              G::pianoType, G::wavetableType, G::bassModelType, G::vocalModelType, G::vocalModelEnType,
                              G::soundFontType, G::sfzType, G::utauType, G::breakType, G::drumKitType, G::samplerType })
    {
        auto song = model::Song::create ("Phone");
        juce::UndoManager undo;
        auto generator = song.addGenerator ("Track", type, nullptr);
        generator.createPattern (nullptr, 4.0);
        sync::storeMadeUpPluginStates (song);
        NoHost host;
        app::InstrumentView view (host, undo);
        view.setGenerator (generator);
        view.refresh (generator, generator.getPattern (0).getId());
        check (view, type);

        view.setSize (720, 900);
        write (view, "ipad/" + juce::String (type));
        const auto natural = view.getPreferredSize().value_or (juce::Point<int> (560, 400));
        view.setSize (natural.x, natural.y);
        write (view, "mac/" + juce::String (type));
    }
}

// A voicebank with voice colours has a button more, beside the singer's name.
TEST_CASE ("A singer with voice colours fits across a phone", "[narrow-editors]")
{
    const Look look;
    const juce::TemporaryFile temporary;
    const auto folder = temporary.getFile();
    folder.createDirectory();
    folder.getChildFile ("oto.ini").replaceWithText ("a.wav=a,0,0,0,0,0\na.wav=a_P,0,0,0,0,0\n");
    folder.getChildFile ("character.yaml").replaceWithText ("name: A singer with quite a long name\nsubbanks:\n- color: ''\n"
                                                            "- color: Power\n  suffix: _P\n");

    auto song = model::Song::create ("Phone");
    juce::UndoManager undo;
    auto generator = song.addGenerator ("Track", G::utauType, nullptr);
    generator.createPattern (nullptr, 4.0);
    generator.setVoicebankFolder (folder, nullptr);
    generator.setVoiceColour ("Power", nullptr);
    sync::storeMadeUpPluginStates (song);
    auto singer = plugins::UtauSinger::forKey (plugins::LiveShared::instrumentKey (generator.getId()));
    singer->setVoicebank (folder);

    NoHost host;
    app::InstrumentView view (host, undo);
    view.setGenerator (generator);
    view.refresh (generator, generator.getPattern (0).getId());
    for (int i = 0; i < 2000 && findButton (view, "Power") == nullptr; ++i)   // the editor looks at the singer by a timer
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

    REQUIRE (findButton (view, "Power") != nullptr);
    check (view, "utau-colours");

    view.setSize (560, 400);
    write (view, "mac/utau-colours");
    folder.deleteRecursively();
}

TEST_CASE ("Every effect fits across a phone", "[narrow-editors]")
{
    const Look look;

    for (const auto& row : plugins::getEffectDescriptors())
    {
        auto song = model::Song::create ("Phone");
        juce::UndoManager undo;
        auto generator = song.addGenerator ("Track", G::synthType, nullptr);
        auto effect = generator.getEffectChain().addEffect (row.type, nullptr, nullptr);
        sync::storeMadeUpPluginStates (song);
        const plugins::PluginRef ref { plugins::LiveShared::effectKey (effect.getId()), effect.getInternalState(), &undo };
        REQUIRE (ref.state.isValid());

        app::EffectWindowSource source { ref, {}, std::nullopt };
        source.context.isActive = [] { return true; };
        source.context.triggerName = [] { return juce::String ("Kick"); };
        source.context.secondsPerBeat = [] { return 0.5; };

        if (row.preview != plugins::EffectPreviewKind::none)
            source.context.preview = std::make_shared<app::EffectPreviewSource> (app::EffectPreviewSource::Setup {
                song.state, [] { return 0.0; }, effect.getId(), juce::String(), row.preview,
                [] { return juce::Range<double>(); }, {} });

        if (row.sidechain == plugins::EffectSidechain::audio && ! row.picksSidechainOnPicture())
            source.sidechainPicker = app::SidechainPicker { .sources = { { "a", "Kick" } } };

        plugins::EffectTarget target (ref);
        app::EffectWindowContent content (target, std::move (source));
        check (content, row.type);
        content.setSize (720, 900);
        write (content, "ipad/" + juce::String (row.type));
        content.setSize (content.getWantedWidth(), content.getPanelHeight() + app::PresetBar::height + content.getExtraRowsHeight());
        write (content, "mac/" + juce::String (row.type));
    }
}

#if JUCE_MAC
namespace
{
    // Real windows, kept off the screen of whoever runs this.
    struct NoWindowsShown
    {
        NoWindowsShown()
        {
            const auto nothing = (IMP) +[] (id, SEL, id) {};
            stub ("orderFront:", nothing);
            stub ("makeKeyAndOrderFront:", nothing);
            stub ("orderFrontRegardless", (IMP) +[] (id, SEL) {});
            stub ("orderWindow:relativeTo:", (IMP) +[] (id, SEL, long, long) {});
        }

        ~NoWindowsShown()
        {
            for (const auto& [method, was] : replaced)
                method_setImplementation (method, was);
        }

        void stub (const char* selector, IMP with)
        {
            if (auto* method = class_getInstanceMethod (objc_getClass ("NSWindow"), sel_registerName (selector)))
                replaced.emplace_back (method, method_setImplementation (method, with));
        }

        std::vector<std::pair<Method, IMP>> replaced;
    };

    app::GeneratorTabBar* tabsOf (juce::Component& parent)
    {
        for (auto* child : parent.getChildren())
            if (auto* tabs = dynamic_cast<app::GeneratorTabBar*> (child))
                return tabs;
            else if (auto* inner = tabsOf (*child))
                return inner;

        return nullptr;
    }
}

TEST_CASE ("On a phone a generator's window hands its piano roll to the main one", "[generator-window]")
{
    const auto before = app::AppSettings::getFolder();
    const auto folder = juce::File::createTempFile ("carve-settings");
    folder.createDirectory();
    app::AppSettings::useFolder (folder);

    {
        const NoWindowsShown quiet;
        using View = app::GeneratorView;
        using Tab = app::GeneratorWindow::Tab;

        NoHost host;
        juce::UndoManager undo;
        auto song = model::Song::create ("Tabs");
        auto generator = song.addGenerator ("Singer", G::utauType, nullptr);
        auto pattern = generator.createPattern (nullptr, 4.0);

        app::GeneratorWindow window (undo, host, [] {}, [] (const juce::KeyPress&) { return false; });
        window.setSong (song);
        window.setGenerator (generator, pattern, "Singer / 1");
        auto* tabs = tabsOf (window);
        REQUIRE (tabs != nullptr);

        // Anywhere else the window has its own.
        tabs->instTab.onClick();
        CHECK (window.getView() == View::instrument);
        tabs->rollTab.onClick();
        CHECK (window.getView() == View::pianoRoll);

        int shown = 0;
        window.setRollElsewhere ([&shown] { ++shown; });
        CHECK (window.getView() == View::instrument);
        CHECK (shown == 0);

        tabs->rollTab.onClick();
        CHECK (shown == 1);
        window.showTab (Tab::pianoRoll);
        CHECK (shown == 2);
        CHECK (window.getView() == View::instrument);
        CHECK (tabs->rollTab.isVisible());

        // Settings > Generator window has nothing to split there.
        app::AppSettings::get().setValue (app::generatorSplitSettingKey, true);
        test::deliverMessages();
        window.showTab (Tab::instrument);
        window.setGenerator (generator, pattern, "Singer / 1");
        CHECK (window.getView() == View::instrument);
        CHECK (shown == 2);

        window.setRollElsewhere (nullptr);
        CHECK (window.getView() == View::split);
    }

    app::AppSettings::useFolder (before);
    folder.deleteRecursively();
}
#endif

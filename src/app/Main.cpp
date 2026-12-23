#include <cstdlib>
#include <optional>
#include <juce_gui_extra/juce_gui_extra.h>

#include "AppSetup.h"
#include "AccentColour.h"
#include "plugins/PluginHost.h"
#include "model/AudioFormats.h"
#include "AppSettings.h"
#include "AudioDevices.h"
#include "FactoryContent.h"
#include "Fonts.h"
#include "LegalNotices.h"
#include "LiveTweaksWatcher.h"
#include "Localisation.h"
#include "LongPress.h"
#include "MainComponentActions.h"
#include "SampleSongMenu.h"
#include "Relaunch.h"
#include "SandboxAccess.h"
#include "Shortcuts.h"
#include "TouchUi.h"
#include "UpdateChecker.h"
#include "model/SampleSongs.h"

namespace carve::app
{

class Application : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override     { return "Carve DAW"; }
    // From the build rather than typed here, where it went stale: this said
    // 0.1.0 while the project was at 0.11.0.
    const juce::String getApplicationVersion() override  { return JUCE_APPLICATION_VERSION_STRING; }

    void initialise (const juce::String& commandLine) override
    {
        // Plugin scans run in a child process, which is this same executable
        // re-launched with a command line PluginHost recognises. This has to
        // come first: a scanner process must not start an engine or open a
        // window. Paired with PluginHost::scanInChildProcess (AppSetup.h).
        //
        // A build that hosts no plugins never scans, so it never relaunches
        // itself -- which the App Sandbox would have something to say about.
       #if CARVE_PLUGIN_HOSTING
        if (carve::plugins::runScannerIfChild (commandLine))
        {
            // The scanner is this same executable launched again, so on macOS
            // it would take a Dock icon of its own. The call exists only there.
           #if JUCE_MAC
            juce::Process::setDockIconVisible (false);
           #endif
            return;
        }
       #else
        juce::ignoreUnused (commandLine);
       #endif

        // Before anything reads a setting -- the language, next -- and taking
        // over what tracktion's settings file held the first time.
        settings = std::make_unique<carve::app::AppSettings>();
        shortcuts::attachTo (&settings->getFile());

        // Before any window exists, as the look and feel is: menus and
        // dialogs read the table as they are made (see Localisation.h).
        localisation::install (settings->getFile().getValue (localisation::languageSettingKey));

        // The accent the user picked, likewise before anything takes a copy.
        setAccent (accentFromSetting (settings->getFile().getValue (accentSettingKey)));

        // Before any window exists: it decides how every label, menu and
        // button in them is drawn (see Fonts.h).
        juce::Desktop::getInstance().setDefaultLookAndFeel (&lookAndFeel);

        // No second mouse button on a touch screen: a long press stands in
        // for it everywhere (see LongPress.h).
        if (isTouchUi)
            juce::Desktop::getInstance().addGlobalMouseListener (&longPress);

        // Before the engine and before any window: both read paths the user
        // gave the app on an earlier run (recent songs, the browser's
        // folders), and inside the App Sandbox those are out of reach until
        // this claims them back. Nothing happens outside the sandbox.
        carve::sandbox::restoreAccess (juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                                           .getChildFile (carve::applicationName)
                                           .getChildFile ("FileAccess.xml"));
        carve::model::FileRef::onFileReferenced() = [] (const juce::File& file) { carve::sandbox::rememberAccess (file); };
        carve::model::FileRef::relocate() = [] (const juce::File& file) { return carve::app::relocateIntoThisInstall (file); };

        pluginHost.emplace (carve::startPluginHost (CARVE_PLUGIN_HOSTING != 0));
        devices = std::make_unique<carve::app::AudioDevices>();
        mainWindow = std::make_unique<MainWindow> (getApplicationName(), *devices);

        // LIVE() constants re-read from the source as it is saved; a no-op
        // unless CARVE_LIVE_TWEAKS (src/base/LiveTweaks.h).
       #ifdef CARVE_SOURCE_ROOT
        liveTweaks.emplace (juce::File (CARVE_SOURCE_ROOT));
       #endif

        // For the logo menu, which is where About lives when there is no
        // application menu (see TransportBar::showFileMenu).
        if (auto* main = getMainComponent())
        {
            main->onShowAbout = [this] { showAbout(); };
            main->onShowNotices = [this] { showNotices(); };

            // carve-core's engine comparison (CoreSongBench.cpp): only when
            // launched with the variable set, as a benchmark run is.
            if (const auto* path = std::getenv ("CARVE_BENCH_CORE_SONG"))
            {
                auto env = [] (const char* name, double fallback) { const auto* v = std::getenv (name); return v != nullptr ? juce::String (v).getDoubleValue() : fallback; };
                const juce::String p (path);
                const auto file = juce::File::isAbsolutePath (p) ? juce::File (p)
                                : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (p);
                const auto seconds = env ("CARVE_BENCH_SECONDS", 20.0);
                const auto buffer = (int) env ("CARVE_BENCH_BUFFER", 256.0);
                juce::Timer::callAfterDelay (2000, [main, file, seconds, buffer] { main->startCoreSongBench (file, seconds, buffer); });
            }

           #if JUCE_MAC
            main->onRestart = [this] { restart(); };
           #endif
        }

       #if JUCE_MAC
        menu = std::make_unique<Menu> (*this);

        // About, in the Apple menu where macOS puts it. Not decoration: the
        // AGPL build has to say who holds the copyright, that there is no
        // warranty, that it may be redistributed under that licence, and where
        // to read it. Notices are the third-party list.
        juce::PopupMenu appleMenu;
        appleMenu.addItem (Menu::aboutItemID, TRANS ("About <name>").replace ("<name>", getApplicationName()));
        appleMenu.addItem (Menu::noticesItemID, TRANS ("Third-Party Notices..."));

        // Below About, where Mac apps put it. Not in the App Store build:
        // the store updates that one (UpdateFeed.h).
        if constexpr (carve::app::updates::available)
            appleMenu.addItem (Menu::checkForUpdatesItemID, TRANS ("Check for Updates..."));

        appleMenu.addSeparator();

        // Where macOS users look for it, shortcut and all. It is in the View
        // menu too, because that is where everything else the app opens is.
        juce::PopupMenu::Item settingsItem (TRANS ("Settings..."));
        settingsItem.itemID = Menu::settingsItemID;
        settingsItem.shortcutKeyDescription = "Cmd+,";
        appleMenu.addItem (std::move (settingsItem));

        juce::MenuBarModel::setMacMainMenu (menu.get(), &appleMenu);
       #endif
    }

    void shutdown() override
    {
       #if JUCE_MAC
        juce::MenuBarModel::setMacMainMenu (nullptr);
        menu.reset();
       #endif

        // Before the windows that hold them. A deferred close posted by
        // either window must not touch this object once shutdown has begun.
        *appAlive = false;
        liveTweaks.reset();
        aboutWindow.reset();
        noticesWindow.reset();

        mainWindow.reset();
        devices.reset();      // after everything playing on them
        pluginHost.reset();   // after every hosted plugin
        shortcuts::attachTo (nullptr);
        settings.reset();     // last: everything above may write a setting as it goes

        if (isTouchUi)
            juce::Desktop::getInstance().removeGlobalMouseListener (&longPress);

        juce::Desktop::getInstance().setDefaultLookAndFeel (nullptr);

        // Last, with every settings file written: the new copy reads them.
       #if JUCE_MAC
        if (restartOnQuit)
            launchNewInstance();
       #endif
    }

    // Cmd-Q, the Quit menu item and the window's close button all arrive here.
    // Unsaved work is worth a question before any of them takes it away, and
    // the answer is asynchronous -- so quitting waits for it rather than
    // happening now.
    void systemRequestedQuit() override
    {
        if (mainWindow != nullptr)
        {
            if (auto* main = dynamic_cast<MainComponentActions*> (mainWindow->getContentComponent()))
            {
                main->confirmDiscardChanges ([] (bool goAhead)
                {
                    if (goAhead)
                        quit();
                });

                return;
            }
        }

        quit();
    }

private:
   #if JUCE_MAC
    // Settings' Restart Now: a quit like Cmd-Q -- unsaved work is asked about
    // first, and saying Cancel keeps everything as it is -- that starts the
    // app again once this copy has shut down (see Relaunch.h).
    void restart()
    {
        if (auto* main = getMainComponent())
        {
            main->confirmDiscardChanges ([this] (bool goAhead)
            {
                if (goAhead)
                {
                    restartOnQuit = true;
                    quit();
                }
            });

            return;
        }

        restartOnQuit = true;
        quit();
    }

    bool restartOnQuit = false;
   #endif

    // The About window and the third-party notices. Deferred close, same as
    // the other windows: the button runs while the window is still on screen,
    // so destroying it is the next turn's job. appAlive is cleared in shutdown
    // so a turn that arrives after that does not touch this object.
    void showAbout()
    {
        if (aboutWindow != nullptr)
        {
            aboutWindow->toFront (true);
            return;
        }

        auto alive = appAlive;

        aboutWindow = std::make_unique<AboutWindow> (getApplicationName(),
                                                     getApplicationVersion(),
                                                     [this] { showNotices(); },
                                                     [this, alive]
                                                     {
                                                         juce::MessageManager::callAsync ([this, alive]
                                                         {
                                                             if (*alive)
                                                                 aboutWindow.reset();
                                                         });
                                                     },
                                                     [this]
                                                     {
                                                         if (auto* main = getMainComponent())
                                                             main->openSoundLibrary();
                                                     });
    }

    void showNotices()
    {
        if (noticesWindow != nullptr)
        {
            noticesWindow->toFront (true);
            return;
        }

        auto alive = appAlive;

        noticesWindow = std::make_unique<NoticesWindow> ([this, alive]
        {
            juce::MessageManager::callAsync ([this, alive]
            {
                if (*alive)
                    noticesWindow.reset();
            });
        });
    }

    // On macOS this is how the Finder hands over the files it opens with the
    // app, at launch as well as later: JUCE's application:openFiles: calls it
    // with their paths, quoted where they hold spaces. initialise has run by
    // then, as the files come through the run loop it starts.
    void anotherInstanceStarted (const juce::String& commandLine) override
    {
        auto* main = getMainComponent();

        if (main == nullptr)
            return;

        juce::StringArray paths;
        paths.addTokens (commandLine, true);

        // One song at a time: the first of several is the one opened.
        for (auto path : paths)
        {
            path = path.unquoted();

            if (juce::File::isAbsolutePath (path) && juce::File (path).existsAsFile())
            {
                main->openSongFromSystem (juce::File (path));
                return;
            }
        }
    }

    MainComponentActions* getMainComponent() const
    {
        return mainWindow != nullptr ? dynamic_cast<MainComponentActions*> (mainWindow->getContentComponent())
                                     : nullptr;
    }

    // The menu bar, which on macOS is the one at the top of the screen rather
    // than in the window. Every item is one of MainComponent's actions, the
    // same ones the logo menu and the shortcuts reach; the shortcuts shown
    // beside the items are handled by the component's keyPressed, so the
    // menu only names them. Undo and Redo live here as well as on the bar
    // because macOS users look for them in Edit.
    class Menu : public juce::MenuBarModel,
                 private shortcuts::Listener
    {
    public:
        explicit Menu (Application& app) : owner (app)  { shortcuts::addListener (this); }
        ~Menu() override                                { shortcuts::removeListener (this); }

        // The Mac's menu bar keeps the items it was last given.
        void shortcutsChanged() override  { menuItemsChanged(); }

        juce::StringArray getMenuBarNames() override  { return { TRANS ("File"), TRANS ("Edit"), TRANS ("View"), TRANS ("Help") }; }

        juce::PopupMenu getMenuForIndex (int index, const juce::String&) override
        {
            using Action = MainComponentActions::Action;
            juce::PopupMenu m;

            auto add = [&m] (Action action, const juce::String& name, const juce::String& shortcut = {},
                             bool ticked = false)
            {
                juce::PopupMenu::Item item (name);
                item.itemID = id (action);

                bool hasNoKey = false;
                item.shortcutKeyDescription = shortcuts::fill (shortcut, &hasNoKey);

                if (hasNoKey)
                    item.shortcutKeyDescription = {};

                item.isTicked = ticked;
                m.addItem (std::move (item));
            };

            if (index == 0)
            {
                add (Action::newSong, TRANS ("New"));
                add (Action::openSong, TRANS ("Open..."));
                add (Action::openUst, TRANS ("Open UST..."));

                // Same list the logo menu shows, asked for as the menu opens.
                juce::PopupMenu recentMenu;

                if (const auto main = owner.getMainComponent())
                {
                    const auto recent = main->recentSongNames();

                    for (int i = 0; i < recent.size(); ++i)
                        recentMenu.addItem (firstRecentItemID + i, recent[i]);

                    recentMenu.addSeparator();
                    recentMenu.addItem (clearRecentItemID, TRANS ("Clear Menu"));

                    m.addSubMenu (TRANS ("Open Recent"), recentMenu, ! recent.isEmpty());
                }

                // The demo and the songs that ship with the app, in one list.
                m.addSubMenu (TRANS ("Open Sample Song"),
                              samplesongmenu::build (id (Action::openDemoSong), firstSampleSongItemID));
                m.addSeparator();
                add (Action::newFlipbook, TRANS ("New Flipbook..."));
                add (Action::openFlipbook, TRANS ("Open GIF..."));
                m.addSeparator();
                add (Action::save, TRANS ("Save"), "Cmd+S");
                add (Action::saveAs, TRANS ("Save As..."), "Shift+Cmd+S");
                m.addSeparator();
                add (Action::exportWav, TRANS ("Export..."), "<exportSong>");
                add (Action::exportBundle, TRANS ("Export Song with Media..."));
                m.addSeparator();
                add (Action::importMidi, TRANS ("Import MIDI as Song..."));
            }
            else if (index == 1)
            {
                add (Action::undo, TRANS ("Undo"), "Cmd+Z");
                add (Action::redo, TRANS ("Redo"), "Shift+Cmd+Z");
                m.addSeparator();

                // Ticked while on: the letters it takes over stop being
                // shortcuts, and a menu is where to see why.
                const auto main = owner.getMainComponent();
                add (Action::toggleTypingKeyboard, TRANS ("Play from the Computer Keyboard"), "<typingKeyboard>",
                     main != nullptr && main->isTypingKeyboardOn());
                m.addSeparator();
                add (Action::resetSound, TRANS ("Reset Sound"), "<resetSound>");
            }
            else if (index == 2)
            {
                const auto main = owner.getMainComponent();
                add (Action::toggleBrowser, TRANS ("Sample Browser"), "<browser>", main != nullptr && main->isBrowserShown());
                add (Action::toggleDetails, TRANS ("Details"), {}, main != nullptr && main->areDetailsShown());
                add (Action::openMixer, TRANS ("Mixer"));
                add (Action::openPatternEditor, TRANS ("Piano Roll"));
                m.addSeparator();
                add (Action::soundLibrary, TRANS ("Sound Library..."));

                // Not in a build that hosts no plugins (the App Store one):
                // there is nothing to scan for, and the window this opens
                // would be an empty list with a button that finds nothing.
               #if CARVE_PLUGIN_HOSTING
                add (Action::pluginManager, TRANS ("Plugins..."));
               #endif
                add (Action::settings, TRANS ("Settings..."), "Cmd+,");
            }
            else if (index == 3)
            {
                add (Action::openGuide, TRANS ("Quick Start Guide"));
            }

            return m;
        }

        // The Apple menu's own items, which arrive here like any other.
        static constexpr int aboutItemID = 9000;
        static constexpr int settingsItemID = 9001;
        static constexpr int noticesItemID = 9002;
        static constexpr int checkForUpdatesItemID = 9003;

        void menuItemSelected (int itemID, int) override
        {
            if (itemID == aboutItemID)
            {
                owner.showAbout();
                return;
            }

            if (itemID == noticesItemID)
            {
                owner.showNotices();
                return;
            }

            if (itemID == settingsItemID || itemID == checkForUpdatesItemID)
            {
                if (auto main = owner.getMainComponent())
                    main->perform (itemID == settingsItemID ? MainComponentActions::Action::settings
                                                            : MainComponentActions::Action::checkForUpdates);

                return;
            }

            if (auto main = owner.getMainComponent())
            {
                if (itemID == clearRecentItemID)
                    main->clearRecentSongs();
                else if (itemID >= firstSampleSongItemID)
                    main->openSampleSong (itemID - firstSampleSongItemID);
                else if (itemID >= firstRecentItemID)
                    main->openRecentSong (itemID - firstRecentItemID);
                else
                    main->perform (static_cast<MainComponentActions::Action> (itemID - 1));
            }
        }

    private:
        // Menu ids must be non-zero, hence the offset.
        static int id (MainComponentActions::Action action)  { return static_cast<int> (action) + 1; }

        // Above every id() an Action can take, so Open Recent's items and the
        // fixed ones share the one callback. The recents are capped at ten,
        // and the sample songs start far enough above them that neither list
        // has to know the other's length.
        static constexpr int firstRecentItemID = 100;
        static constexpr int clearRecentItemID = 150;
        static constexpr int firstSampleSongItemID = 200;

        Application& owner;
    };

    class MainWindow : public juce::DocumentWindow
    {
    public:
        MainWindow (const juce::String& name, carve::app::AudioDevices& devicesToUse)
            : DocumentWindow (name, windowBackground(), allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (createMainComponent (devicesToUse).release(), true);

           #if JUCE_IOS
            // The window is the screen; there is nothing to drag or resize.
            setFullScreen (true);
           #else
            setResizable (true, true);
            centreWithSize (getWidth(), getHeight());
           #endif

            setVisible (true);

           #if JUCE_IOS
            // The status bar stays, as in most iPad apps: the time and the
            // battery are worth a strip at the top during a long session.
            // Its text light, on the dark strip the window leaves for it (see
            // getContentComponentBorder).
            if (auto* peer = getPeer())
                peer->setAppStyle (juce::ComponentPeer::Style::dark);

            // JUCE read the display's safe area before this window was on
            // screen, when there was no status bar to keep clear of, and only
            // reads it again when the screen turns. Read once more now it
            // is up, and lay the content out inside it.
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainWindow> (this)]
            {
                const_cast<juce::Displays&> (juce::Desktop::getInstance().getDisplays()).refresh();

                if (safe != nullptr)
                    safe->resized();
            });
           #endif
        }

        void closeButtonPressed() override
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }

        // On the iPad the window shows round the content, as the margin that
        // keeps it out of the screen's round corners. It is the transport
        // bar's own colour there, so the content does not read as a
        // square-cornered sheet laid on a round-cornered screen.
        static juce::Colour windowBackground()
        {
            if (isTouchUi)
                return juce::Colour (0xff26262c);

            return juce::Desktop::getInstance().getDefaultLookAndFeel().findColour (backgroundColourId);
        }

       #if JUCE_IOS
        // The window is the whole screen, and the screen's edges are not all
        // the app's: the status bar, the home indicator, and corners that are
        // round. The content stays inside those, and what is left over is the
        // window's own background.
        juce::BorderSize<int> getContentComponentBorder() const override
        {
            auto border = juce::DocumentWindow::getContentComponentBorder();

            if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            {
                const auto safe = display->safeAreaInsets;

                // About the same margin all round, which is what the round
                // corners need. The top is kept clear of the status bar, with
                // a little room under it so the bar's text does not sit on
                // the header's buttons. The bottom inset the system reports
                // is for the home indicator, a short line in the middle of
                // the bottom edge that fits inside the margin; reserving a
                // whole strip for it left the bottom visibly emptier than
                // the sides.
                constexpr int margin = 14;
                constexpr int underStatusBar = 4;

                border = { border.getTop() + juce::jmax (safe.getTop() + underStatusBar, margin),
                           border.getLeft() + juce::jmax (safe.getLeft(), margin),
                           border.getBottom() + margin,
                           border.getRight() + juce::jmax (safe.getRight(), margin) };
            }

            return border;
        }
       #endif
    };

    // First, so it outlives the windows that are drawn with it.
    CarveLookAndFeel lookAndFeel;
    LongPressAsRightClick longPress;

    std::optional<carve::plugins::PluginHost::Ptr> pluginHost;
    std::unique_ptr<carve::app::AppSettings> settings;

    // The audio formats, held for the app's life so every reader made from
    // them (the browser's, the pads', carve-core's clips) shares one set
    // rather than each building its own (model/AudioFormats.h).
    juce::SharedResourcePointer<carve::model::AudioFormats> audioFormats;
    std::unique_ptr<carve::app::AudioDevices> devices;
    std::unique_ptr<MainWindow> mainWindow;
    std::unique_ptr<Menu> menu;

    // See showAbout. Shared so the deferred close still has the flag after
    // this object has started to go.
    std::shared_ptr<bool> appAlive = std::make_shared<bool> (true);
    std::unique_ptr<AboutWindow> aboutWindow;
    std::unique_ptr<NoticesWindow> noticesWindow;
    std::optional<LiveTweaksWatcher> liveTweaks;
};

} // namespace carve::app

START_JUCE_APPLICATION (carve::app::Application)

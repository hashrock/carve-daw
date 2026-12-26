#pragma once

#include <functional>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

class AudioDevices;

// What the application (Main.cpp) asks of the main component: the menu bar's
// actions, the recent and sample songs it lists, the question before quitting,
// and the About and Notices windows it owns. MainComponent implements it.
//
// Kept apart from MainComponent.h so that Main.cpp does not read the whole UI
// (every window and panel MainComponent.h includes) to build a menu: a change
// to any of those headers would otherwise recompile Main.cpp too.
class MainComponentActions
{
public:
    virtual ~MainComponentActions() = default;

    // Asks about unsaved work before something is about to throw it away:
    // quitting, closing the song, or replacing it with a new, opened or demo one. Calls onResolved with true to go ahead and false to stay
    // put, and always asynchronously in spirit: the alert is, and so is the
    // save behind its first button.
    virtual void confirmDiscardChanges (std::function<void (bool goAhead)> onResolved) = 0;

    // What the menu bar can ask for. The same handlers the logo menu, the
    // transport buttons and the shortcuts call, reached by name so the
    // application's MenuBarModel (Main.cpp) needs nothing else from here.
    enum class Action
    {
        newSong, openSong, openUst, openDemoSong, save, saveAs, exportWav, exportBundle, quickVideo, importMidi,
        closeSong,          // back to the empty song the app opens on
        closeFrontWindow,   // or the song, when the main window is in front (CloseShortcut.h)
        undo, redo,
        toggleBrowser, toggleDetails, openMixer, openPatternEditor, pluginManager, settings, soundLibrary,
        toggleTypingKeyboard, resetSound, openGuide, checkForUpdates, about, notices, analyzer, mixCheck, openVideo
    };

    virtual void perform (Action) = 0;

    // About and the third-party notices are the application's windows, not
    // this component's; the logo menu asks for them through these wherever
    // there is no menu bar to do it.
    std::function<void()> onShowAbout, onShowNotices;

    // Restarting the app, for a new language (see LanguageSettings.h): the
    // application's to do, after asking about unsaved changes. Left empty
    // where the app cannot reopen itself (the iPad).
    std::function<void()> onRestart;
    virtual bool isBrowserShown() const = 0;
    virtual bool areDetailsShown() const = 0;

    // Whether the computer keyboard plays notes (Cmd+K), for the menu's tick.
    virtual bool isTypingKeyboardOn() const = 0;

    // The songs opened or saved most recently, newest first, for the File
    // menus to list; file names rather than paths, because the paths make the
    // menu as wide as the deepest folder anyone keeps songs in. Files that
    // have since gone away are dropped, so an index into what this returns is
    // what openRecentSong takes.
    virtual juce::StringArray recentSongNames() = 0;
    virtual void openRecentSong (int index) = 0;

    // Empties the list, for good: the menus' "Clear Menu". Nothing is
    // deleted but the list itself, which lives only on this device.
    virtual void clearRecentSongs() = 0;

    // The songs that ship with the app (model::sampleSongNames()), opened by
    // their index in that list. Public for the same reason the recents are:
    // the menu bar, which is not part of this component, builds the list.
    virtual void openSampleSong (int index) = 0;

    // Experimental: plays one of carve-core's JSON songs and prints the
    // engine's callback load, then quits (CoreSongBench.cpp).
    virtual void startCoreSongBench (const juce::File& song, double seconds, int bufferSize) = 0;

    // Android's back button, one step: puts away what is in front of the song
    // (a window, the details, the roll on a phone). False with the song
    // itself in front, when it is the app that is left.
    virtual bool goBack() = 0;

    // Stops the song, for an app that goes out of sight and may not play there.
    virtual void stopPlaying() = 0;

    // A song the system handed the app: double-clicked in the Finder or
    // dropped on the Dock icon. Asks about unsaved work first, as Open does.
    virtual void openSongFromSystem (const juce::File&) = 0;

    // The Sound Library window, on `packId` if one is given; About opens it
    // on its credits.
    virtual void openSoundLibrary (const juce::String& packId = {}) = 0;
};

// The main component, made in MainComponent.cpp.
std::unique_ptr<juce::Component> createMainComponent (AudioDevices& devices);

} // namespace carve::app

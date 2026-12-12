#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include "TouchUi.h"
#include "AudioDevices.h"
#include "GeneratorController.h"
#include "GeneratorWindow.h"
#include "MixerWindow.h"
#include "VideoWindow.h"
#include "ClipPropertiesPanel.h"
#include "MissingMediaWindow.h"
#include "ExportWindow.h"
#include "TrackBouncer.h"
#include "BounceProgressWindow.h"
#include "MidiInputController.h"
#include "MidiImportThread.h"
#include "UpdateChecker.h"
#include "SettingsWindow.h"
#include "SoundLibrary.h"
#include "SoundLibraryWindow.h"
#include "PlaylistComponent.h"
#include "ShortcutHelpBar.h"
#include "ActivityIndicator.h"
#include "TransientMessage.h"
#include "PlaylistEmptyHint.h"
#include "PluginWindows.h"
#include "SampleBrowser.h"
#include "TransportBar.h"
#include "OnScreenKeyboard.h"
#include "model/SongModel.h"
#include "sync/ModelInstances.h"
#include "sync/EditSync.h"
#include "plugins/ReferencePlayerPlugin.h"
#include "plugins/MasterAnalyzerPlugin.h"
#include "AnalyzerWindow.h"
#include "MixCheckWindow.h"
#include "MainComponentActions.h"

namespace carve::sync { class CorePlayback; }

namespace carve::app
{

class MainComponent : public juce::Component,
                      public MainComponentActions,
                      private juce::Timer,
                      private juce::ValueTree::Listener
{
public:
    MainComponent (te::Engine& engineToUse, AudioDevices& devicesToUse);
    ~MainComponent() override;

    void resized() override;
    void parentHierarchyChanged() override;
    bool keyPressed (const juce::KeyPress&) override;

    // What the application asks of this component (MainComponentActions.h).
    void confirmDiscardChanges (std::function<void (bool goAhead)> onResolved) override;
    void perform (Action) override;
    bool isBrowserShown() const override  { return browser.isVisible(); }
    bool isTypingKeyboardOn() const override;
    juce::StringArray recentSongNames() override;
    void openRecentSong (int index) override;
    void clearRecentSongs() override;
    void openSampleSong (int index) override;
    void openSongFromSystem (const juce::File&) override;

    void startCoreSongBench (const juce::File& song, double seconds, int bufferSize) override;

private:
    void timerCallback() override;

    // The one place a new song arrives, whether from disk or the demo builder.
    void loadSong (model::Song newSong, juce::File sourceFile = {});

    // After a load: tries the song's own folder for any media it could not
    // find, and lists whatever is still missing for the user to relink.
    void checkForMissingMedia();
    void selectionChanged (const juce::String& generatorId, const juce::String& patternId);

    // Any edit at all reaches the song tree, so that is one thing that sends
    // "unsaved" to be worked out again (the other is a plugin's knob, see
    // timerCallback). The video is drawn from the song too, so it is told
    // the same way.
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { markDirty(); videoChanged(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override              { markDirty(); videoChanged(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override       { markDirty(); videoChanged(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override               { markDirty(); videoChanged(); }
    void valueTreeParentChanged (juce::ValueTree&) override                             {}

    void markDirty();
    void updateDocumentDisplay();

    // "Unsaved" is not a flag that edits raise and a save lowers: it is
    // whether the song, with the live plugins' state copied in, differs from
    // what was last loaded or saved (model::isSameDocument). So undoing back
    // to the save point is clean again, and a knob turned on an instrument --
    // which changes only the plugin, never the song tree -- is a change.
    juce::ValueTree capturedDocument();
    void refreshUnsavedChanges();
    void markSaved();
    void updateUnsavedState();   // from the timer

    // onDone is told whether the song actually reached disk: a cancelled file
    // chooser and a failed write both answer false, so a caller that was going
    // to throw the document away afterwards can stop instead.
    void saveSong (std::function<void (bool saved)> onDone = {});
    void saveSongAs (std::function<void (bool saved)> onDone = {});
    // The iPad's Save As and the folder it saves into (see AppFiles.h): the
    // app's Documents, or a folder the user handed over in Files.
    // `inChosenFolder`: the chosen folder even where the song's own one could
    // be written to -- the box comes back that way once a folder is picked.
    void saveSongIntoFolder (std::function<void (bool)> onDone, bool inChosenFolder = false);
    void chooseSongFolder (std::function<void()> onChosen);
    juce::File songSaveFolder() const;
    bool writeSongTo (const juce::File& file);
    void newSong();
    void openSong();
    void openSongFile (const juce::File&);   // says so first (ActivityIndicator::runAfterShowing)
    void openSongFileNow (const juce::File&);

    // Where the song choosers open, kept apart from the folder the sample
    // choosers remember so that browsing samples does not drag the song's
    // Open / Save along with it.
    juce::File songBrowseDirectory() const;
    void rememberSongDirectory (const juce::File& songFile);

    // Every song that reaches or comes off disk goes on the recent list, which
    // lives in the same properties file as the folder above.
    void rememberRecentSong (const juce::File& songFile);
    void restoreRecentSongs();
    void openDemoSong();
    void openPluginManager();
    void openSettings();

public:
    // The Sound Library window, on `packId` if one is given. Public so About
    // can open it on its credits.
    void openSoundLibrary (const juce::String& packId = {}) override;

private:
    void openPatternEditor();

    // Capture (Shift+Cmd+R): the last phrase played becomes a new pattern of
    // the selected generator, selected on the spot -- so in Pattern mode it is
    // looping before the hands are back on the keys.
    void capturePlayed();
    void toggleTypingKeyboard();
    void openGuide();

    // Every undo and redo in the app, which first put the live instruments'
    // knobs into the song (see undoOrRedo).
    void undo();
    void redo();
    void undoOrRedo (bool isUndo);

    // One window per selection, the tab picking which half is in front. The
    // pattern editor above and the playlist's label double-click land here.
    void openGeneratorWindow (GeneratorWindow::Tab);
    void retargetGeneratorWindow();
    void openMixer();
    void openExport();

    // The song and every file it uses, in one zip (see model/SongBundle.h):
    // where the user says on the desktop, into Exports on the iPad.
    void exportSongBundle();
    void writeSongBundleTo (const juce::File& zipFile);

    // A MIDI file added to the song, a generator per part (see
    // model/MidiSongImport.h): from the File menu's chooser, or dropped on
    // the playlist. One undo step. Read and built on a thread of its own
    // (MidiImportThread); finishMidiImport puts it in the song.
    void importMidiSong();

    // Whether a newer Carve DAW is out (UpdateFeed.h). userAsked: from the
    // menu, so it says what it found either way, skip or not; otherwise the
    // daily check of its own, which says something only about a new version,
    // and only if the user allowed it -- askAboutUpdateChecks asks that once.
    void checkForUpdates (bool userAsked);
    void finishUpdateCheck (UpdateChecker::Outcome, bool userAsked);
    void offerUpdate (const updates::Release&);
    void startupUpdateCheck();
    void askAboutUpdateChecks();
    void importMidiSongFrom (const juce::File&);
    void finishMidiImport (MidiImportThread::Outcome);

    // The Video window, and keeping it (and the button that opens it) in
    // step with the song and with what plays.
    void openVideo();
    void videoChanged();

    // The song's visual samplers as the Video window draws them and their
    // pads light, rebuilt on first use after videoChanged().
    const visual::VisualScene& getVisualScene();
    double getPlayheadSeconds() const;

    // Bounce: one generator's track rendered on its own into
    // Exports/Bounces, then made a new slicer of (toSlicer) or shown in the
    // browser. From the generator menu it covers what bounceRangeFor says --
    // in Pattern mode the current pattern once, in Song mode the loop range
    // or else the whole song; from a clip's menu, that clip in the song.
    struct BounceRange
    {
        double startBeat = 0.0, endBeat = 0.0;
        bool fromSong = false;       // the song, even in Pattern mode
        juce::String description;    // for the menu: "Bars 5-8 (Loop)"
    };

    std::optional<BounceRange> bounceRangeFor (const juce::String& generatorId, juce::String& whyNot) const;
    void bounceGenerator (const juce::String& generatorId, bool toSlicer);
    void bounceClip (const model::PlaylistClip&, bool toSlicer);
    void startBounce (const juce::String& generatorId, const BounceRange&, bool toSlicer);
    void previewNote (int pitch, int velocity);

    // The sample browser down the left of the playlist, shown or not; the
    // choice is remembered between sessions by the browser itself.
    void toggleBrowser();
    void setBrowserShown (bool shown);

    // On a touch screen the clip panel is put away until asked for; on the
    // desktop it is always there. Where the playlist would be left a strip
    // beside it and the browser -- an iPad held upright -- it is a drawer
    // over the playlist rather than a column that takes its width (see
    // resized). The browser is always a column.
    void toggleProperties();
    void setPropertiesShown (bool shown);
    bool propertiesShown = ! isTouchUi;

    // The touch build's piano along the bottom (see OnScreenKeyboard.h).
    void setScreenKeyboardShown (bool shown);
    std::unique_ptr<OnScreenKeyboard> screenKeyboard;

    // Shortcuts that work from anywhere, appended after whatever the focused
    // view contributes.
    static std::vector<ShortcutHelpBar::Entry> globalShortcutHelp()
    {
        // Undo and save go without saying: they are where every app has them.
        return { { "Space", "play/stop" },
                 { "Cmd+E", "export" },
                 { "Cmd+B", "browser" } };
    }
    bool handleGlobalKey (const juce::KeyPress&);

    // Ruler seeks. The playlist's ruler names a song beat outright; the piano
    // roll's names a beat inside the edited pattern, which lands on that beat
    // of the pattern's earliest placement -- a pattern that is not placed has
    // no position in the song, so that seek goes nowhere.
    void seekToSongBeat (double beat);
    void seekToPatternBeat (double patternBeat);

    // Where in the selected pattern the transport is, or nothing while it is
    // outside every placement of it. Drives the roll's playhead.
    std::optional<double> patternBeatOfPlayhead (double songBeat) const;

    // Pattern mode (the transport bar's Pattern / Song switch): the Edit is
    // built around every generator's current pattern rather than the
    // playlist, and follows the pattern pickers while the mode is on.
    // Pattern mode is where the work happens: a part is written by looping it
    // against the others, and the playlist is what it is arranged into
    // afterwards. Starting in Song mode meant a new song's first Play was
    // silence, because nothing has been placed yet. Each song keeps the one
    // it was left in (Song::getSavedPatternMode), and loadSong puts it back.
    bool patternMode = true;

    // While loadSong sets the switch from the song: see onPlayModeChanged.
    bool restoringPlayMode = false;

    // While an export renders: the Edit plays the song even in Pattern mode
    // (see ExportComponent::onRenderingChanged).
    bool exportingSong = false;

    // Mastering mode (shift-cmd-M, the mixer's MASTERING header): whether the song's mastering chain is heard.
    // Off by default and not saved -- it is a way of listening. A mixdown
    // export goes through the chain either way.
    bool masteringMode = false;
    void setMasteringMode (bool on);
    void updateAudition();
    double auditionLengthBeats() const;

    // Reference tracks (Generator::referenceType): what the reference player
    // at the end of the master plays, and when -- while one is soloed. The
    // player is the app's, put on the master and kept last there.
    te::Plugin::Ptr referencePlayerPlugin;
    plugins::ReferencePlayerPlugin* referencePlayer = nullptr;
    juce::String pushedReference;
    juce::String lastSoloedReference;   // what backslash flips

    // The mastering analyzer: its measuring plugin, after the reference
    // player at the very end of the master, and its window.
    te::Plugin::Ptr analyzerPlugin;
    plugins::MasterAnalyzerPlugin* analyzer = nullptr;
    std::unique_ptr<AnalyzerWindow> analyzerWindow;
    void openAnalyzer();

    // Points the meters at carve-core while it plays, back at tracktion's
    // measurers when it does not.
    void updatePeakSources();
    // Takes carve-core off the device while an export or a bounce renders
    // the Edit's plugins through tracktion, and puts it back after.
    void updateCoreSuspension();
    // Whether carve-core plays the song (and so renders its exports).
    bool playsWithCarveCore() const;

   #ifdef CARVE_RUST_WAVETABLE
    // Mix Check (MixCheckWindow.h): carve-core's analysis of the song,
    // redone after each edit while the window is open.
    std::unique_ptr<MixCheckWindow> mixCheckWindow;
    void openMixCheck();

    // carve-core playing the song in tracktion's place: an experiment, on
    // from Settings > Experimental (kept for the next launch) or with
    // CARVE_CORE_PLAYBACK=1. The engine, the transport the bar drives it
    // by, and the song handed to it again after each edit.
    std::unique_ptr<sync::CorePlayback> corePlayback;
    std::unique_ptr<OtherTransport> coreTransport;
    bool coreReloadPending = false;
    bool startCorePlayback();
    void stopCorePlayback();
    void reloadCorePlayback();
    // Switches engines now, playing or not; true when carve-core plays after.
    bool setCorePlayback (bool on);
   #endif
    void coreSongChanged();
    void mixCheckSongChanged();

    void keepReferencePlayerLast();
    void updateReferencePlayer();
    void toggleReferenceSolo();

    te::Engine& engine;
    AudioDevices& devices;
    std::unique_ptr<te::Edit> edit;
    std::unique_ptr<juce::Timer> coreSongBench;   // see startCoreSongBench
    juce::UndoManager undoManager;
    model::Song song { model::Song::create ("Untitled") };
    std::unique_ptr<sync::EditSync> editSync;

    // The file the song came from / goes back to on Cmd-S; empty until it has
    // been saved once.
    juce::File currentFile;
    bool hasUnsavedChanges = false;      // as of the last refreshUnsavedChanges
    juce::ValueTree savedDocument;       // capturedDocument() at the last load or save
    bool unsavedCheckPending = false;
    juce::uint32 lastUnsavedCheckMs = 0;

    // A load's baseline is taken again once, a moment later, unless the user
    // has edited meanwhile: some instruments settle their own tree from a
    // message-loop callback after they are built (a sampler reading its
    // sounds), and that is not something the user did.
    juce::uint32 settleBaselineAtMs = 0;

    // A knob on a built-in plugin, or a preset picked in one, changes the
    // plugin's own tree in the Edit and nothing in the song. An external
    // plugin's knob reaches the Edit as its changed flag (polled in
    // timerCallback).
    struct PluginStateWatcher : juce::ValueTree::Listener
    {
        std::function<void()> onChange;

        void valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier&) override  { heard (tree); }
        void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&) override            { heard (parent); }
        void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int) override     { heard (parent); }

        void heard (juce::ValueTree tree)
        {
            for (; tree.isValid(); tree = tree.getParent())
                if (tree.hasType (te::IDs::PLUGIN))
                {
                    if (onChange)
                        onChange();

                    return;
                }
        }
    };

    PluginStateWatcher pluginStateWatcher;
    juce::ValueTree watchedEditState;   // after the watcher: let go of it first

    // While the live plugin state is copied into the song for an export:
    // the tree changes, the document does not (see openExport).
    bool capturingPluginState = false;

    // Restored from the properties file on construction and written back on
    // every change, so the File menu's Open Recent survives a restart.
    juce::RecentlyOpenedFilesList recentSongs;

    std::unique_ptr<TransportBar> transportBar;
    std::unique_ptr<GeneratorController> generatorController;
    PlaylistComponent playlist { undoManager };
    juce::Viewport playlistViewport;
    ClipPropertiesPanel clipProperties { undoManager };
    SampleBrowser browser { devices.getDeviceManager() };
    ShortcutHelpBar helpBar;

    // Touch only: the help bar has no room there, so this shows what it
    // would in a callout (ShortcutHelpBar::HelpList).
    juce::TextButton gestureHelpButton { "?" };

    // Under the playlist's rows while it has nothing in it.
    PlaylistEmptyHint emptyHint;
    void updateEmptyHint();
    void showSampleSongMenu (juce::Rectangle<int> screenArea);

    // A shortcut's "nothing to do" and other passing news (TransientMessage.h).
    TransientMessage transientMessage;

    // What is still being worked on in the background (ActivityIndicator.h).
    ActivityIndicator activity;
    RemainingWork voiceNotesLeft;
    void addActivitySources();
    void showTransientMessage (const juce::String& text, const juce::String& buttonText = {},
                               std::function<void()> buttonAction = {});

    // What the playlist last asked the help bar to show, so the bar can go
    // back to it when the pointer leaves the browser.
    std::vector<ShortcutHelpBar::Entry> playlistHelpEntries;

    juce::String selectedGeneratorId, selectedPatternId;

    std::shared_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<PluginScanWindow> pluginScanWindow;
    std::unique_ptr<GeneratorWindow> generatorWindow;
    std::unique_ptr<MixerWindow> mixerWindow;
    std::unique_ptr<VideoWindow> videoWindow;
    visual::VisualScene visualScene;
    bool visualSceneIsStale = true;
    std::unique_ptr<ExportWindow> exportWindow;
    // The import under way, and the song it was started for: a song opened
    // meanwhile does not get it.
    std::unique_ptr<MidiImportThread> midiImport;

    // The update check under way, if one is.
    std::unique_ptr<UpdateChecker> updateChecker;
    bool updateCheckUserAsked = false;
    juce::ValueTree midiImportTarget;

    std::unique_ptr<TrackBouncer> bouncer;   // after the Edit it renders, so it goes first
    std::unique_ptr<BounceProgressWindow> bounceWindow;   // while one runs

    // While a bounce renders: the Edit is left as it was when it started,
    // whatever pattern is picked meanwhile.
    bool bouncing = false;
    bool bounceFromSong = false;   // and the Edit was switched to the song for it
    std::unique_ptr<SettingsWindow> settingsWindow;

    // The downloadable voicebanks and SoundFonts. Made at start-up, which
    // only reads the disk: the Inst tabs list what is installed.
    std::unique_ptr<SoundLibrary> soundLibrary;
    std::unique_ptr<SoundLibraryWindow> soundLibraryWindow;

    // Live MIDI in, and recording it into whatever is playing. Declared after
    // the Edit it plays into and before the windows that can outlive a song.
    std::unique_ptr<MidiInputController> midiInput;
    std::unique_ptr<MissingMediaWindow> missingMediaWindow;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

} // namespace carve::app

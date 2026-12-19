#include "MainComponent.h"
#include "AppSettings.h"
#include "MessageBoxes.h"
#include "base/PerfProbe.h"
#include "SampleSongMenu.h"
#include "KeyNames.h"

#include "sync/ModelInstances.h"
#include "sync/SongPlugins.h"
#include "sync/TempoMap.h"

#include "AppSetup.h"
#include "SandboxAccess.h"
#include "AppFiles.h"
#include "FactoryContent.h"
#include "model/DemoSong.h"
#include "model/MidiSongImport.h"
#include "model/SampleSongs.h"
#include "model/SongBundle.h"

#include "plugins/LiveShared.h"
#include "sync/CoreRender.h"

namespace carve::app
{

namespace
{
    // The bar's transport over carve-core's playback.
    class CoreTransport final : public OtherTransport,
                                public MidiInputController::OtherEngine
    {
    public:
        explicit CoreTransport (sync::CorePlayback& p) : playback (p) {}

        bool isPlaying() const override              { return playback.isPlaying(); }
        void play() override                         { playback.play(); }
        void stop() override                         { playback.stop(); }
        double getPosition() override                { return playback.getPosition(); }
        void setPosition (double seconds) override   { playback.setPosition (seconds); }

        void setLoop (bool looping, double start, double end) override
        {
            // The range is set before it is known (an empty one at first):
            // carve-core refuses a loop shorter than a sample.
            playback.setLoop (looping && end > start, start, end);
        }

        double getPlayheadSeconds() override  { return playback.isPlaying() ? playback.getPosition() : -1.0; }

        void playLive (const juce::String& generatorId, int pitch, int velocity) override
        {
            playback.playLive (generatorId, pitch, velocity);
        }

    private:
        sync::CorePlayback& playback;
    };
}

//==============================================================================
// The recent songs, in the same properties file. juce::RecentlyOpenedFilesList
// does the ordering and the de-duplicating; all that is kept is its string.
// The properties file is the app's own settings on this device -- the list is
// never synced anywhere.
static constexpr const char* recentSongsKey = "recentSongs";

MainComponent::MainComponent (AudioDevices& devicesToUse)
    : devices (devicesToUse)
{
    // The reference player and, after it, the analyzer: the app's own two at
    // the master's end, which carve-core plays (Listening::monitors) from
    // the Shared LiveShared keeps under these keys. These load the files and
    // are what the windows read.
    referencePlayer = std::make_unique<plugins::ReferencePlayer> (plugins::LiveShared::effectKey (sync::referencePlayerEffectId));
    analyzer = std::make_unique<plugins::MasterAnalyzer> (plugins::LiveShared::effectKey (sync::masterAnalyzerEffectId));

    transportBar = std::make_unique<TransportBar> (song, undoManager);
    transportBar->onNew = [this] { newSong(); };
    transportBar->onSave = [this] { saveSong(); };
    transportBar->onUndo = [this] { undo(); };
    transportBar->onRedo = [this] { redo(); };
    transportBar->onSaveAs = [this] { saveSongAs(); };
    transportBar->onOpen = [this] { openSong(); };
    transportBar->onOpenDemo = [this] { openDemoSong(); };
    transportBar->getRecentSongs = [this] { return recentSongNames(); };
    transportBar->onOpenRecent = [this] (int index) { openRecentSong (index); };
    transportBar->onClearRecent = [this] { clearRecentSongs(); };
    transportBar->onOpenSampleSong = [this] (int index) { openSampleSong (index); };
    transportBar->onSettings = [this] { openSettings(); };
    transportBar->onResetSound = [this] { resetSound(); };
    transportBar->onSoundLibrary = [this] { openSoundLibrary(); };
    transportBar->onAbout = [this] { if (onShowAbout) onShowAbout(); };
    transportBar->onNotices = [this] { if (onShowNotices) onShowNotices(); };

    recentSongs.setMaxNumberOfItems (10);
    restoreRecentSongs();

    // Live MIDI in. Built before the controller below so that the selection
    // callbacks, which fire from it, always have somewhere to point.
    midiInput = std::make_unique<MidiInputController> (&devices.getMidiInputs(), song, undoManager);
    midiInput->onRecordingChanged = [this] (bool isRecording)
    {
        transportBar->setRecording (isRecording);
    };
    transportBar->onRecordToggled = [this] (bool shouldRecord)
    {
        midiInput->setRecording (shouldRecord);
    };
    transportBar->setRecordAvailable (midiInput->hasMidiInput());
    transportBar->onCapture = [this] { capturePlayed(); };

    soundLibrary = std::make_unique<SoundLibrary>();
    generatorController = std::make_unique<GeneratorController> (song, undoManager);
    generatorController->setSoundLibrary (soundLibrary.get());
    generatorController->onSelectionChanged = [this] (const juce::String& generatorId,
                                             const juce::String& patternId)
    {
        selectionChanged (generatorId, patternId);
    };
    generatorController->onManagePlugins = [this] { openPluginManager(); };
    generatorController->runAfterShowing = [this] (const juce::String& text, std::function<void()> work)
    {
        activity.runAfterShowing (text, std::move (work));
    };
    generatorController->onOpenSoundLibrary = [this] { openSoundLibrary(); };

    // Before a generator is copied: the copy is made from the song, and the
    // knobs turned since the last save are only in the live plugins. Not an
    // edit of its own -- the copy that follows is.
    generatorController->onBounceRequested = [this] (const juce::String& generatorId, bool toSlicer)
    {
        bounceGenerator (generatorId, toSlicer);
    };
    generatorController->describeBounce = [this] (const juce::String& generatorId, juce::String& whyNot)
    {
        const auto range = bounceRangeFor (generatorId, whyNot);
        return range ? range->description : juce::String();
    };
    playlist.onBounceClip = [this] (const model::PlaylistClip& clip, bool toSlicer)
    {
        bounceClip (clip, toSlicer);
    };

    generatorController->onStoreHostedPluginStates = [this] { storeHostedPluginStates(); };

    // A sampler, SoundFont player or singer made empty: straight to the tab
    // that fills it, rather than a file chooser holding everything up.
    generatorController->onOpenInstrumentForSetup = [this]
    {
        openGeneratorWindow (GeneratorWindow::Tab::instrument);
    };

    // The pattern list changes without the selection moving (a rename, a
    // pattern made on another generator); the controller's refresh already
    // runs then, so it restocks the window's picker and pads too.
    generatorController->onPatternsChanged = [this]
    {
        if (generatorWindow != nullptr)
            generatorWindow->updatePatterns (song.findGenerator (selectedGeneratorId),
                                             selectedPatternId);

        // Pattern mode plays a pattern of every generator, not only the
        // selected one, so a pattern deleted or restored on another generator
        // changes what it should play without moving the selection. Cheap
        // when nothing did: setAudition compares by value.
        if (patternMode)
            updateAudition();
    };

    transportBar->onOpenMixer = [this] { openMixer(); };
    transportBar->onOpenVideo = [this] { openVideo(); };
    transportBar->onOpenAnalyzer = [this] { openAnalyzer(); };
    transportBar->onOpenMixCheck = [this] { openMixCheck(); };
    transportBar->onPlayModeChanged = [this] (bool on)
    {
        // Kept in the song, so it opens this way again -- unless this is
        // loadSong putting back what the song already says, or choosing for
        // one that says nothing, which is no reason to write to it.
        if (! restoringPlayMode)
            song.setSavedPatternMode (on);

        patternMode = on;
        midiInput->setPatternMode (on);
        updateAudition();
    };
    transportBar->getAuditionLengthBeats = [this] { return auditionLengthBeats(); };
    transportBar->onExport = [this] { openExport(); };
    transportBar->onExportBundle = [this] { exportSongBundle(); };
    transportBar->onImportMidi = [this] { importMidiSong(); };
    transportBar->onToggleBrowser = [this] { toggleBrowser(); };
    transportBar->onToggleProperties = [this] { toggleProperties(); };
    transportBar->onToggleKeyboard = [this]
    {
        if (isTouchUi)
            setScreenKeyboardShown (screenKeyboard == nullptr || ! screenKeyboard->isVisible());
        else
            toggleTypingKeyboard();
    };
    transportBar->onToggleMastering = [this] { setMasteringMode (! masteringMode); };

    // No output device -- none plugged in, or the one in the settings gone
    // -- and Play used to start a transport nobody could hear, which looks
    // exactly like a song that is silent.
    transportBar->onAboutToPlay = [this]
    {
        if (devices.getDeviceManager().getCurrentAudioDevice() != nullptr)
            return true;

        showTransientMessage (TRANS ("No audio output device, so nothing can be heard"), TRANS ("Settings..."),
                              [this] { openSettings(); });
        return false;
    };
    transportBar->onOpenGuide = [this] { openGuide(); };

    if constexpr (updates::available)
        transportBar->onCheckForUpdates = [this] { checkForUpdates (true); };

    playlist.onSelectGenerator = [this] (const juce::String& generatorId)
    {
        generatorController->selectGenerator (generatorId);
    };

    // Double-clicking a row label opens the generator itself, so the Inst tab;
    // a clip's double click below opens the pattern it plays instead.
    playlist.onOpenGenerator = [this] (const juce::String& generatorId)
    {
        generatorController->selectGenerator (generatorId);
        openGeneratorWindow (GeneratorWindow::Tab::instrument);
    };

    playlist.onAddGenerator = [this] (juce::Rectangle<int> screenArea)
    {
        generatorController->showAddGeneratorMenu (screenArea);
    };

    generatorController->getPlayheadBeat = [this] { return song.beatsFromSeconds (getPlayheadSeconds()); };

    playlist.onGeneratorMenu = [this] (const juce::String& generatorId, juce::Rectangle<int> screenArea)
    {
        generatorController->showGeneratorMenu (generatorId, screenArea);
    };

    playlist.onSeek = [this] (double beat) { seekToSongBeat (beat); };

    // Double-clicking a clip edits the pattern it plays: make that pattern the
    // selection, then open (or retarget) the pattern editor on it.
    playlist.onSelectPattern = [this] (const juce::String& generatorId,
                                       const juce::String& patternId)
    {
        generatorController->selectGenerator (generatorId);
        generatorController->selectPattern (patternId);
    };

    playlist.onEditPattern = [this] (const juce::String& generatorId,
                                     const juce::String& patternId)
    {
        generatorController->selectGenerator (generatorId);
        generatorController->selectPattern (patternId);
        openPatternEditor();
    };

    playlistViewport.setViewedComponent (&playlist, false);
    leaveDragsToContent (playlistViewport);

    addAndMakeVisible (*transportBar);
    // The automation lane's parameter menu: names and ranges come from the
    // plugins' tables and the external plugins' instances (CoreSong.h), which
    // the playlist deliberately cannot reach.
    playlist.getAutomatableParams = [this] (const juce::String& generatorId)
    {
        std::vector<PlaylistComponent::AutomatableParamInfo> result;
        const auto generator = song.findGenerator (generatorId);

        // A generator that makes no sound (a visual sampler) has nothing to
        // automate: no fader, no pan, no plugins.
        if (! generator || ! generator->makesSound())
            return result;

        result.push_back ({ model::AutomationLane::volumeTarget, {}, "Volume", 0.0f, 1.0f, 0.65f });
        result.push_back ({ model::AutomationLane::panTarget, {}, "Pan", -1.0f, 1.0f, 0.0f });

        for (const auto& p : sync::automatableParametersOf (song, *generator, " (inst)"))
            result.push_back ({ p.target, p.paramId, p.name, p.minimum, p.maximum, p.current, p.reversed });

        return result;
    };

    playlist.onClipSelectionChanged = [this] (const std::vector<model::PlaylistItem>& items)
    {
        clipProperties.setSelection (items);
    };

    // A flipbook clip opens its editor; any other picture has nothing to open.
    playlist.onEditVisualClip = [this] (const model::VisualClip& clip)
    {
        if (visual::Flipbook::isFlipbookFile (clip.getFile()))
            generatorController->editFlipbook (clip.getFile());
    };

    browser.onNewFlipbook = [this] (const juce::File& folder)
    {
        generatorController->newFlipbookIn (folder);
    };

    playlist.onNewFlipbook = [this] (const juce::String& generatorId, double startBeat, double lengthBeats)
    {
        if (auto generator = song.findGenerator (generatorId))
            generatorController->newFlipbook (*generator, startBeat, lengthBeats);
    };

    clipProperties.onEditFlipbook = [this] (const juce::File& file)
    {
        generatorController->editFlipbook (file);
    };

    // carve-core reads a file again once it has been written since (its
    // player keeps files by path and time): a reload is all it takes.
    clipProperties.onReloadAudioClip = [this] (const juce::String&)
    {
        coreSongChanged();
        playlist.invalidateWaveforms();
    };

    // The playlist knows the current tool; the global shortcuts are ours, and
    // go last because the bar drops whatever doesn't fit.
    playlist.onShortcutHelpChanged = [this] (std::vector<ShortcutHelpBar::Entry> entries)
    {
        for (auto& global : globalShortcutHelp())
            entries.push_back (global);

        playlistHelpEntries = entries;
        helpBar.setEntries (std::move (entries));
    };

    // The browser takes the bar over while the pointer is on it and hands it
    // back (an empty list) on leaving: the playlist only re-sends its entries
    // when they change, so the bar has to remember them for it.
    browser.onShortcutHelpChanged = [this] (std::vector<ShortcutHelpBar::Entry> entries)
    {
        helpBar.setEntries (entries.empty() ? playlistHelpEntries : std::move (entries));
    };

    // Double-clicking a file in the browser loads it: into the selected
    // sampler, onto the selected kit's next empty pad, or as a new sampler;
    // a picture onto the selected video track, or a new one.
    browser.onFileActivated = [this] (const juce::File& file)
    {
        generatorController->loadSampleIntoSelected (file);
    };

    generatorController->onPicturePlaced = [this]
    {
        if (patternMode)
            transportBar->setPatternMode (false);
    };

    addAndMakeVisible (playlistViewport);
    addAndMakeVisible (transportBar->getTransportStrip());
    addChildComponent (clipProperties);
    addChildComponent (browser);
    setPropertiesShown (propertiesShown);
    addAndMakeVisible (helpBar);
    addChildComponent (emptyHint);

    if (isTouchUi)
    {
        addAndMakeVisible (gestureHelpButton);
        gestureHelpButton.setTitle (TRANS ("Gestures"));
        gestureHelpButton.onClick = [this]
        {
            juce::CallOutBox::launchAsynchronously (std::make_unique<ShortcutHelpBar::HelpList> (helpBar.getEntries()),
                                                    gestureHelpButton.getBounds(), this);
        };
    }

    emptyHint.onShowSampleSongs = [this] (juce::Rectangle<int> area) { showSampleSongMenu (area); };
    emptyHint.onOpenGuide = [this] { openGuide(); };
    addChildComponent (transientMessage);
    addChildComponent (activity);
    addChildComponent (songDropOverlay);
    addActivitySources();

    playlist.onNothingToPaste = [this]
    {
        showTransientMessage (TRANS ("Nothing to paste: copy clips first (Cmd+C)"));
    };

    helpBar.setEntries (globalShortcutHelp());
    playlistHelpEntries = globalShortcutHelp();
    setBrowserShown (browser.wasShownLastSession());

    // carve-core plays the song: the only engine there is. The switch that
    // chose it ("corePlayback" in the settings) is gone; a stored value is
    // ignored.
    startCorePlayback();

    // An empty song, not the demo: the app opens on the user's next piece,
    // and the demo is a menu item away for anyone who wants to see one.
    loadSong (model::Song::create ("Untitled"));

    setWantsKeyboardFocus (true);
    startTimerHz (30);
    setSize (1320, 640);   // room for the browser beside the playlist

    // A moment after the window is up, not while it is being built: the
    // question about checking for updates is a window of its own.
    juce::Timer::callAfterDelay (2000, [safe = juce::Component::SafePointer (this)]
    {
        if (safe != nullptr)
            safe->startupUpdateCheck();
    });
}

MainComponent::~MainComponent()
{
    song.state.removeListener (this);
    transportBar->getTransport().stop();
    // Before the song whose plugins it plays, and before the bar stops
    // pointing at it.
    transportBar->getTransport().use (nullptr);
    midiInput->setOtherEngine (nullptr);
    coreTransport.reset();
    corePlayback.reset();
}

void MainComponent::loadSong (model::Song newSong, juce::File sourceFile)
{
    transportBar->getTransport().stop();

    // Nothing of the old song plays on into this one, not even an instrument
    // whose ids match (the same file opened again, or a copy of it): a note
    // stuck in the old one would sound on in the new.
    if (corePlayback != nullptr)
        corePlayback->startOver();

    // The transport outlives the song: without this the
    // new song opens wherever the last one was stopped, often past its end.
    transportBar->getTransport().setPosition (0.0);

    // Its result would land in the song that replaces this one.
    if (bouncer != nullptr)
        bouncer->cancel();

    bounceWindow.reset();

    generatorWindow.reset();
    mixerWindow.reset();
    videoWindow.reset();
    exportWindow.reset();
    missingMediaWindow.reset();   // it was about the song that just went away
    undoManager.clearUndoHistory();
    lastSoloedReference.clear();   // an id from the song going away

    song.state.removeListener (this);
    song = std::move (newSong);

    // With the history empty, the one moment instrument states left over from
    // a replace-and-undo can be dropped (see Generator::getInternalState).
    sync::dropStaleInstrumentStates (song);
    song.state.addListener (this);
    mixCheckSongChanged();

    // Before the sync: a recording still running would otherwise write its
    // last note into a pattern that has just been replaced.
    midiInput->setSong (song);

    // The old sync first: it lets go of what it kept for the old song's
    // plugins (plugins::LiveShared) before the new one keeps its own, which
    // may have the same ids (the same file, opened again).
    liveSync.reset();

    // What carve-core plays from beside the song: an external plugin's
    // instance, restored from the song, and the rest (sync/LiveSync.h).
    liveSync = std::make_unique<sync::LiveSync> (song);
    liveSync->setSampleRate (AudioDevices::currentSampleRate());

    // An external plugin's own knob: nothing in the song moves, but what a
    // save would store of it may have, so the document is compared again.
    // A new latency is a new song for carve-core, which lines the tracks
    // up for it as it loads.
    // An external plugin's instance is made a moment after the generator
    // that plays it (LiveSync coalesces): a window opened on it looks again.
    // Cheap when nothing changed: setGenerator returns early.
    liveSync->onFilled = [this]
    {
        if (generatorWindow != nullptr)
            retargetGeneratorWindow();
    };

    liveSync->onHostedPluginChanged = [this] (bool latencyChanged)
    {
        unsavedCheckPending = true;
        mixCheckSongChanged();
        if (latencyChanged)
            coreSongChanged();
    };

    // A song opens in the mode it was left in. One that never said: if it
    // has been arranged, Song mode, so the first Space plays it as arranged
    // rather than looping one pattern; with nothing on the playlist, Pattern
    // mode, the only mode that plays anything in it. The switch's callback
    // re-runs the audition, so the call below only matters when the mode
    // was already right.
    if (const auto wanted = song.getSavedPatternMode().value_or (song.getLengthBeats() <= 0.0);
        wanted != patternMode)
    {
        const juce::ScopedValueSetter<bool> restoring (restoringPlayMode, true);
        transportBar->setPatternMode (wanted);
    }

    updateAudition();
    videoChanged();

    transportBar->setSong (song);
    playlist.setSong (song);
    clipProperties.setSong (song);
    generatorController->setSong (song);   // fires onSelectionChanged -> updates piano roll

    // Last, because handing the song to the views can write to the tree and a
    // song that has just been loaded has nothing unsaved by definition.
    currentFile = std::move (sourceFile);
    markSaved();
    settleBaselineAtMs = juce::Time::getMillisecondCounter() + 1000;

    // After the flags above on purpose: a relink is a change to the document
    // the file on disk does not have, so it should count as unsaved.
    checkForMissingMedia();

    coreSongChanged();
}

void MainComponent::coreSongChanged()
{
    // Every change in one message-loop tick is one reload: a fader dragged,
    // or an undo replaying several changes, writes the song many times.
    if (corePlayback == nullptr || std::exchange (coreReloadPending, true))
        return;

    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer (this)]
    {
        if (safe != nullptr)
            safe->reloadCorePlayback();
    });
}

bool MainComponent::startCorePlayback()
{
    juce::String error;
    corePlayback = sync::CorePlayback::start (devices.getDeviceManager(), error);

    if (corePlayback == nullptr)
    {
        // Nothing plays then: the transport keeps its place for nobody.
        juce::Logger::writeToLog ("carve-core playback did not start: " + error);
        return false;
    }

    coreTransport = std::make_unique<CoreTransport> (*corePlayback);
    transportBar->getTransport().use (coreTransport.get());
    // Keys sound through carve-core, and a recording follows its playhead.
    midiInput->setOtherEngine (dynamic_cast<MidiInputController::OtherEngine*> (coreTransport.get()));
    updatePeakSources();
    juce::Logger::writeToLog ("carve-core plays the song");
    return true;
}

void MainComponent::reloadCorePlayback()
{
    coreReloadPending = false;

    // While suspended the song waits: loading makes and prepares instances
    // of the plugins the render is calling. It is loaded when let go.
    if (corePlayback == nullptr || liveSync == nullptr || corePlayback->isSuspended())
        return;

    const auto started = juce::Time::getMillisecondCounterHiRes();
    juce::String error;

    referencePlayer->setPlaybackRate (AudioDevices::currentSampleRate());
    analyzer->setSampleRate (AudioDevices::currentSampleRate());

    // What it plays from beside the song, made for the song as it is now.
    liveSync->setSampleRate (AudioDevices::currentSampleRate());
    liveSync->flush();

    // How the user listens -- Pattern mode, mastering: carve-core reads the
    // song and what LiveSync keeps beside it. (An export, the one time the
    // mastering differs, suspends the playback.)
    if (! corePlayback->load (song, error, { liveSync->getAudition(), masteringMode, coreMonitors }))
        juce::Logger::writeToLog ("carve-core playback: " + error);

    perf::record ("core.reload", juce::Time::getMillisecondCounterHiRes() - started);
    if (perf::enabled())
    {
        const auto& times = corePlayback->getLoadTimes();
        perf::record ("core.reload.convert", times.convert);
        perf::record ("core.reload.handover", times.handOver);
        perf::record ("core.reload.prepare", times.prepare);
        perf::record ("core.reload.replace", times.replace);
    }
}

void MainComponent::checkForMissingMedia()
{
    // The song's own folder first, without asking: a project moved with its
    // media whose relative paths no longer line up is the common case, and
    // the one the user cannot be expected to help with.
    if (currentFile != juce::File())
        song.relinkMissingMedia (currentFile.getParentDirectory(), nullptr);

    if (song.findMissingMedia().empty())
        return;

    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->missingMediaWindow.reset();
        });
    };

    // Deferred so the main window is on screen first: the constructor loads
    // the demo song through here before there is one.
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer (this),
                                      songHandle = song, closeWindow = std::move (onClose)]
    {
        // Only for the song that was loaded; a load that came in between
        // has had its own check.
        if (safe == nullptr || safe->song.state != songHandle.state)
            return;

        safe->missingMediaWindow = std::make_unique<MissingMediaWindow> (songHandle, closeWindow);
    });
}

void MainComponent::songTreeChanged (const juce::ValueTree& tree, const juce::Identifier* property)
{
    markDirty();
    videoChanged();

    // carve-core is handed the song again, but not for what it does not
    // play: the loop (the transport reads it off the model), the play mode
    // (the app acts on it through the audition), or the external plugins'
    // state copied in, which they already hold.
    if (capturingPluginState)
        return;

    if (property != nullptr && tree.hasType (model::ids::SONG)
         && (model::Song::isLoopProperty (*property) || model::Song::isTransportModeProperty (*property)))
        return;

    coreSongChanged();
}

void MainComponent::storeHostedPluginStates()
{
    if (liveSync == nullptr)
        return;

    const juce::ScopedValueSetter<bool> notAnEdit (capturingPluginState, true);
    liveSync->flush();
    sync::storeHostedPluginStates (song);
}

void MainComponent::markDirty()
{
    if (capturingPluginState)
        return;

    mixCheckSongChanged();

    // Worked out on the next timer tick rather than here: a fader drag
    // arrives on every mouse move.
    unsavedCheckPending = true;
    settleBaselineAtMs = 0;   // the user's doing, not an instrument settling
}

juce::ValueTree MainComponent::capturedDocument()
{
    auto document = song.state.createCopy();

    // What external plugins hold of their own, from the instances the sync
    // keeps for the song's plugins (filled first, so a plugin just added
    // has one).
    if (liveSync != nullptr)
    {
        liveSync->flush();
        sync::storeHostedPluginStates (model::Song (document));
    }

    // A state for an instrument the generator no longer plays is read by
    // nothing: one a capture wrote, without the undo manager, after a replace
    // that was then undone would otherwise leave the song "unsaved" (#150).
    // A copy, so taking them out touches no history.
    sync::dropStaleInstrumentStates (model::Song (document));

    return document;
}

void MainComponent::refreshUnsavedChanges()
{
    unsavedCheckPending = false;
    lastUnsavedCheckMs = juce::Time::getMillisecondCounter();

    const bool unsaved = ! model::isSameDocument (savedDocument, capturedDocument());

    if (unsaved != hasUnsavedChanges)
    {
        hasUnsavedChanges = unsaved;
        updateDocumentDisplay();
    }
}

void MainComponent::updateUnsavedState()
{
    const auto now = juce::Time::getMillisecondCounter();

    if (settleBaselineAtMs != 0 && now >= settleBaselineAtMs)
    {
        settleBaselineAtMs = 0;
        markSaved();
        return;
    }

    if (settleBaselineAtMs != 0)
        return;   // still settling: no "*" for what the instruments did on their own

    // A few times a second at most: each check copies the song and asks
    // every external plugin for its state. (An external plugin's own knob
    // asks for one through LiveSync::onHostedPluginChanged.)
    if (unsavedCheckPending && now - lastUnsavedCheckMs >= 250)
        refreshUnsavedChanges();
}

void MainComponent::undo()
{
    undoOrRedo (true);
}

void MainComponent::redo()
{
    undoOrRedo (false);
}

void MainComponent::undoOrRedo (bool isUndo)
{
    // An undo or redo that changes a generator's instrument has the sync
    // build another one, from what the song keeps for it. Carve's plugins keep
    // every setting in the song already (#153; spec/document.qnt, knobsKept);
    // an external plugin's own state goes in first, as before a replace. It is
    // written in place, which moves nothing the history remembers.
    storeHostedPluginStates();

    if (isUndo)
        undoManager.undo();
    else
        undoManager.redo();
}

void MainComponent::markSaved()
{
    savedDocument = capturedDocument();
    unsavedCheckPending = false;
    hasUnsavedChanges = false;
    updateDocumentDisplay();
}

void MainComponent::updateDocumentDisplay()
{
    const auto documentName = currentFile != juce::File() ? currentFile.getFileName()
                                                          : juce::String ("Untitled");

    // The window does not exist yet while the constructor loads the demo song;
    // parentHierarchyChanged() comes back here once it does.
    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
        window->setName (documentName + (hasUnsavedChanges ? " *" : "")
                             + " - " + carve::applicationName);

    if (transportBar != nullptr)
        transportBar->setDocumentState (documentName, hasUnsavedChanges);
}

void MainComponent::parentHierarchyChanged()
{
    updateDocumentDisplay();
}

void MainComponent::selectionChanged (const juce::String& generatorId, const juce::String& patternId)
{
    selectedGeneratorId = generatorId;
    selectedPatternId = patternId;
    playlist.setSelection (generatorId, patternId);
    midiInput->setTarget (generatorId, patternId);

    if (generatorWindow != nullptr)
        retargetGeneratorWindow();   // retarget the open editor to the new selection

    // In pattern mode the selection is what plays.
    if (patternMode)
        updateAudition();
}

void MainComponent::updateAudition()
{
    if (liveSync == nullptr)
        return;

    // Every generator's current pattern, so the mode plays the song's parts
    // together the way they are being worked on. An empty list is still
    // Pattern mode -- a song with nothing to audition plays silence, not the
    // playlist.
    sync::Audition audition;
    std::map<juce::String, juce::String> current;

    for (const auto& entry : generatorController->getCurrentPatterns())
    {
        audition.entries.push_back ({ entry.generatorId, entry.patternId });
        current[entry.generatorId] = entry.patternId;
    }

    // The playlist shows what the mode plays: the rack in Pattern mode, the
    // song otherwise -- through an export too, which plays the song but is
    // over in a moment, and the view should not flicker for it.
    playlist.setRack (patternMode, current, sync::auditionLengthBeats (song, audition));

    // What plays is what the video shows; it is rebuilt before its next
    // frame, by when the audition below is in place.
    videoChanged();

    // A bounce renders whatever was auditioned when it started.
    if (bouncing)
        return;

    // An export in progress renders the song, and a pattern picked
    // meanwhile must not swap the patterns back in under the render.
    std::optional<sync::Audition> next;
    if (patternMode && ! exportingSong)
        next = std::move (audition);

    if (next != liveSync->getAudition())
    {
        liveSync->setAudition (std::move (next));
        coreSongChanged();
    }

    if (! patternMode || exportingSong)
        return;

    // Picking a longer pattern on any generator lengthens the loop; a running
    // transport keeps its own copy of the range, so it is told.
    if (transportBar != nullptr)
        transportBar->refreshPatternLoop();
}

double MainComponent::auditionLengthBeats() const
{
    if (liveSync != nullptr)
        if (const auto& audition = liveSync->getAudition())
            return sync::auditionLengthBeats (song, *audition);

    return 0.0;
}

void MainComponent::openPatternEditor()
{
    openGeneratorWindow (GeneratorWindow::Tab::pianoRoll);
}

void MainComponent::openGeneratorWindow (GeneratorWindow::Tab tab)
{
    // A video track has no instrument and no patterns: everything about it
    // is on the playlist and in the clip panel, so there is no window to open.
    if (auto generator = song.findGenerator (selectedGeneratorId); generator && generator->isVisualSampler())
        return;

    if (generatorWindow == nullptr)
    {
        auto onClose = [safe = juce::Component::SafePointer (this)]
        {
            juce::MessageManager::callAsync ([safe]
            {
                if (safe != nullptr)
                    safe->generatorWindow.reset();
            });
        };
        auto keyHandler = [safe = juce::Component::SafePointer (this)] (const juce::KeyPress& key)
        {
            return safe != nullptr && safe->handleGlobalKey (key);
        };
        // The controller is the window's host: the picker's, the pads' and
        // the editors' gestures go straight to it, and its refresh comes back
        // around through onPatternsChanged to restock the picker and recolour
        // the pads. It is made with this component and outlives the window.
        generatorWindow = std::make_unique<GeneratorWindow> (undoManager, *generatorController,
                                                             std::move (onClose), std::move (keyHandler));

        generatorWindow->setPreviewNoteCallback (
            [safe = juce::Component::SafePointer (this)] (int pitch, int velocity)
            {
                if (safe != nullptr)
                    safe->previewNote (pitch, velocity);
            });

        generatorWindow->onSeekPatternBeat =
            [safe = juce::Component::SafePointer (this)] (double patternBeat)
        {
            if (safe != nullptr)
                safe->seekToPatternBeat (patternBeat);
        };
    }

    retargetGeneratorWindow();
    generatorWindow->showTab (tab);
    generatorWindow->toFront (true);
}

void MainComponent::retargetGeneratorWindow()
{
    auto generator = song.findGenerator (selectedGeneratorId);

    std::optional<model::Pattern> pattern;
    juce::String title;

    if (generator)
        if ((pattern = generator->findPattern (selectedPatternId)))
            title = generator->getName() + " / " + pattern->getName();

    // Song before pattern: the roll counts its bars in the song's signature,
    // and this path is reached on load too.
    generatorWindow->setSong (song);
    generatorWindow->setGenerator (generator, std::move (pattern), title);
}

void MainComponent::previewNote (int pitch, int velocity)
{
    // The engine ends it: the roll only tells us a note was touched, never
    // that it was let go. A generator it plays nothing for (a visual
    // sampler) is not heard.
    if (corePlayback != nullptr)
        corePlayback->playGuideNote (selectedGeneratorId, pitch, velocity);
}

namespace
{
    juce::String describeBars (const model::Song& song, double startBeat, double endBeat)
    {
        const auto first = song.toBarsAndBeats (startBeat).bar + 1;
        const auto last = song.toBarsAndBeats (juce::jmax (startBeat, endBeat - 1.0e-9)).bar + 1;

        return first == last ? TRANS ("Bar <n>").replace ("<n>", juce::String (first))
                             : TRANS ("Bars <first>-<last>").replace ("<first>", juce::String (first))
                                                            .replace ("<last>", juce::String (last));
    }
}

std::optional<MainComponent::BounceRange> MainComponent::bounceRangeFor (const juce::String& generatorId,
                                                                        juce::String& whyNot) const
{
    const auto generator = song.findGenerator (generatorId);

    if (! generator || liveSync == nullptr)
        return std::nullopt;

    BounceRange range;

    if (patternMode)
    {
        // Each auditioned pattern starts at beat zero, so its one time round
        // is what Pattern mode plays for it.
        if (const auto& audition = liveSync->getAudition())
            if (const auto* entry = audition->findEntry (generatorId))
                if (const auto pattern = generator->findPattern (entry->patternId))
                {
                    range.endBeat = pattern->getLengthBeats();

                    const auto beatsPerBar = song.getTimeSigAt (0.0).getBeatsPerBar();
                    const auto bars = range.endBeat / beatsPerBar;
                    const auto length = std::abs (bars - std::round (bars)) < 1.0e-6
                                            ? (std::round (bars) == 1.0 ? TRANS ("<n> bar") : TRANS ("<n> bars"))
                                                  .replace ("<n>", juce::String ((int) std::round (bars)))
                                            : TRANS ("<n> beats").replace ("<n>", juce::String (range.endBeat, 2));

                    range.description = TRANS ("Pattern \"<name>\" (<length>)").replace ("<name>", pattern->getName())
                                                                                .replace ("<length>", length);
                }

        if (range.endBeat <= 0.0)
        {
            whyNot = TRANS ("No pattern to bounce");
            return std::nullopt;
        }

        return range;
    }

    range.fromSong = true;

    if (song.hasLoopRange())
    {
        range.startBeat = song.getLoopStart();
        range.endBeat = song.getLoopEnd();
        range.description = TRANS ("<bars> (Loop)").replace ("<bars>", describeBars (song, range.startBeat, range.endBeat));
    }
    else
    {
        range.endBeat = song.getLengthBeats();
        range.description = TRANS ("Whole Song (<bars>)").replace ("<bars>", describeBars (song, 0.0, range.endBeat));
    }

    if (range.endBeat <= range.startBeat)
    {
        whyNot = TRANS ("The song is empty");
        return std::nullopt;
    }

    return range;
}

void MainComponent::bounceGenerator (const juce::String& generatorId, bool toSlicer)
{
    juce::String whyNot;

    if (const auto range = bounceRangeFor (generatorId, whyNot))
        startBounce (generatorId, *range, toSlicer);
    else if (whyNot.isNotEmpty())
        showNativeMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Bounce"),
                           TRANS ("<reason>.").replace ("<reason>", whyNot));
}

void MainComponent::bounceClip (const model::PlaylistClip& clip, bool toSlicer)
{
    const auto generator = song.findGenerator (clip.getGeneratorId());
    const auto pattern = generator ? generator->findPattern (clip.getPatternId()) : std::nullopt;

    if (! pattern)
        return;

    // The clip where it sits in the song, whatever mode the transport is in.
    BounceRange range;
    range.startBeat = clip.getStart();
    range.endBeat = range.startBeat + clip.getLength (pattern->getLengthBeats());
    range.fromSong = true;
    range.description = describeBars (song, range.startBeat, range.endBeat);

    startBounce (generator->getId(), range, toSlicer);
}

void MainComponent::startBounce (const juce::String& generatorId, const BounceRange& bounceRange, bool toSlicer)
{
    auto fail = [] (const juce::String& message)
    {
        showNativeMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Bounce"), message);
    };

    const auto generator = song.findGenerator (generatorId);

    if (! generator || liveSync == nullptr)
        return;

    if ((bouncer != nullptr && bouncer->isBouncing()) || exportingSong)
        return fail (TRANS ("A render is already running."));

    if (! generator->makesSound())
        return;

    const auto startBeat = bounceRange.startBeat, endBeat = bounceRange.endBeat;

    if (endBeat <= startBeat)
        return fail (TRANS ("Nothing to bounce."));

    const sync::TempoMap tempo (song);
    const juce::Range<double> range { tempo.secondsAt (startBeat), tempo.secondsAt (endBeat) };

    // Rendered from the song: in Pattern mode the audition is the
    // patterns instead, so it is switched over for the render's length.
    bounceFromSong = bounceRange.fromSong;

    auto folder = appfiles::exports().getChildFile ("Bounces");
    const auto name = generator->getName() + " Bounce";
    const auto file = appfiles::freshChild (folder, name, ".wav");

    if (bouncer == nullptr)
    {
        bouncer = std::make_unique<TrackBouncer>();
        bouncer->onRenderingChanged = [safe = juce::Component::SafePointer (this)] (bool rendering)
        {
            if (safe == nullptr)
                return;

            safe->bouncing = rendering;
            safe->updateCoreSuspension();

            if (rendering && safe->bounceFromSong && safe->liveSync != nullptr)
                safe->liveSync->setAudition (std::nullopt);   // synchronous: the render sees the song

            // What the render reads beside the song, caught up with it (as
            // an export's start does).
            if (rendering && safe->liveSync != nullptr)
                safe->liveSync->flush();

            if (! rendering)
                safe->updateAudition();
        };
    }

    const auto lengthBeats = endBeat - startBeat;

    // A pattern in Pattern mode, as it is auditioned; the song otherwise.
    bouncer->audition = bounceFromSong ? std::nullopt : liveSync->getAudition();
    bouncer->mastering = masteringMode;

    // The song now, not when the bouncer was made: the bouncer outlives it.
    const auto error = bouncer->start (*generator, range, file, song,
        [safe = juce::Component::SafePointer (this), file, folder, toSlicer, lengthBeats, name, fail]
        (const juce::String& renderError)
        {
            if (safe == nullptr)
                return;

            // Called from the bouncer's timer, not from the window.
            safe->bounceWindow.reset();

            if (renderError.isNotEmpty())
                return fail (TRANS ("The bounce failed: <error>").replace ("<error>", renderError));

            safe->generatorController->rememberBounce (file);

            if (toSlicer)
                safe->generatorController->addSlicerFromBounce (file, lengthBeats, name);
            else
            {
                safe->setBrowserShown (true);
                safe->browser.setFolder (folder);
            }
        });

    if (error.isNotEmpty())
        return fail (error);

    bounceWindow = std::make_unique<BounceProgressWindow> (generator->getName(),
        [safe = juce::Component::SafePointer (this)]
        {
            return safe != nullptr && safe->bouncer != nullptr ? safe->bouncer->getProgress() : 0.0f;
        },
        [safe = juce::Component::SafePointer (this)]
        {
            if (safe == nullptr)
                return;

            if (safe->bouncer != nullptr)
                safe->bouncer->cancel();

            // From the window's own button: it goes once its click is done.
            juce::MessageManager::callAsync ([safe]
            {
                if (safe != nullptr)
                    safe->bounceWindow.reset();
            });
        });
}

void MainComponent::openExport()
{
    if (exportWindow != nullptr)
    {
        exportWindow->toFront (true);
        return;
    }

    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->exportWindow.reset();
        });
    };

    exportWindow = std::make_unique<ExportWindow> (song, masteringMode, std::move (onClose));
    exportWindow->setUndoManager (&undoManager);

    exportWindow->setOnRenderingChanged ([safe = juce::Component::SafePointer (this)] (bool rendering,
                                                                                    bool withMastering)
    {
        if (safe != nullptr)
        {
            safe->exportingSong = rendering;
            if (rendering && safe->liveSync != nullptr)
                safe->liveSync->flush();
            safe->updateCoreSuspension();
            safe->updateAudition();
            juce::ignoreUnused (withMastering);   // the export's own request says it (CoreExportRequest)
        }
    });
}

void MainComponent::capturePlayed()
{
    // Shift-Cmd-R reaches here whether or not the button is lit.
    if (! midiInput->canCapture())
    {
        showTransientMessage (TRANS ("Nothing to capture: play something on a MIDI keyboard or the computer keyboard (Cmd+K) first"));
        return;
    }

    if (generatorController->capturePattern (midiInput->getPlayed()))
        midiInput->clearPlayed();
}

void MainComponent::showTransientMessage (const juce::String& text, const juce::String& buttonText,
                                          std::function<void()> buttonAction)
{
    transientMessage.show (keynames::forPlatform (text), buttonText, std::move (buttonAction));
}

void MainComponent::toggleTypingKeyboard()
{
    auto& typing = midiInput->getTypingKeyboard();
    typing.setEnabled (! typing.isEnabled());

    // The touch build's keyboard button is the on-screen keyboard's; on the
    // desktop it is this one's, lit while the letters are notes.
    if (! isTouchUi)
        transportBar->setKeyboardShown (typing.isEnabled());

    showTransientMessage (typing.isEnabled() ? TRANS ("The computer keyboard plays notes (Cmd+K to stop)")
                                             : TRANS ("The computer keyboard is back to shortcuts"));
}

void MainComponent::resetSound()
{
    // For when something is stuck, whatever it is: nothing here trusts the
    // instruments to let go. They and the effects are made again, which takes
    // every voice, tail, pedal and bend with it, and the song, its undo
    // history and the transport are left as they are.
    midiInput->releaseAllKeys();
    browser.stopPreview();

    if (corePlayback != nullptr)
        corePlayback->resetSound();

    // Now rather than at the message loop's next turn. Suspended (an export
    // running), it is silent already, and the song loaded after is reset.
    reloadCorePlayback();
    showTransientMessage (TRANS ("Sound reset"));
}

bool MainComponent::isTypingKeyboardOn() const
{
    return midiInput->getTypingKeyboard().isEnabled();
}

void MainComponent::openGuide()
{
    // The website's Quick Start, in the language the app is in: it is written
    // for someone opening the app for the first time, where docs/GUIDE.md is
    // the reference behind it.
    const auto* mappings = juce::LocalisedStrings::getCurrentMappings();
    const bool japanese = mappings != nullptr && mappings->getLanguageName() == "Japanese";
    juce::URL (japanese ? "https://hashrock.github.io/carve-daw/manual.html"
                        : "https://hashrock.github.io/carve-daw/manual-en.html").launchInDefaultBrowser();
}

//==============================================================================
void MainComponent::startupUpdateCheck()
{
    if constexpr (! updates::available)
        return;

    auto& settings = AppSettings::get();

    if (! settings.containsKey (updates::automaticKey))
    {
        askAboutUpdateChecks();
        return;
    }

    if (settings.getBoolValue (updates::automaticKey, false)
         && updates::isDue (settings.getValue (updates::lastCheckKey).getLargeIntValue(),
                            juce::Time::currentTimeMillis()))
        checkForUpdates (false);
}

void MainComponent::askAboutUpdateChecks()
{
    // Asked, not assumed: the app goes online only when the user has said it
    // may (website/privacy.html). Either answer is kept, so this is asked once;
    // Settings changes it afterwards.
    juce::AlertWindow::showOkCancelBox (
        juce::MessageBoxIconType::QuestionIcon,
        TRANS ("Check for updates automatically?"),
        TRANS ("Carve DAW can check once a day whether a newer version is out. It reads a small file from "
               "hashrock.github.io; nothing about you or this computer is sent. You can change this in Settings."),
        TRANS ("Check Automatically"), TRANS ("Don't Check"),
        this,
        juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer (this)] (int result)
    {
        if (safe == nullptr)
            return;

        auto& settings = AppSettings::get();
        settings.setValue (updates::automaticKey, result == 1);
        settings.saveIfNeeded();

        if (result == 1)
            safe->checkForUpdates (false);
    }));
}

void MainComponent::checkForUpdates (bool userAsked)
{
    if constexpr (! updates::available)
        return;

    // One at a time. A menu check asked for while the daily one runs gets
    // that one's answer -- told as though asked, since now it was.
    if (updateChecker != nullptr)
    {
        updateCheckUserAsked = updateCheckUserAsked || userAsked;
        return;
    }

    updateCheckUserAsked = userAsked;
    updateChecker = std::make_unique<UpdateChecker> ([safe = juce::Component::SafePointer (this)] (UpdateChecker::Outcome outcome)
    {
        if (safe != nullptr)
            safe->finishUpdateCheck (std::move (outcome), safe->updateCheckUserAsked);
    });
}

void MainComponent::finishUpdateCheck (UpdateChecker::Outcome outcome, bool userAsked)
{
    updateChecker.reset();

    auto& settings = AppSettings::get();
    const auto running = juce::JUCEApplication::getInstance() != nullptr
                           ? juce::JUCEApplication::getInstance()->getApplicationVersion()
                           : juce::String();

    // A day from the last check that got an answer: one that found no network
    // is tried again at the next launch.
    if (outcome.reached)
    {
        settings.setValue (updates::lastCheckKey, juce::String (juce::Time::currentTimeMillis()));
        settings.saveIfNeeded();
    }

    if (outcome.release
         && updates::shouldOffer (*outcome.release, running, settings.getValue (updates::skippedVersionKey), userAsked))
    {
        if (userAsked)
        {
            offerUpdate (*outcome.release);
        }
        else
        {
            // Not a window over whatever the user was doing: a line they can
            // act on or let go.
            showTransientMessage (TRANS ("Carve DAW <version> is available").replace ("<version>", outcome.release->version),
                                  TRANS ("Details..."),
                                  [safe = juce::Component::SafePointer (this), release = *outcome.release]
                                  {
                                      if (safe != nullptr)
                                          safe->offerUpdate (release);
                                  });
        }

        return;
    }

    // The check of its own says nothing unless there is something new.
    if (! userAsked)
        return;

    const auto message = ! outcome.reached  ? TRANS ("Could not reach the server. Check the internet connection.")
                       : ! outcome.release  ? TRANS ("This version cannot read the update information. See the website for the latest version.")
                                            : TRANS ("Carve DAW <version> is the latest version.").replace ("<version>", running);

    showMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Check for Updates"), message);
}

void MainComponent::offerUpdate (const updates::Release& release)
{
    const auto running = juce::JUCEApplication::getInstance() != nullptr
                           ? juce::JUCEApplication::getInstance()->getApplicationVersion()
                           : juce::String();

    // showYesNoCancelBox for the same reason as the unsaved-changes question:
    // its three buttons come back as 1 / 2 / 0 however the box is drawn.
    juce::AlertWindow::showYesNoCancelBox (
        juce::MessageBoxIconType::InfoIcon,
        TRANS ("Carve DAW <version> is available").replace ("<version>", release.version),
        TRANS ("You have <running>. The download page says what is new; replace this copy of the app with the new "
               "one, and your songs and settings stay as they are.").replace ("<running>", running),
        TRANS ("Download"), TRANS ("Skip This Version"), TRANS ("Later"),
        this,
        juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer (this), release] (int result)
    {
        if (safe == nullptr)
            return;

        if (result == 1)
        {
            release.page.launchInDefaultBrowser();
        }
        else if (result == 2)
        {
            // Not offered again by the daily check; a newer one still is, and
            // the menu still tells about this one.
            auto& settings = AppSettings::get();
            settings.setValue (updates::skippedVersionKey, release.version);
            settings.saveIfNeeded();
        }
    }));
}

void MainComponent::openSettings()
{
    if (settingsWindow != nullptr)
    {
        settingsWindow->toFront (true);
        return;
    }

    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->settingsWindow.reset();
        });
    };

    std::function<void()> restart;

    if (onRestart != nullptr)
        restart = [safe = juce::Component::SafePointer (this)]
        {
            if (safe != nullptr && safe->onRestart != nullptr)
                safe->onRestart();
        };

    settingsWindow = std::make_unique<SettingsWindow> (devices, std::move (onClose), std::move (restart));
}

void MainComponent::openSoundLibrary (const juce::String& packId)
{
    carve::perf::Scope perfProbe ("lib.open");
    if (soundLibraryWindow == nullptr)
    {
        auto onClose = [safe = juce::Component::SafePointer (this)]
        {
            juce::MessageManager::callAsync ([safe]
            {
                if (safe != nullptr)
                    safe->soundLibraryWindow.reset();
            });
        };

        auto onUse = [safe = juce::Component::SafePointer (this)] (SoundLibrary::Kind kind, const juce::File& entry)
        {
            if (safe != nullptr)
                safe->generatorController->addFromLibrary (kind == SoundLibrary::Kind::soundFont ? MediaKind::soundFont
                                                                                                  : MediaKind::voicebank,
                                                           entry);
        };

        soundLibraryWindow = std::make_unique<SoundLibraryWindow> (*soundLibrary, std::move (onUse), std::move (onClose));
    }

    if (packId.isNotEmpty())
        soundLibraryWindow->select (packId);

    soundLibraryWindow->toFront (true);
}

void MainComponent::openVideo()
{
    if (videoWindow != nullptr)
    {
        videoWindow->toFront (true);
        return;
    }

    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->videoWindow.reset();
        });
    };
    auto keyHandler = [safe = juce::Component::SafePointer (this)] (const juce::KeyPress& key)
    {
        return safe != nullptr && safe->handleGlobalKey (key);
    };
    videoWindow = std::make_unique<VideoWindow> (std::move (onClose), std::move (keyHandler));

    auto& view = videoWindow->getView();
    view.getPositionSeconds = [this] { return getPlayheadSeconds(); };
    view.getScene = [this]() -> const visual::VisualScene& { return getVisualScene(); };
    view.onChooseShape = [this] (model::Song::VideoShape shape)
    {
        if (shape == song.getVideoShape())
            return;

        undoManager.beginNewTransaction (TRANS ("Video frame"));
        song.setVideoShape (shape, &undoManager);
    };
}

double MainComponent::getPlayheadSeconds() const
{
    return transportBar->getTransport().getPosition();
}

const visual::VisualScene& MainComponent::getVisualScene()
{
    if (visualSceneIsStale && liveSync != nullptr)
    {
        // Pattern mode shows what it plays: the auditioned patterns, looped.
        const auto& audition = liveSync->getAudition();
        visualScene = visual::VisualScene::build (song, audition ? &*audition : nullptr);
        // Every picture on the playlist stays decoded, shown or not: the
        // clip panel's preview and the clips' thumbnails read them too.
        std::vector<juce::File> files;
        for (const auto& clip : song.getPlaylist().getVisualClips())
            files.push_back (clip.getFile());
        visual::getSharedMediaCache().retainOnly (files);
        visualSceneIsStale = false;
    }

    return visualScene;
}

void MainComponent::videoChanged()
{
    visualSceneIsStale = true;

    if (transportBar == nullptr)
        return;

    const auto generators = song.getGenerators();
    transportBar->setVideoAvailable (std::any_of (generators.begin(), generators.end(),
                                                  [] (const model::Generator& g) { return g.isVisualSampler(); }));
}

void MainComponent::openMixer()
{
    if (mixerWindow != nullptr)
    {
        mixerWindow->toFront (true);
        return;
    }

    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->mixerWindow.reset();
        });
    };
    auto keyHandler = [safe = juce::Component::SafePointer (this)] (const juce::KeyPress& key)
    {
        return safe != nullptr && safe->handleGlobalKey (key);
    };
    mixerWindow = std::make_unique<MixerWindow> (undoManager, std::move (onClose), std::move (keyHandler));

    // An effect's window draws in the tempo at the playhead (the Ducker's
    // beat): the app's transport, which carve-core plays from.
    mixerWindow->setPlayheadSource ([safe = juce::Component::SafePointer (this)]
    {
        return safe != nullptr && safe->transportBar != nullptr ? safe->transportBar->getTransport().getPosition() : 0.0;
    });
    mixerWindow->setLoopSource ([safe = juce::Component::SafePointer (this)]
    {
        if (safe == nullptr || safe->transportBar == nullptr || ! safe->transportBar->getTransport().isLooping())
            return juce::Range<double>();
        return safe->transportBar->getTransport().getLoopRange();
    });
    // The one playback is playing (coreSongChanged loads it), so the preview
    // and what is heard never disagree about Pattern mode.
    mixerWindow->setAuditionSource ([safe = juce::Component::SafePointer (this)]
    {
        return safe != nullptr && safe->liveSync != nullptr ? safe->liveSync->getAudition() : std::nullopt;
    });

    // The same door the playlist's row label is, so the mixer needs no way of
    // its own to get at a generator's editor.
    mixerWindow->setOpenGeneratorHandler ([safe = juce::Component::SafePointer (this)]
                                          (const juce::String& generatorId)
    {
        if (safe == nullptr)
            return;

        safe->generatorController->selectGenerator (generatorId);
        safe->openGeneratorWindow (GeneratorWindow::Tab::instrument);
    });

    mixerWindow->setMasteringMode (masteringMode);
    mixerWindow->setMasteringModeHandler ([safe = juce::Component::SafePointer (this)] (bool on)
    {
        if (safe != nullptr)
            safe->setMasteringMode (on);
    });

    mixerWindow->setSong (song);
    updatePeakSources();
}

void MainComponent::updateCoreSuspension()
{
    if (corePlayback == nullptr)
        return;
    const bool rendering = bouncing || exportingSong;
    if (rendering == corePlayback->isSuspended())
        return;
    corePlayback->setSuspended (rendering);
    if (! rendering)
        reloadCorePlayback();
}

void MainComponent::updatePeakSources()
{
    PeakSource source;
    if (corePlayback != nullptr)
        source = [this] (const juce::String& id, const void* reader)
        {
            return corePlayback != nullptr ? corePlayback->takePeaks (id, reader) : std::nullopt;
        };
    transportBar->setPeakSource (source);
    if (mixerWindow != nullptr)
        mixerWindow->setPeakSource (source);
}

//==============================================================================
// Reference A/B

void MainComponent::openAnalyzer()
{
    if (analyzerWindow != nullptr)
    {
        analyzerWindow->toFront (true);
        return;
    }

    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->analyzerWindow.reset();
        });
    };
    auto keyHandler = [safe = juce::Component::SafePointer (this)] (const juce::KeyPress& key)
    {
        return safe != nullptr && safe->handleGlobalKey (key);
    };

    analyzerWindow = std::make_unique<AnalyzerWindow> (*analyzer, referencePlayer.get(), std::move (onClose), std::move (keyHandler));
}

void MainComponent::mixCheckSongChanged()
{
    if (mixCheckWindow != nullptr)
        mixCheckWindow->songChanged();
}

void MainComponent::openMixCheck()
{
    if (mixCheckWindow != nullptr)
    {
        mixCheckWindow->toFront (true);
        return;
    }

    // The song as it sounds now: a copy, with what the external plugins
    // hold of their own copied into it, as a save does.
    auto snapshot = [this]
    {
        auto document = song.state.createCopy();

        if (liveSync != nullptr)
        {
            // The instances kept for the song's plugins, a plugin just added
            // included.
            liveSync->flush();

            sync::storeHostedPluginStates (model::Song (document));
        }
        return document;
    };
    auto seek = [safe = juce::Component::SafePointer (this)] (double beat)
    {
        if (safe != nullptr)
            safe->seekToSongBeat (beat);
    };
    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->mixCheckWindow.reset();
        });
    };
    auto keyHandler = [safe = juce::Component::SafePointer (this)] (const juce::KeyPress& key)
    {
        return safe != nullptr && safe->handleGlobalKey (key);
    };

    mixCheckWindow = std::make_unique<MixCheckWindow> (std::move (snapshot), std::move (seek),
                                                       std::move (onClose), std::move (keyHandler));
}

// What the reference player plays follows the song: the soloed reference
// track's clips, at their places (from the first of them in Pattern mode, as
// the pattern loops from zero), its fader as a trim. One reference is heard
// at a time -- a reference soloed unsolos any other, the way radio buttons
// do -- and the meter takes the reference's colour while it is playing.
void MainComponent::updateReferencePlayer()
{
    if (referencePlayer == nullptr)
        return;

    // carve-core plays it at the device's rate (and so after a device change).
    referencePlayer->setPlaybackRate (AudioDevices::currentSampleRate());

    std::vector<model::Generator> soloed;

    for (const auto& generator : song.getGenerators())
        if (generator.isReference() && generator.isSoloed())
            soloed.push_back (generator);

    // A solo click keeps the references exclusive itself (Generator::setSoloed).
    // Two can still arrive together -- from a file, or an undone delete
    // bringing a soloed one back -- and then the one that was not already
    // playing wins.
    if (soloed.size() > 1)
    {
        auto keep = std::find_if (soloed.begin(), soloed.end(),
                                  [this] (const model::Generator& g) { return g.getId() != lastSoloedReference; });

        for (auto& g : soloed)
            if (g.getId() != keep->getId())
                g.setSoloed (false);

        soloed = { *keep };
    }

    const auto* active = soloed.empty() ? nullptr : &soloed.front();

    if (active != nullptr)
        lastSoloedReference = active->getId();

    // The clips of the soloed reference, or failing that the one last
    // soloed, so the player has it loaded before it is asked for.
    std::optional<model::Generator> source;

    for (const auto& generator : song.getGenerators())
        if (generator.isReference() && (active != nullptr ? generator.getId() == active->getId()
                                                           : generator.getId() == lastSoloedReference))
            source = generator;

    std::vector<plugins::ReferencePlayer::Clip> clips;
    double firstStart = 0.0;
    const sync::TempoMap tempo (song);

    if (source)
        for (const auto& placement : song.getPlaylist().getAudioClips())
            if (placement.getGeneratorId() == source->getId() && placement.getFile().existsAsFile())
            {
                plugins::ReferencePlayer::Clip clip;
                clip.file = placement.getFile();
                clip.start = tempo.secondsAt (placement.getStart());
                clip.length = placement.getLengthSeconds();
                clip.fileOffset = placement.getOffsetSeconds();
                firstStart = clips.empty() ? clip.start : juce::jmin (firstStart, clip.start);
                clips.push_back (clip);
            }

    referencePlayer->setClips (std::move (clips),
                               source ? source->getVolumeDb() : 0.0f,
                               ! source || source->isReferenceLevelMatched(),
                               patternMode ? firstStart : 0.0);

    const bool listening = active != nullptr;
    referencePlayer->setListening (listening);
    transportBar->setListeningToReference (listening);
}

// Backslash: the last soloed reference's solo, flipped -- A/B from the keys.
// The first reference when that one has been deleted (or none was soloed
// yet): it used to do nothing at all once the last soloed one was gone.
void MainComponent::toggleReferenceSolo()
{
    std::optional<model::Generator> target;

    for (auto generator : song.getGenerators())
        if (generator.isReference())
        {
            if (! target)
                target = generator;

            if (generator.getId() == lastSoloedReference)
            {
                target = generator;
                break;
            }
        }

    if (! target)
    {
        showTransientMessage (TRANS ("No reference track: add one with + Generator > Reference track"));
        return;
    }

    lastSoloedReference = target->getId();
    target->setSoloed (! target->isSoloed());
    updateReferencePlayer();
}

void MainComponent::setMasteringMode (bool on)
{
    masteringMode = on;

    // Heard at once: playback takes the song again, through the chain or
    // past it. (An export asks for its own, CoreExportRequest.)
    coreSongChanged();

    if (mixerWindow != nullptr)
        mixerWindow->setMasteringMode (on);

    if (exportWindow != nullptr)
        exportWindow->setMasteringMode (on);

    transportBar->setMasteringMode (on);
}

void MainComponent::toggleBrowser()
{
    setBrowserShown (! browser.isVisible());
}

void MainComponent::setBrowserShown (bool shown)
{
    browser.setVisible (shown);   // the browser remembers this itself
    transportBar->setBrowserShown (shown);
    resized();
}

void MainComponent::setScreenKeyboardShown (bool shown)
{
    if (! isTouchUi)
        return;

    if (screenKeyboard == nullptr)
    {
        screenKeyboard = std::make_unique<OnScreenKeyboard> (midiInput->getTypingKeyboard().state);
        screenKeyboard->onFold = [this] { setScreenKeyboardShown (false); };
        addChildComponent (*screenKeyboard);
    }

    // Where the selected generator's home note is: middle C, or a kit's kick.
    if (shown && ! screenKeyboard->isVisible())
        screenKeyboard->showAround (midiInput->getTypingKeyboard().getHomeNote());

    screenKeyboard->setVisible (shown);
    midiInput->setScreenKeyboardShown (shown);
    transportBar->setKeyboardShown (shown);
    transportBar->setRecordAvailable (midiInput->hasMidiInput());
    resized();
}

void MainComponent::toggleProperties()
{
    setPropertiesShown (! propertiesShown);
}

void MainComponent::setPropertiesShown (bool shown)
{
    propertiesShown = shown || ! isTouchUi;
    clipProperties.setVisible (propertiesShown);
    transportBar->setPropertiesShown (propertiesShown);
    resized();
}

void MainComponent::openPluginManager()
{
    // Every way in is compiled out of a build that hosts no plugins; this is
    // for the one nobody thought of.
   #if ! CARVE_PLUGIN_HOSTING
    return;
   #else
    if (pluginScanWindow != nullptr)
    {
        pluginScanWindow->toFront (true);
        return;
    }
    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->pluginScanWindow.reset();
        });
    };
    pluginScanWindow = std::make_unique<PluginScanWindow> (std::move (onClose));
   #endif
}

//==============================================================================
// Where the last song was opened from or saved to. Without one of its own the
// chooser opens on whatever the app browsed last, which is the sample library:
// picking samples happens many times per session and opening a song once, so
// the songs kept losing the race. In the app's settings file, beside the
// sample directory (AppSettings.h).
static constexpr const char* lastSongDirectoryKey = "lastSongDirectory";

// The folder the iPad's Save As writes into: one the user chose in Files,
// while the app still has it, else the app's own Documents.
static constexpr const char* songSaveFolderKey = "songSaveFolder";

juce::File MainComponent::songSaveFolder() const
{
    const juce::File chosen (AppSettings::get().getValue (songSaveFolderKey));

    if (chosen.isDirectory() && (appfiles::isInDocuments (chosen) || chosen == appfiles::documents()
                                 || sandbox::isInsideGrantedFolder (chosen)))
        return chosen;

    return appfiles::documents();
}

// A folder picked in Files is one the app may write anything into, which a
// picked file is not (see SandboxAccess.h): so the iPad saves songs where the
// user likes by being handed the folder, once, and kept on it.
void MainComponent::chooseSongFolder (std::function<void()> onChosen)
{
    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Choose a folder for songs"), appfiles::documents());
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectDirectories,
                              [safe = juce::Component::SafePointer (this), done = std::move (onChosen)]
                              (const juce::FileChooser& chooser)
    {
        if (safe == nullptr)
            return;

        const auto folder = sandbox::claimChosen (chooser.getURLResult());

        if (folder.isDirectory())
            AppSettings::get()
                .setValue (songSaveFolderKey, folder.getFullPathName());

        if (done)
            done();
    });
}

// The iPad's Save As: a name, and the song goes into the song folder under
// it -- the one it is already in where the app may write there, else the
// chosen one. A save panel could only offer places the song could not then
// be saved in; "Choose Folder..." hands the app a new one instead.
void MainComponent::saveSongIntoFolder (std::function<void (bool)> onDone, bool inChosenFolder)
{
    const auto suggested = currentFile != juce::File() ? currentFile.getFileNameWithoutExtension()
                         : song.getName().isNotEmpty() ? song.getName()
                                                       : juce::String ("Untitled");

    const auto ownFolder = currentFile.getParentDirectory();
    const auto folder = ! inChosenFolder && currentFile != juce::File()
                         && (appfiles::isInDocuments (currentFile) || sandbox::isInsideGrantedFolder (ownFolder))
                          ? ownFolder
                          : songSaveFolder();

    // Owned by the callback, so it goes when the box is answered.
    auto prompt = std::make_shared<juce::AlertWindow> (TRANS ("Save song"),
                                                       TRANS ("In <folder>").replace ("<folder>", appfiles::describe (folder)),
                                                       juce::MessageBoxIconType::NoIcon, this);
    prompt->addTextEditor ("name", suggested);
    prompt->addButton (TRANS ("Save"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    prompt->addButton (TRANS ("Choose Folder..."), 2);
    prompt->addButton (TRANS ("Cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));

    // Above the floating windows, as the look and feel puts its own alerts:
    // under the mixer, nothing could reach its buttons.
    prompt->setAlwaysOnTop (true);
    keepAboveOtherWindows (*prompt);

    prompt->enterModalState (true, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer (this), prompt, folder, done = std::move (onDone)] (int result) mutable
    {
        if (safe == nullptr)
            return;

        if (result == 2)
        {
            // Back to this box once a folder is picked (or the picker is
            // backed out of), now saying where it will go.
            safe->chooseSongFolder ([self = safe, then = std::move (done)]() mutable
            {
                if (self != nullptr)
                    self->saveSongIntoFolder (std::move (then), true);
            });

            return;
        }

        const auto name = juce::File::createLegalFileName (prompt->getTextEditorContents ("name").trim());

        if (result != 1 || name.isEmpty())
        {
            if (done)
                done (false);

            return;
        }

        // The song's own file again is a save; any other song of that name
        // is kept, and this one numbered beside it.
        auto file = folder.getChildFile (name + ".carve");

        if (file.exists() && file != safe->currentFile)
            file = appfiles::freshChild (folder, name, ".carve");

        const bool saved = safe->writeSongTo (file);

        if (done)
            done (saved);
    }), false);

    if (auto* editor = prompt->getTextEditor ("name"))
        editor->grabKeyboardFocus();
}

namespace
{
    // The zip is written on a thread of its own behind a progress window: a
    // song with a voicebank in it is hundreds of megabytes.
    class BundleWriter final : public juce::ThreadWithProgressWindow
    {
    public:
        BundleWriter (model::SongBundle planned, juce::String songName, juce::File target)
            : juce::ThreadWithProgressWindow (TRANS ("Exporting song with media..."), true, false),
              bundle (std::move (planned)), name (std::move (songName)), zipFile (std::move (target))
        {
        }

        void run() override
        {
            juce::TemporaryFile temp (zipFile);

            {
                juce::FileOutputStream out (temp.getFile());
                // How far along is the builder's to know and not to say while
                // it works, so the bar just shows that it is working.
                setProgress (-1.0);
                ok = out.openedOk() && model::writeSongBundle (bundle, name, out);
                setProgress (1.0);
            }

            ok = ok && temp.overwriteTargetFileWithTemporary();
        }

        void threadComplete (bool) override
        {
            const auto file = zipFile;
            const auto missing = bundle.missing;
            const bool written = ok;

            juce::String report;

            if (! written)
                report = TRANS ("Could not write <file>").replace ("<file>", appfiles::describe (file));
            else if (! missing.isEmpty())
                report = TRANS ("Exported to <file>, without these files, which could not be found:")
                             .replace ("<file>", appfiles::describe (file))
                         + "\n\n" + missing.joinIntoString ("\n");
            else if (appfiles::writesIntoDocuments)
                report = TRANS ("Exported to <file>").replace ("<file>", appfiles::describe (file));

            if (report.isNotEmpty())
                showNativeMessage (written ? juce::MessageBoxIconType::InfoIcon
                                           : juce::MessageBoxIconType::WarningIcon,
                                   TRANS ("Export Song with Media"), report);
            else
                file.revealToUser();

            delete this;
        }

    private:
        model::SongBundle bundle;
        juce::String name;
        juce::File zipFile;
        bool ok = false;
    };
} // namespace

void MainComponent::exportSongBundle()
{
    const auto name = currentFile != juce::File() ? currentFile.getFileNameWithoutExtension()
                                                  : juce::String ("Untitled");

    if (appfiles::writesIntoDocuments)
    {
        writeSongBundleTo (appfiles::freshChild (appfiles::exports(), name, ".zip"));
        return;
    }

    const auto startAt = (currentFile != juce::File() ? currentFile.getParentDirectory() : songBrowseDirectory())
                             .getChildFile (name + ".zip");

    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Export Song with Media"), startAt, "*.zip");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& chooser)
    {
        if (const auto file = chooser.getResult(); file != juce::File())
            writeSongBundleTo (file.withFileExtension ("zip"));
    });
}

void MainComponent::writeSongBundleTo (const juce::File& zipFile)
{
    // The live plugins' state goes into the song first, as every save does.
    // Not an edit, and not a save of the song either: it is as unsaved
    // afterwards as it was before.
    storeHostedPluginStates();

    auto bundle = model::planSongBundle (song);
    const auto name = zipFile.getFileNameWithoutExtension();

    // Owned by itself from here: it deletes itself when done.
    auto* writer = new BundleWriter (std::move (bundle), name, zipFile);
    writer->launchThread();
}

void MainComponent::importMidiSong()
{
    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Import MIDI as Song"), songBrowseDirectory(),
                                                       model::midiio::fileWildcard);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer (this)] (const juce::FileChooser& chooser)
    {
        const auto file = sandbox::claimChosen (chooser.getURLResult());

        if (safe != nullptr && file.existsAsFile())
            safe->importMidiSongFrom (file);
    });
}

void MainComponent::importMidiSongFrom (const juce::File& file)
{
    if (midiImport != nullptr)
    {
        showTransientMessage (TRANS ("Still importing the last MIDI file"));
        return;
    }

    // The file's tempo and signatures only into a song with nothing placed
    // yet: in one already arranged they would move everything there.
    model::midiio::SongImportOptions options;
    options.takeTempoAndSignature = song.getPlaylist().getItems().empty();

    midiImportTarget = song.state;
    midiImport = std::make_unique<MidiImportThread> (file, model::midiio::makeScratchFor (song), options,
                                                     [safe = juce::Component::SafePointer (this)] (MidiImportThread::Outcome outcome)
    {
        if (safe != nullptr)
            safe->finishMidiImport (std::move (outcome));
    });

    // How far it has got is the activity indicator's to say (addActivitySources).
}

void MainComponent::addActivitySources()
{
    using Activity = ActivityIndicator::Activity;

    // A MIDI file being cut up and built on its own thread (MidiImportThread).
    activity.addSource ([this]() -> std::optional<Activity>
    {
        if (midiImport == nullptr)
            return std::nullopt;

        return Activity { TRANS ("Importing <file>...").replace ("<file>", ActivityIndicator::shortName (midiImport->getFile().getFileName())),
                          midiImport->getProgress() };
    });

    // A voicebank's zip being unpacked on its own thread (#166).
    activity.addSource ([this]() -> std::optional<Activity>
    {
        return generatorController != nullptr ? generatorController->getVoicebankUnpacking() : std::nullopt;
    });

    // Notes the singers are still synthesising: a song with a sung part just
    // opened, or a UST just imported, plays with holes where these go.
    activity.addSource ([this]() -> std::optional<Activity>
    {
        const auto notes = voiceNotesLeft.update (sync::countPendingVoiceNotes (song));

        if (! notes)
            return std::nullopt;

        return Activity { TRANS ("Synthesising notes <done> of <total>")
                              .replace ("<done>", juce::String (notes->first))
                              .replace ("<total>", juce::String (notes->second)),
                          (float) notes->first / (float) notes->second };
    });
}

void MainComponent::finishMidiImport (MidiImportThread::Outcome outcome)
{
    midiImport.reset();

    // Another song was opened while it was read: this one is not its place.
    if (song.state != std::exchange (midiImportTarget, {}))
        return;

    const auto& file = outcome.file;

    if (! outcome.prepared)
    {
        showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                           TRANS ("Import failed"),
                           outcome.imported ? TRANS ("<file> has no notes in it.").replace ("<file>", file.getFileName())
                                            : TRANS ("Could not read <file> as a MIDI file.")
                                                  .replace ("<file>", file.getFileName()));
        return;
    }

    undoManager.beginNewTransaction();
    const auto result = model::midiio::commit (*outcome.prepared, song, &undoManager);
    showTransientMessage (TRANS ("Imported <file>").replace ("<file>", file.getFileName()));

    if (! result.generators.empty())
        generatorController->selectGenerator (result.generators.front().getId());
}

juce::File MainComponent::songBrowseDirectory() const
{
    const juce::File remembered (AppSettings::get()
                                     .getValue (lastSongDirectoryKey));

    // A folder that has since been deleted or unmounted would open the chooser
    // on nothing at all, so fall back rather than trust it.
    if (remembered.isDirectory())
        return remembered;

    return juce::File::getSpecialLocation (juce::File::userMusicDirectory);
}

void MainComponent::rememberSongDirectory (const juce::File& songFile)
{
    AppSettings::get()
        .setValue (lastSongDirectoryKey, songFile.getParentDirectory().getFullPathName());
}

//==============================================================================
void MainComponent::rememberRecentSong (const juce::File& songFile)
{
    recentSongs.addFile (songFile);
    AppSettings::get().setValue (recentSongsKey, recentSongs.toString());
}

void MainComponent::restoreRecentSongs()
{
    juce::RecentlyOpenedFilesList stored;
    stored.setMaxNumberOfItems (recentSongs.getMaxNumberOfItems());
    stored.restoreFromString (AppSettings::get().getValue (recentSongsKey));

    // On the iPad the app's Documents folder moves with every update -- the
    // container's id is part of its path -- so every song saved there would
    // otherwise read as gone after one, and recentSongNames would drop the
    // lot. They are where they were within Documents; relocateIntoThisInstall
    // knows the way, as it does for a song's samples. Oldest first, since
    // addFile puts each one at the front.
    recentSongs.clear();
    bool relocated = false;

    for (int i = stored.getNumFiles(); --i >= 0;)
    {
        auto file = stored.getFile (i);

        if (! file.existsAsFile())
        {
            if (const auto moved = relocateIntoThisInstall (file); moved.existsAsFile())
            {
                file = moved;
                relocated = true;
            }
        }

        recentSongs.addFile (file);
    }

    // Written back, so the next launch starts from the paths as they are now.
    if (relocated)
        AppSettings::get().setValue (recentSongsKey, recentSongs.toString());
}

void MainComponent::clearRecentSongs()
{
    recentSongs.clear();
    AppSettings::get().removeValue (recentSongsKey);
}

juce::StringArray MainComponent::recentSongNames()
{
    // A song that has been moved or deleted since would open onto an error
    // box, so it leaves the list here rather than sitting in the menu.
    recentSongs.removeNonExistentFiles();

    juce::StringArray names;

    for (int i = 0; i < recentSongs.getNumFiles(); ++i)
        names.add (recentSongs.getFile (i).getFileName());

    return names;
}

void MainComponent::openRecentSong (int index)
{
    // Between the menu being built and an item being picked the file could
    // have gone away, and removeNonExistentFiles above may have shifted the
    // list; both come out as an index with no file behind it.
    const auto file = recentSongs.getFile (index);

    if (! file.existsAsFile())
        return;

    confirmDiscardChanges ([safe = juce::Component::SafePointer (this), file] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->openSongFile (file);
    });
}

void MainComponent::saveSong (std::function<void (bool)> onDone)
{
    // On the iPad a song opened from elsewhere in Files can be read but not
    // saved over (see AppFiles.h) -- unless it sits in a folder the user
    // handed over -- so saving it means naming a copy.
    const bool canSaveInPlace = ! appfiles::writesIntoDocuments || appfiles::isInDocuments (currentFile)
                                 || sandbox::isInsideGrantedFolder (currentFile.getParentDirectory());

    if (currentFile != juce::File() && canSaveInPlace)
    {
        const bool saved = writeSongTo (currentFile);

        if (onDone)
            onDone (saved);

        return;
    }

    saveSongAs (std::move (onDone));
}

void MainComponent::saveSongAs (std::function<void (bool)> onDone)
{
    if (appfiles::writesIntoDocuments)
    {
        saveSongIntoFolder (std::move (onDone));
        return;
    }

    const auto startAt = currentFile != juce::File() ? currentFile : songBrowseDirectory();

    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Save song"), startAt, "*.carve");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this, done = std::move (onDone)] (const juce::FileChooser& chooser)
    {
        auto file = chooser.getResult();

        // Backing out of the chooser is not an error, but it is not a save
        // either -- and whoever asked for one needs to know the difference.
        if (file == juce::File())
        {
            if (done)
                done (false);

            return;
        }

        const bool saved = writeSongTo (file.withFileExtension ("carve"));

        if (done)
            done (saved);
    });
}

bool MainComponent::writeSongTo (const juce::File& file)
{
    // An external plugin's state only exists inside the live instance until
    // this copies it into the model, so every save has to come through here.
    storeHostedPluginStates();

    if (! song.saveToFile (file))
    {
        showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                           TRANS ("Save failed"),
                           TRANS ("Could not write <file>").replace ("<file>", appfiles::describe (file)));
        return false;
    }

    currentFile = file;
    sandbox::rememberAccess (file);   // so the next launch can save over it, and reopen it
    rememberSongDirectory (file);
    rememberRecentSong (file);
    markSaved();
    return true;
}

void MainComponent::confirmDiscardChanges (std::function<void (bool)> onResolved)
{
    // Asked now, not as of the last tick: a knob may have moved since.
    refreshUnsavedChanges();

    if (! hasUnsavedChanges)
    {
        onResolved (true);
        return;
    }

    const auto documentName = currentFile != juce::File() ? currentFile.getFileName()
                                                          : juce::String ("Untitled");

    // showYesNoCancelBox rather than a MessageBoxOptions alert: its three
    // buttons come back as documented values (1 / 2 / 0) whether the look and
    // feel draws the box itself or hands it to the OS, which the generic
    // showAsync does not promise.
    juce::AlertWindow::showYesNoCancelBox (
        juce::MessageBoxIconType::WarningIcon,
        TRANS ("Unsaved changes"),
        TRANS ("<name> has changes that have not been saved.").replace ("<name>", documentName),
        TRANS ("Save"), TRANS ("Don't Save"), TRANS ("Cancel"),
        this,
        juce::ModalCallbackFunction::create (
            [safe = juce::Component::SafePointer (this),
             resolved = std::move (onResolved)] (int result)
    {
        if (safe == nullptr)
            return;

        if (result == 2)            // Don't Save
        {
            resolved (true);
            return;
        }

        if (result != 1)            // Cancel, or the box dismissed some other way
        {
            resolved (false);
            return;
        }

        // Save, and go ahead only if the song actually reached disk: a
        // cancelled chooser or a failed write must not take it with them.
        safe->saveSong (resolved);
    }));
}

void MainComponent::newSong()
{
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this)] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->loadSong (model::Song::create ("Untitled"));
    });
}

void MainComponent::openDemoSong()
{
    // The demo has no file behind it: it opens as an unsaved "Untitled", so
    // that playing with it and then saving asks where, rather than
    // overwriting whatever was open before.
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this)] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->activity.runAfterShowing (TRANS ("Opening the demo song..."), [safe]
            {
                if (safe != nullptr)
                    safe->loadSong (model::buildDemoSong());
            });
    });
}

void MainComponent::openSampleSong (int index)
{
    // Like the demo: built rather than loaded, so it opens as an unsaved
    // "Untitled" and saving it asks where rather than writing over anything
    // -- least of all over the copy the app ships with.
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this), index] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->activity.runAfterShowing (TRANS ("Opening the sample song..."), [safe, index]
            {
                if (safe != nullptr)
                    safe->loadSong (model::buildSampleSong (index));
            });
    });
}

void MainComponent::openSong()
{
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this)] (bool goAhead)
    {
        if (safe == nullptr || ! goAhead)
            return;

        safe->fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Open song"), safe->songBrowseDirectory(),
                                                                 songWildcard);
        safe->fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                            | juce::FileBrowserComponent::canSelectFiles,
                                        [safe] (const juce::FileChooser& chooser)
        {
            const auto file = sandbox::claimChosen (chooser.getURLResult());

            if (safe != nullptr && file != juce::File())
                safe->openSongFile (file);
        });
    });
}

void MainComponent::openSongFromSystem (const juce::File& file)
{
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this), file] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->openSongFile (file);
    });
}

bool MainComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    return songdrop::kindOf (files) != songdrop::Kind::none;
}

void MainComponent::fileDragEnter (const juce::StringArray& files, int, int)
{
    songDropOverlay.show (songdrop::kindOf (files));
}

void MainComponent::fileDragExit (const juce::StringArray&)
{
    songDropOverlay.show (songdrop::Kind::none);
}

void MainComponent::filesDropped (const juce::StringArray& files, int, int)
{
    songDropOverlay.show (songdrop::Kind::none);

    switch (songdrop::kindOf (files))
    {
        case songdrop::Kind::song:  openSongFromSystem (juce::File (files[0])); break;
        case songdrop::Kind::midi:  importMidiSongFrom (juce::File (files[0])); break;
        case songdrop::Kind::none:  break;
    }
}

void MainComponent::openSongFile (const juce::File& file)
{
    // Reading the file and building the song's instruments hold the message
    // thread, so the line saying so has to be drawn before they start.
    activity.runAfterShowing (TRANS ("Opening <file>...").replace ("<file>", ActivityIndicator::shortName (file.getFileName())),
                              [safe = juce::Component::SafePointer (this), file]
    {
        if (safe != nullptr)
            safe->openSongFileNow (file);
    });
}

void MainComponent::openSongFileNow (const juce::File& file)
{
    if (auto loaded = model::Song::loadFromFile (file))
    {
        sandbox::rememberAccess (file);   // so Open Recent can open it next time
        rememberSongDirectory (file);
        rememberRecentSong (file);
        loadSong (*loaded, file);
        return;
    }

    showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                       TRANS ("Open failed"),
                       TRANS ("Could not read <file>").replace ("<file>", file.getFullPathName()));
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    return handleGlobalKey (key);
}

void MainComponent::perform (Action action)
{
    switch (action)
    {
        case Action::newSong:           newSong(); break;
        case Action::openSong:          openSong(); break;
        case Action::openDemoSong:      openDemoSong(); break;
        case Action::save:              saveSong(); break;
        case Action::saveAs:            saveSongAs(); break;
        case Action::exportWav:         openExport(); break;
        case Action::exportBundle:      exportSongBundle(); break;
        case Action::importMidi:        importMidiSong(); break;
        case Action::undo:              undo(); break;
        case Action::redo:              redo(); break;
        case Action::toggleBrowser:     toggleBrowser(); break;
        case Action::openMixer:         openMixer(); break;
        case Action::openPatternEditor: openPatternEditor(); break;
        case Action::toggleTypingKeyboard: toggleTypingKeyboard(); break;
        case Action::resetSound:        resetSound(); break;
        case Action::openGuide:         openGuide(); break;
        case Action::checkForUpdates:   checkForUpdates (true); break;
        case Action::pluginManager:     openPluginManager(); break;
        case Action::settings:          openSettings(); break;
        case Action::soundLibrary:      openSoundLibrary(); break;
    }
}

bool MainComponent::handleGlobalKey (const juce::KeyPress& key)
{
    // Ahead of the rest: with nothing focused a typed note arrives here
    // rather than at the component the typing keyboard is listening on.
    if (midiInput->getTypingKeyboard().keyPressed (key, this))
        return true;

    if (key == juce::KeyPress::spaceKey)
    {
        transportBar->togglePlay();
        return true;
    }

    // Return / Home: back to the start, as in every other DAW -- the start of
    // the LOOP range when the song has one, since that is where playing
    // from the top of the part being worked on starts; otherwise beat zero.
    // Pattern mode always plays from zero. Playing or not, the transport keeps
    // doing what it was doing; only the position moves.
    if (key == juce::KeyPress (juce::KeyPress::returnKey) || key == juce::KeyPress (juce::KeyPress::homeKey))
    {
        seekToSongBeat (! patternMode && song.hasLoopRange() ? song.getLoopStart() : 0.0);
        return true;
    }
    if (key == juce::KeyPress ('e', juce::ModifierKeys::commandModifier, 0))
    {
        openExport();
        return true;
    }
    if (key == juce::KeyPress ('b', juce::ModifierKeys::commandModifier, 0))
    {
        toggleBrowser();
        return true;
    }
    if (key == juce::KeyPress ('r', juce::ModifierKeys::commandModifier, 0))
    {
        transportBar->toggleRecord();
        return true;
    }
    if (key == juce::KeyPress ('r', juce::ModifierKeys::commandModifier
                                        | juce::ModifierKeys::shiftModifier, 0))
    {
        capturePlayed();
        return true;
    }
    if (key == juce::KeyPress ('k', juce::ModifierKeys::commandModifier, 0))
    {
        toggleTypingKeyboard();
        return true;
    }
    if (key == juce::KeyPress ('.', juce::ModifierKeys::commandModifier, 0))
    {
        resetSound();
        return true;
    }
    if (key == juce::KeyPress ('a', juce::ModifierKeys::commandModifier
                                        | juce::ModifierKeys::shiftModifier, 0))
    {
        openAnalyzer();
        return true;
    }
    if (key == juce::KeyPress ('\\', juce::ModifierKeys::noModifiers, 0))
    {
        toggleReferenceSolo();
        return true;
    }
    if (key == juce::KeyPress ('m', juce::ModifierKeys::commandModifier
                                        | juce::ModifierKeys::shiftModifier, 0))
    {
        setMasteringMode (! masteringMode);
        return true;
    }
    if (key == juce::KeyPress (',', juce::ModifierKeys::commandModifier, 0))
    {
        openSettings();
        return true;
    }

    if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0))
    {
        undo();
        return true;
    }
    if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier
                                        | juce::ModifierKeys::shiftModifier, 0))
    {
        redo();
        return true;
    }
   #if ! JUCE_MAC && ! JUCE_IOS
    // Ctrl+Y is redo on Windows and most Linux apps, alongside Ctrl+Shift+Z.
    // Not on the Mac, where Cmd+Y means nothing to anyone.
    if (key == juce::KeyPress ('y', juce::ModifierKeys::commandModifier, 0))
    {
        redo();
        return true;
    }
   #endif
    if (key == juce::KeyPress ('s', juce::ModifierKeys::commandModifier, 0))
    {
        saveSong();
        return true;
    }
    if (key == juce::KeyPress ('s', juce::ModifierKeys::commandModifier
                                        | juce::ModifierKeys::shiftModifier, 0))
    {
        saveSongAs();
        return true;
    }

    // The Clone button without the trip to the header. Cloning is the one
    // pattern gesture that happens mid-take, which is exactly when reaching
    // for a button is what breaks it. The playlist and the piano roll take
    // Cmd+D first when they have a selection to duplicate; what reaches here
    // is a Cmd+D with nothing selected.
    if (key == juce::KeyPress ('d', juce::ModifierKeys::commandModifier, 0))
    {
        generatorController->clonePattern();
        return true;
    }
    return false;
}

void MainComponent::seekToSongBeat (double beat)
{
    transportBar->getTransport().setPosition (sync::TempoMap (song).secondsAt (std::max (0.0, beat)));
}

void MainComponent::seekToPatternBeat (double patternBeat)
{
    // In pattern mode the pattern starts at beat zero, by construction.
    if (patternMode)
    {
        seekToSongBeat (patternBeat);
        return;
    }

    // The earliest placement of the pattern: seeking "into the pattern" has to
    // pick one of its placements, and the first is the one the user can
    // predict without looking at the playlist.
    std::optional<double> earliest;

    for (const auto& clip : song.getPlaylist().getClips())
        if (clip.getPatternId() == selectedPatternId)
            if (! earliest || clip.getStart() < *earliest)
                earliest = clip.getStart();

    if (earliest)
        seekToSongBeat (*earliest + patternBeat);
}

std::optional<double> MainComponent::patternBeatOfPlayhead (double songBeat) const
{
    auto generator = song.findGenerator (selectedGeneratorId);
    if (! generator)
        return std::nullopt;

    auto pattern = generator->findPattern (selectedPatternId);
    if (! pattern || pattern->getLengthBeats() <= 0.0)
        return std::nullopt;

    const auto patternLength = pattern->getLengthBeats();

    if (patternMode)
        return std::fmod (std::max (0.0, songBeat), patternLength);

    // Inside any placement counts; a clip longer than the pattern loops it, so
    // the position folds back into pattern beats the same way playback does.
    for (const auto& clip : song.getPlaylist().getClips())
    {
        if (clip.getPatternId() != selectedPatternId)
            continue;

        const auto start = clip.getStart();
        const auto length = clip.getLength (patternLength);

        if (songBeat >= start && songBeat < start + length)
            return std::fmod (songBeat - start, patternLength);
    }

    return std::nullopt;
}

void MainComponent::timerCallback()
{
    carve::perf::Scope perfProbe ("main.timer");
    const auto position = transportBar->getTransport().getPosition();
    const auto songBeat = sync::TempoMap (song).beatAt (position);

    playlist.setPlayheadBeats (songBeat);

    const bool follow = transportBar->isFollowingPlayhead() && transportBar->getTransport().isPlaying();
    playlist.followPlayhead (follow);
    updateReferencePlayer();
    updateUnsavedState();

    // The analyzer reads before the master fader, which comes after it.
    if (analyzer != nullptr)
        analyzer->setMonitorGainDb (song.getMasterBus().getVolumeDb());

    // A keyboard plugged in while the app is running: the device list is
    // watched, but the button that greys itself out on it is here.
    transportBar->setRecordAvailable (midiInput->hasMidiInput());
    transportBar->setCaptureAvailable (midiInput->canCapture());
    updateEmptyHint();

    if (generatorWindow != nullptr)
        generatorWindow->setPlayheadPatternBeat (patternBeatOfPlayhead (songBeat), follow);
}

void MainComponent::resized()
{
    // The main window changes size when the iPad is turned; the others are
    // brought along.
    keepWindowsOnScreen();

    songDropOverlay.setBounds (getLocalBounds());

    auto area = getLocalBounds();
    transportBar->setBounds (area.removeFromTop (transportBar->getHeightForWidth (area.getWidth())));
    helpBar.setBounds (area.removeFromBottom (ShortcutHelpBar::preferredHeight));

    if (screenKeyboard != nullptr && screenKeyboard->isVisible())
        screenKeyboard->setBounds (area.removeFromBottom (OnScreenKeyboard::preferredHeight));

    // The transport strip goes at the head of the playlist's toolbar, over
    // the view it plays. Where the playlist is too narrow for both -- an iPad
    // held upright, the browser open on a small window -- it takes a line of
    // its own across the window instead, above the browser and the panel.
    auto& strip = transportBar->getTransportStrip();
    const auto stripWidth = transportBar->getTransportStripWidth();
    constexpr int clipPanelWidth = forTouch (210, 260);
    constexpr int playlistToolsWidth = forTouch (140, 290);   // Paint, Select (and Erase, Add) and zoom

    // The browser is a column beside the playlist, taking its width, as on
    // the Mac: over the playlist it covered the rows its files are dragged
    // onto. The panel is a column too where the playlist keeps
    // room enough beside both -- an iPad held sideways. Held upright it
    // would leave a sliver, so there it stays a drawer over the playlist,
    // shown only while it is wanted (see setPropertiesShown).
    constexpr int minPlaylistWidth = 600;
    const auto browserWidth = browser.isVisible() ? SampleBrowser::preferredWidth : 0;
    const bool panelDrawer = isTouchUi && area.getWidth() - browserWidth - clipPanelWidth < minPlaylistWidth;
    const auto playlistWidth = area.getWidth() - browserWidth
                               - (panelDrawer || ! clipProperties.isVisible() ? 0 : clipPanelWidth);
    const bool inToolbar = playlistWidth >= stripWidth + playlistToolsWidth;

    if (! inToolbar)
        strip.setBounds (area.removeFromTop (transportBar->getTransportStripHeight (area.getWidth())));

    if (panelDrawer)
    {
        // Under the toolbar, so the tools and the transport stay in reach
        // while the drawer is out.
        const auto beside = area.withTrimmedLeft (browserWidth).withTrimmedTop (toolStrip::height);
        clipProperties.setBounds (beside.withLeft (beside.getRight() - clipPanelWidth));
    }
    else if (clipProperties.isVisible())
    {
        clipProperties.setBounds (area.removeFromRight (clipPanelWidth));
    }

    if (browser.isVisible())
        browser.setBounds (area.removeFromLeft (SampleBrowser::preferredWidth));

    if (inToolbar)
        strip.setBounds (area.getX(), area.getY(), stripWidth, toolStrip::height);

    playlist.setToolbarInset (inToolbar ? stripWidth : 0);
    playlistViewport.setBounds (area);
    strip.toFront (false);

    if (panelDrawer)
        clipProperties.toFront (false);

    playlist.hostViewportResized();   // its minimum width is the viewport's

    transientMessage.setArea (area);
    updateEmptyHint();

    if (isTouchUi)
    {
        constexpr int size = touchTarget::minimum;
        gestureHelpButton.setBounds (area.getRight() - size - 12, area.getBottom() - size - 12, size, size);
        gestureHelpButton.toFront (false);
    }

    // Beside the gesture help on a touch screen, which has that corner.
    activity.setArea (area, isTouchUi ? touchTarget::minimum + 12 : 0);
    activity.toFront (false);
}

void MainComponent::updateEmptyHint()
{
    using State = PlaylistEmptyHint::State;
    const auto state = song.getNumGenerators() == 0                    ? State::noGenerators
                     : ! patternMode && song.getLengthBeats() <= 0.0   ? State::noClips
                                                                       : State::hidden;

    // The viewport's space under the rows, which the playlist leaves empty.
    auto area = playlistViewport.getBounds();
    const auto rowsBottom = playlist.getContentHeight() - playlistViewport.getViewPositionY();
    area = area.withTrimmedTop (juce::jlimit (0, area.getHeight(), rowsBottom + 8));

    if (area != emptyHint.getBounds())
        emptyHint.setBounds (area);

    emptyHint.setState (area.getHeight() < 24 ? State::hidden : state);
}

void MainComponent::showSampleSongMenu (juce::Rectangle<int> screenArea)
{
    constexpr int demoId = 1, firstSampleId = 100;

    showMenuForThisPlatform (samplesongmenu::build (demoId, firstSampleId),
                             juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                             [safe = juce::Component::SafePointer (this)] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        if (result == demoId)
            safe->openDemoSong();
        else if (result >= firstSampleId)
            safe->openSampleSong (result - firstSampleId);
    });
}

std::unique_ptr<juce::Component> createMainComponent (AudioDevices& devices)
{
    return std::make_unique<MainComponent> (devices);
}

} // namespace carve::app

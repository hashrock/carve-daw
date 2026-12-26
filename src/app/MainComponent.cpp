// The app's main window: building it, loading a song into it and into
// carve-core, the song's undo and unsaved state, the selection and what it
// opens, and the keys and layout. The rest is split by what it does:
//
//   MainComponentFiles.cpp      opening, saving, recent songs, bundles, MIDI import
//   MainComponentWindows.cpp    the windows and panels it opens
//   MainComponentBounce.cpp     bouncing a generator or a clip to audio
//   MainComponentReference.cpp  reference tracks, the analyzer, Mix Check
//   MainComponentUpdates.cpp    checking for a newer version

#include "MainComponent.h"

#include <utility>

#include "Shortcuts.h"
#include "AppFiles.h"
#include "AppSettings.h"
#include "AppSetup.h"
#include "base/PerfProbe.h"
#include "MenuRise.h"
#include "MessageBoxes.h"
#include "ReducedMotion.h"
#include "SampleSongMenu.h"
#include "sync/ModelInstances.h"
#include "sync/SongPlugins.h"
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
        void play() override                         { playback.playCountedIn (countInBars); }
        void stop() override                         { playback.stop(); }
        double getPositionBeat() override            { return playback.getPositionBeat(); }
        void setPositionBeat (double beat) override  { playback.setPositionBeat (beat); }

        void setLoop (bool looping, double startBeat, double endBeat) override
        {
            // The range is set before it is known (an empty one at first):
            // carve-core refuses a loop shorter than a sample.
            playback.setLoop (looping && endBeat > startBeat, startBeat, endBeat);
        }

        std::optional<double> getPlayheadBeat() override
        {
            return playback.isPlaying() ? std::optional (playback.getPositionBeat()) : std::nullopt;
        }

        void playLive (const juce::String& generatorId, int pitch, int velocity) override
        {
            playback.playLive (generatorId, pitch, velocity);
        }

        int countInBars = 0;   // before the next play()

    private:
        sync::CorePlayback& playback;
    };
}

MainComponent::MainComponent (AudioDevices& devicesToUse)
    : devices (devicesToUse)
{
    menurise::motionIsReduced() = isMotionReduced;

    // The reference player and, after it, the analyzer: the app's own two at
    // the master's end, which carve-core plays (Listening::monitors) from
    // the Shared LiveShared keeps under these keys. These load the files and
    // are what the windows read.
    referencePlayer = std::make_unique<plugins::ReferencePlayer> (plugins::LiveShared::effectKey (sync::referencePlayerEffectId));
    analyzer = std::make_unique<plugins::MasterAnalyzer> (plugins::LiveShared::effectKey (sync::masterAnalyzerEffectId));

    transportBar = std::make_unique<TransportBar> (song, undoManager);
    transportBar->getFileMenuContents = [this]
    {
        return filemenu::Contents { .recentSongs = recentSongNames(), .checksForUpdates = updates::available };
    };
    transportBar->onFileMenuItem = [this] (int itemId) { filemenu::choose (itemId, *this); };
    transportBar->onSave = [this] { saveSong(); };
    transportBar->onUndo = [this] { undo(); };
    transportBar->onRedo = [this] { redo(); };

    recentSongs.setMaxNumberOfItems (10);
    restoreRecentSongs();

    // Live MIDI in. Built before the controller below so that the selection
    // callbacks, which fire from it, always have somewhere to point.
    midiInput = std::make_unique<MidiInputController> (&devices.getMidiInputs(), song, undoManager);
    midiInput->onRecordingChanged = [this] (bool isRecording)
    {
        transportBar->setRecording (isRecording);
        playlist.setRecording (isRecording);
    };
    transportBar->onRecordAudio = [this]
    {
        if (audioRecording->isActive())
            audioRecording->finish();
        else
            audioRecording->start (selectedGeneratorId);
    };
    transportBar->onRecordToggled = [this] (bool shouldRecord)
    {
        midiInput->setRecording (shouldRecord);
    };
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
    generatorController->onOpenVoiceLibrary = [this] { openVoiceLibrary(); };
    generatorController->onVoiceUsed = [this] (const juce::String& voicebank, const juce::StringArray& singers) { voiceUsed (voicebank, singers); };
    generatorController->onSetOffset = [this] (const juce::String& generatorId) { editRowOffset (generatorId); };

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

        if (phoneRoll != nullptr)
        {
            phoneRoll->refresh (song.findGenerator (selectedGeneratorId), selectedPatternId);
            showPhoneView();   // a rename, or the pattern gone
        }

        // Its Use button names the singers still there to be given a voice.
        if (soundLibraryWindow != nullptr)
            soundLibraryWindow->refreshUse();

        // Pattern mode plays a pattern of every generator, not only the
        // selected one, so a pattern deleted or restored on another generator
        // changes what it should play without moving the selection. Cheap
        // when nothing did: setAudition compares by value.
        if (patternMode)
            updateAudition();
    };

    transportBar->onOpenMixer = [this] { openMixer(); };
    transportBar->onExport = [this] { openExport(); };
    addChildComponent (windowTabs);
    AppSettings::get().addChangeListener (this);   // Settings > Windows, and the CPU load
    showAudioLoadIfWanted();
    windowTabs.onWindowsChanged = [this]
    {
        windowTabs.setVisible (windowTabs.hasWindows());
        resized();
    };

    transportBar->onBack = [this] { setPhoneView (PhoneView::playlist); };
    transportBar->onOpenVideo = [this] { openVideo(); };
    transportBar->onOpenAnalyzer = [this] { openAnalyzer(); };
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
        {
            // Not the song on screen: what was in the way may be gone by now.
            if (corePlayback != nullptr && corePlayback->getLoadError().isNotEmpty())
            {
                retryCorePlayback();
                return corePlayback->hasSong();
            }
            return true;
        }

        showTransientMessage (TRANS ("No audio output device, so nothing can be heard"), TRANS ("Settings..."),
                              [this] { openSettings(); });
        return false;
    };

    playlist.onUndo = [this] { undo(); };
    playlist.onRedo = [this] { redo(); };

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

    generatorController->placesFirstPattern = [this] { return ! patternMode; };
    generatorController->getPlayheadBeat = [this] { return transportBar->getTransport().getPositionBeat(); };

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
        clipsSelected = ! items.empty();
        updateSidePanel();
    };

    playlist.onShowDetails = [this] { setPropertiesShown (true); };

    // A flipbook clip opens its editor; any other picture shows its settings,
    // where a GIF can be made a flipbook.
    playlist.onEditVisualClip = [this] (const model::VisualClip& clip)
    {
        if (visual::Flipbook::isFlipbookFile (clip.getFile()))
            generatorController->editFlipbook (clip.getFile());
        else
            setPropertiesShown (true);
    };

    playlist.onNewFlipbook = [this] (const juce::String& generatorId, double startBeat, double lengthBeats)
    {
        if (auto generator = song.findGenerator (generatorId))
        {
            if (generator->showsPictures())
                generatorController->newFlipbook (*generator, startBeat, lengthBeats);
            else
                generatorController->newOverlayClip (*generator, startBeat, lengthBeats);
        }
    };

    clipProperties.onEditFlipbook = [this] (const juce::File& file)
    {
        generatorController->editClipPicture (file);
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

    if (isTouchUi)
        playlist.setToolbarLead (transportBar->getPlayModeSwitch());

    addChildComponent (detailsPane);
    detailsPane.onPutAway = [this] { setPropertiesShown (false); };
    browser.onPutAway = [this] { setBrowserShown (false); };
    trackPanel.onWireEffects = [this] (EffectSlotList& slots, const juce::String& ownerId) { effectWindows.wire (slots, ownerId); };
    trackPanel.onOpenGenerator = [this] (const juce::String& generatorId)
    {
        // The rest have no more to open than this panel.
        if (const auto generator = song.findGenerator (generatorId); generator && generator->playsPatterns())
            playlist.onOpenGenerator (generatorId);
    };
    addChildComponent (browser);
    setPropertiesShown (! isTouchUi && AppSettings::get().getBoolValue (detailsShownSetting, true));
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

    emptyHint.onAddGenerator = [this] (juce::Rectangle<int> area) { generatorController->showAddGeneratorMenu (area); };
    emptyHint.onShowSampleSongs = [this] (juce::Rectangle<int> area) { showSampleSongMenu (area); };
    emptyHint.onOpenGuide = [this] { openGuide(); };
    emptyHint.onOpenUst = [this] { openUst(); };
    addChildComponent (transientMessage);
    addChildComponent (activity);
    addChildComponent (songDropOverlay);
    addActivitySources();

    playlist.onLoadBacking = [this] (const juce::String& generatorId) { chooseBacking (generatorId); };
    playlist.onGetVoice = [this] (const juce::String& generatorId) { getVoiceFor (generatorId); };

    playlist.onFingerNews = [this] (const juce::String& news) { showTransientMessage (news); };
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
    makeAudioRecording();
    wireEffectWindows();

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
        {
            safe->startupUpdateCheck();
            safe->introduceTouchEditing();
        }
    });

    portraits->addListener (this);
}

MainComponent::~MainComponent()
{
    audioRecording.reset();
    portraits->removeListener (this);
    AppSettings::get().removeChangeListener (this);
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
    if (audioRecording != nullptr)
        audioRecording->finish();
    transportBar->getTransport().stop();

    // Nothing of the old song plays on into this one, not even an instrument
    // whose ids match (the same file opened again, or a copy of it): a note
    // stuck in the old one would sound on in the new.
    if (corePlayback != nullptr)
        corePlayback->startOver();
    shownLoadError.clear();   // said of the old song; the new one's is news
    shownLeftOut.clear();

    // The transport outlives the song: without this the
    // new song opens wherever the last one was stopped, often past its end.
    transportBar->getTransport().setPositionBeat (0.0);

    // Its result would land in the song that replaces this one.
    if (bouncer != nullptr)
        bouncer->cancel();

    bounceWindow.reset();

    generatorWindow.reset();

    if (phoneRoll != nullptr)
    {
        phoneRoll->setGenerator ({}, {});   // lets go of the old song's pattern
        phoneView = PhoneView::playlist;
    }

    mixerWindow.reset();
    effectWindows.closeAll();
    videoWindow.reset();
    exportWindow.reset();
    quickVideoWindow.reset();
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
    if (audioRecording != nullptr)
        audioRecording->setSong (song);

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
        retargetPatternEditors();
    };

    liveSync->onHostedPluginChanged = [this] (bool latencyChanged)
    {
        unsavedCheckPending = true;
        mixCheckSongChanged();
        if (latencyChanged)
            coreSongChanged();
    };

    // The switch's callback re-runs the audition, so the call below only
    // matters when the mode was already right.
    if (const auto wanted = opensInPatternMode(); wanted != patternMode)
    {
        const juce::ScopedValueSetter<bool> restoring (restoringPlayMode, true);
        transportBar->setPatternMode (wanted);
    }

    updateAudition();
    videoChanged();

    transportBar->setSong (song);
    playlist.setSong (song);
    clipProperties.setSong (song);
    trackPanel.setSong (song);
    effectWindows.setSong (song);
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

void MainComponent::makeAudioRecording()
{
    if constexpr (! AudioInput::available)
        return;

    auto& settings = AppSettings::get();
    audioInput = std::make_unique<AudioInput> (devices.getDeviceManager(), settings, audioRecorder);

    AudioRecording::Host host;
    host.isPlaying = [this] { return transportBar->getTransport().isPlaying(); };
    host.getPositionBeat = [this] { return transportBar->getTransport().getPositionBeat(); };
    host.play = [this] (int bars)
    {
        auto* transport = static_cast<CoreTransport*> (coreTransport.get());
        if (transport == nullptr)
            return;
        transport->countInBars = bars;
        transportBar->togglePlay();
        transport->countInBars = 0;
    };
    host.setMetronome = [this] (bool on)
    {
        if (corePlayback != nullptr)
            corePlayback->setMetronome (on);
    };
    host.stop = [this] { transportBar->getTransport().stop(); };
    host.setStraightOn = [this] (bool on) { transportBar->setStraightOn (on); };
    host.tell = [] (const juce::String& title, const juce::String& message)
    {
        showMessage (juce::MessageBoxIconType::InfoIcon, title, message);
    };
    host.newFile = [] (const juce::String& trackName)
    {
        return appfiles::freshChild (appfiles::recordings(),
                                     trackName + juce::Time::getCurrentTime().formatted (" %Y-%m-%d %H.%M.%S"), ".wav");
    };
    audioRecording = std::make_unique<AudioRecording> (*audioInput, audioRecorder, settings, undoManager, song, std::move (host));
    audioRecording->onChanged = [this] { audioRecordingChanged(); };

    trackPanel.setRecordSource ({
        [this] { return audioInput->getDeviceNames(); },
        [this] { return audioInput->isOpen() ? audioInput->describe() : juce::String(); },
        [this] { return audioInput->getDeviceName(); },
        [this] (const juce::String& name) { audioInput->setDeviceName (name); },
        [this] { return audioRecording->getChannels(); },
        [this] (int channels) { audioRecording->setChannels (channels); },
        [this] { return audioRecording->getOffsetMs(); },
        [this] (double ms) { audioRecording->setOffsetMs (ms); },
        [this] { return audioRecording->isCountedIn(); },
        [this] (bool on) { audioRecording->setCountedIn (on); },
        [this] { return audioRecording->hasMetronome(); },
        [this] (bool on) { audioRecording->setMetronome (on); },
        [this] { return audioRecording->isListening(); },
        [this] (bool on) { audioRecording->setListening (on); },
        [this] { return audioRecording->isInputOpen(); },
        [this] (int channel) { return audioRecorder.takePeak (channel); } });

    // A take the last run did not get to put in its song: it is a file like
    // any other, once the user knows of it.
    if (const auto left = AudioRecording::takeLeftBehind (settings))
        juce::MessageManager::callAsync ([file = *left]
        {
            showMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("A recording was cut short"),
                         TRANS ("Carve DAW closed while recording. What was recorded until then is kept here; import it onto an audio track to use it:")
                             + "\n\n" + appfiles::describe (file));
        });
}

void MainComponent::audioRecordingChanged()
{
    transportBar->setRecording (audioRecording->isActive() || midiInput->isRecording());
    playlist.setTake ({ audioRecording->getTrackId(), audioRecording->getStartBeat() });
    trackPanel.recordSourceChanged();
    updateRecordButton();
}

void MainComponent::updateRecordButton()
{
    using Records = TransportBar::Records;
    const auto selected = song.findGenerator (selectedGeneratorId);
    // What is being recorded is what the button ends, whatever is selected.
    const bool audio = audioRecording != nullptr
                         && (audioRecording->isActive() || (! midiInput->isRecording() && selected && selected->isAudio()));
    transportBar->setRecords (audio ? Records::audio : midiInput->hasMidiInput() ? Records::midi : Records::nothing);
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

    corePlayback->setTap (&audioRecorder);
    corePlayback->onLoaded = [this] { corePlaybackLoaded(); };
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
    corePlayback->load (song, error, { liveSync->getAudition(), masteringMode, coreMonitors });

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

void MainComponent::corePlaybackLoaded()
{
    const auto& leftOut = corePlayback->getSkipped();
    if (exportWindow != nullptr)
        exportWindow->setLeftOut (leftOut);
    if (leftOut != std::exchange (shownLeftOut, leftOut) && ! leftOut.isEmpty())
        showTransientMessage (TRANS ("Not heard: <tracks>").replace ("<tracks>", leftOut.joinIntoString ("; ")));

    const auto error = corePlayback->getLoadError();
    if (error == std::exchange (shownLoadError, error) || error.isEmpty())
        return;

    juce::Logger::writeToLog ("carve-core playback: " + error);
    const auto text = corePlayback->hasSong() ? TRANS ("The latest changes are not heard: <error>")
                                              : TRANS ("The song cannot be played: <error>");
    showTransientMessage (text.replace ("<error>", error), TRANS ("Retry"), [this] { retryCorePlayback(); });
}

void MainComponent::retryCorePlayback()
{
    shownLoadError.clear();
    reloadCorePlayback();
}

void MainComponent::checkForMissingMedia()
{
    // The song's own folder first, without asking: a project moved with its
    // media whose relative paths no longer line up is the common case, and
    // the one the user cannot be expected to help with.
    if (currentFile != juce::File())
        song.relinkMissingMedia (currentFile.getParentDirectory(), nullptr);

    // The characters after it, on a thread of their own: only the very same
    // file is taken without asking.
    portraits->letGoOfAllBut (song);
    portraits->findInFolder (song, currentFile != juce::File() ? currentFile.getParentDirectory() : juce::File(), true,
                             [safe = juce::Component::SafePointer (this), songHandle = song]
    {
        if (safe != nullptr && safe->song.state == songHandle.state)
            safe->showMissingMedia();
    });
}

void MainComponent::portraitsChanged()
{
    videoChanged();
    playlist.repaint();
}

void MainComponent::showMissingMedia()
{
    if (song.findMissingMedia().empty() && portraits->findMissing (song).empty())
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
    // A take still running is the last thing done: an undo takes that.
    if (audioRecording != nullptr)
        audioRecording->finish();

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
    trackPanel.setGenerator (generatorId);
    updateSidePanel();
    midiInput->setTarget (generatorId, patternId);

    retargetPatternEditors();   // the open ones, to the new selection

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
    if (phone)
    {
        // Asked for from a window, or with one up, it is behind it.
        windowTabs.show (nullptr);
        setPhoneView (PhoneView::pianoRoll);
        return;
    }

    openGeneratorWindow (GeneratorWindow::Tab::pianoRoll);
}

void MainComponent::openGeneratorWindow (GeneratorWindow::Tab tab)
{
    // A video track has no instrument and no patterns: everything about it
    // is on the playlist and in the clip panel, so there is no window to open.
    if (auto generator = song.findGenerator (selectedGeneratorId); generator && generator->isVisual())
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

        generatorWindow->setHistoryCallbacks (
            [safe = juce::Component::SafePointer (this)] { if (safe != nullptr) safe->undo(); },
            [safe = juce::Component::SafePointer (this)] { if (safe != nullptr) safe->redo(); });

        generatorWindow->onSeekPatternBeat =
            [safe = juce::Component::SafePointer (this)] (double patternBeat)
        {
            if (safe != nullptr)
                safe->seekToPatternBeat (patternBeat);
        };

        updateWhereRollIs();
    }

    retargetPatternEditors();
    generatorWindow->showTab (tab);
    bringForward (*generatorWindow);
}

void MainComponent::updateWhereRollIs()
{
    if (generatorWindow != nullptr)
        generatorWindow->setRollElsewhere (phone ? std::function<void()> ([this] { openPatternEditor(); }) : nullptr);
}

void MainComponent::retargetPatternEditors()
{
    if (generatorWindow == nullptr && phoneRoll == nullptr)
        return;

    auto generator = song.findGenerator (selectedGeneratorId);

    std::optional<model::Pattern> pattern;
    juce::String title;

    if (generator)
        if ((pattern = generator->findPattern (selectedPatternId)))
            title = generator->getName() + " / " + pattern->getName();

    // Song before pattern: the roll counts its bars in the song's signature,
    // and this path is reached on load too.
    if (phoneRoll != nullptr)
    {
        phoneRoll->setSong (song);
        phoneRoll->setGenerator (generator, pattern);
        showPhoneView();
    }

    if (generatorWindow != nullptr)
    {
        generatorWindow->setSong (song);
        generatorWindow->setGenerator (generator, std::move (pattern), title);
    }
}

void MainComponent::previewNote (int pitch, int velocity)
{
    // The engine ends it: the roll only tells us a note was touched, never
    // that it was let go. A generator it plays nothing for (a visual
    // sampler) is not heard.
    if (corePlayback != nullptr)
        corePlayback->playGuideNote (selectedGeneratorId, pitch, velocity);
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
        case Action::quickVideo:        openQuickVideo(); break;
        case Action::openUst:           openUst(); break;
        case Action::importMidi:        importMidiSong(); break;
        case Action::closeSong:         closeSong(); break;
        case Action::closeFrontWindow:  closeShortcut.closeFrontWindow(); break;
        case Action::undo:              undo(); break;
        case Action::redo:              redo(); break;
        case Action::toggleBrowser:     toggleBrowser(); break;
        case Action::toggleDetails:     toggleProperties(); break;
        case Action::openMixer:         openMixer(); break;
        case Action::openPatternEditor: openPatternEditor(); break;
        case Action::openVideo:         openVideo(); break;
        case Action::toggleTypingKeyboard: toggleTypingKeyboard(); break;
        case Action::resetSound:        resetSound(); break;
        case Action::openGuide:         openGuide(); break;
        case Action::checkForUpdates:   checkForUpdates (true); break;
        case Action::pluginManager:     openPluginManager(); break;
        case Action::settings:          openSettings(); break;
        case Action::soundLibrary:      openSoundLibrary(); break;
        case Action::about:             if (onShowAbout) onShowAbout(); break;
        case Action::notices:           if (onShowNotices) onShowNotices(); break;
        case Action::analyzer:          openAnalyzer(); break;
        case Action::mixCheck:          openMixCheck(); break;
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
    if (shortcuts::matches (key, shortcuts::Command::exportSong))
    {
        openExport();
        return true;
    }
    if (shortcuts::matches (key, shortcuts::Command::browser))
    {
        toggleBrowser();
        return true;
    }
    if (shortcuts::matches (key, shortcuts::Command::record))
    {
        transportBar->toggleRecord();
        return true;
    }
    if (shortcuts::matches (key, shortcuts::Command::capture))
    {
        capturePlayed();
        return true;
    }
    if (shortcuts::matches (key, shortcuts::Command::typingKeyboard))
    {
        toggleTypingKeyboard();
        return true;
    }
    if (shortcuts::matches (key, shortcuts::Command::resetSound))
    {
        resetSound();
        return true;
    }
    if (shortcuts::matches (key, shortcuts::Command::analyzer))
    {
        openAnalyzer();
        return true;
    }
    if (shortcuts::matches (key, shortcuts::Command::reference))
    {
        toggleReferenceSolo();
        return true;
    }
    if (shortcuts::matches (key, shortcuts::Command::mastering))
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
    // is a Cmd+D with nothing selected. (Unless the keys were changed.)
    if (shortcuts::matches (key, shortcuts::Command::clonePattern))
    {
        generatorController->clonePattern();
        return true;
    }
    return false;
}

void MainComponent::seekToSongBeat (double beat)
{
    transportBar->getTransport().setPositionBeat (std::max (0.0, beat));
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
            if (const auto patternStart = clip.getStart() - clip.getOffset(); ! earliest || patternStart < *earliest)
                earliest = patternStart;

    if (earliest)
        seekToSongBeat (juce::jmax (0.0, *earliest + patternBeat));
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
            return clip.patternBeatAt (songBeat - start, patternLength);
    }

    return std::nullopt;
}

void MainComponent::timerCallback()
{
    carve::perf::Scope perfProbe ("main.timer");
    const auto songBeat = transportBar->getTransport().getPositionBeat();

    playlist.setPlayheadBeats (songBeat);
    playlist.updateMeters (peakSource);
    trackPanel.updateMeter (peakSource);

    const bool follow = transportBar->isFollowingPlayhead() && transportBar->getTransport().isPlaying();
    playlist.followPlayhead (follow);
    updateReferencePlayer();
    updateUnsavedState();

    // The analyzer reads before the master fader, which comes after it.
    if (analyzer != nullptr)
        analyzer->setMonitorGainDb (song.getMasterBus().getVolumeDb());

    // A keyboard plugged in while the app is running: the device list is
    // watched, but the button that greys itself out on it is here.
    updateRecordButton();
    if (audioRecording != nullptr && audioRecording->isListening() && ! trackPanel.isShowingRecordPanel())
        audioRecording->setListening (false);
    transportBar->setCaptureAvailable (midiInput->canCapture());
    updateEmptyHint();

    if (generatorWindow != nullptr)
        generatorWindow->setPlayheadPatternBeat (patternBeatOfPlayhead (songBeat), follow);

    if (phoneRoll != nullptr && phoneRoll->isVisible())
        phoneRoll->setPlayheadBeat (patternBeatOfPlayhead (songBeat), follow);
}

bool MainComponent::windowsGoInTabs() const
{
    return phone || (isTouchUi && AppSettings::get().getBoolValue (windowsInTabsSettingKey, false));
}

void MainComponent::showAudioLoadIfWanted()
{
    AudioLoadSource source;

    if (AppSettings::get().getBoolValue (showAudioLoadSettingKey, false))
        source = [&manager = devices.getDeviceManager()] { return audioLoadOf (manager); };

    transportBar->setAudioLoadSource (std::move (source));
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    showAudioLoadIfWanted();

    if (windowTabs.isActive() != windowsGoInTabs())
        resized();
}

void MainComponent::resized()
{
    // The main window changes size when the iPad is turned; the others are
    // brought along.
    keepWindowsOnScreen();

    songDropOverlay.setBounds (getLocalBounds());

    setPhoneLayout (PhoneLayout::appliesTo (getWidth()));
    windowTabs.setActive (windowsGoInTabs());

    if (phone)
    {
        layOutForPhone();
        return;
    }

    auto area = getLocalBounds();
    windowTabs.setBounds (area.removeFromTop (windowTabs.hasWindows() ? WindowTabs::preferredHeight : 0));
    transportBar->setBounds (area.removeFromTop (transportBar->getHeightForWidth (area.getWidth())));
    helpBar.setBounds (area.removeFromBottom (ShortcutHelpBar::preferredHeight));

    if (screenKeyboard != nullptr && screenKeyboard->isVisible())
        screenKeyboard->setBounds (area.removeFromBottom (OnScreenKeyboard::preferredHeight));

    auto& strip = transportBar->getTransportStrip();
    const auto stripWidth = transportBar->getTransportStripWidth();
    const auto panes = SongPanes::layOut ({ .area = area, .browser = browserSlide, .details = detailsSlide, .stripWidth = stripWidth,
                                            .stripHeight = transportBar->getTransportStripHeight (area.getWidth()) });
    area = panes.playlist;

    browser.setBounds (panes.browser);
    detailsPane.setBounds (panes.details);
    windowTabs.setWindowArea (localAreaToGlobal (panes.window));

    // Under a window the playlist's tools have nothing to act on: the strip's
    // background runs over them.
    strip.setBounds (panes.stripInToolbar && windowTabs.isWindowUp() ? panes.strip.withWidth (panes.playlist.getWidth()) : panes.strip);
    playlist.setToolbarInset (panes.stripInToolbar ? stripWidth : 0);
    playlistViewport.setBounds (area);
    strip.toFront (false);

    detailsAreDrawer = panes.detailsAreDrawer;

    if (detailsAreDrawer)
        detailsPane.toFront (false);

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

bool MainComponent::opensInPatternMode() const
{
    // A song opens in the mode it was left in. One that never said: if it
    // has been arranged, Song mode, so the first Space plays it as arranged
    // rather than looping one pattern; with nothing on the playlist, Pattern
    // mode, the only mode that plays anything in it. A phone's main view is
    // the Playlist, so there it is Song mode either way.
    return song.getSavedPatternMode().value_or (! phone && song.getLengthBeats() <= 0.0);
}

void MainComponent::setPhoneLayout (bool shouldBePhone)
{
    if (std::exchange (phone, shouldBePhone) == shouldBePhone)
        return;

    transportBar->setPhoneLayout (phone);

    if (phone && phoneRoll == nullptr)
    {
        phoneRoll = std::make_unique<GeneratorPianoRoll> (undoManager, *generatorController);
        phoneRoll->setCompact (true);
        phoneRoll->setPreviewNoteCallback ([this] (int pitch, int velocity) { previewNote (pitch, velocity); });
        phoneRoll->setHistoryCallbacks ([this] { undo(); }, [this] { redo(); });
        phoneRoll->onSeekPatternBeat = [this] (double beat) { seekToPatternBeat (beat); };
        addChildComponent (*phoneRoll);
        retargetPatternEditors();
    }

    if (phone)
    {
        // The first layout comes after the first song, which was opened as
        // on a larger screen. Not the user's choice, so not written to it.
        const juce::ScopedValueSetter<bool> notTheUsers (restoringPlayMode, true);
        transportBar->setPatternMode (opensInPatternMode());
    }

    // What a phone has no place for, put back as it was on the way out.
    browser.setVisible (! phone && browserSlide.isPresent());
    helpBar.setVisible (! phone);

    if (screenKeyboard != nullptr && phone)
        setScreenKeyboardShown (false);

    playlist.setCompact (phone);
    phoneWindow() = phone ? this : nullptr;
    updateWhereRollIs();
    showPhoneView();
}

void MainComponent::layOutForPhone()
{
    // The roll has a way back to the Playlist, and the tabs are there: it is
    // the same size with windows open as without.
    const bool rollAlone = phoneView == PhoneView::pianoRoll && ! windowTabs.isWindowUp();
    const auto places = PhoneLayout::layOut ({ .area = getLocalBounds(),
                                               .topBarHeight = transportBar->getHeightForWidth (getWidth()),
                                               .tabsHeight = windowTabs.hasWindows() && ! rollAlone ? WindowTabs::preferredHeight : 0,
                                               .details = detailsSlide });
    auto& strip = transportBar->getTransportStrip();

    windowTabs.setBounds (places.tabs);
    windowTabs.setWindowArea (localAreaToGlobal (places.window));
    transportBar->setBounds (places.topBar);
    playlist.setToolbarInset (0);
    playlistViewport.setBounds (places.view);
    playlist.hostViewportResized();
    phoneRoll->setBounds (places.view);
    detailsPane.setBounds (places.sheet);
    strip.setBounds (places.transport);
    updateEmptyHint();

    constexpr int size = touchTarget::minimum;
    // Above the help button, which would cover the end of a message as wide
    // as a phone. The roll has none.
    transientMessage.setArea (phoneView == PhoneView::pianoRoll ? places.view : places.view.withTrimmedBottom (size + 12));
    gestureHelpButton.setBounds (places.view.getRight() - size - 12, places.view.getBottom() - size - 12, size, size);
    gestureHelpButton.toFront (false);
    activity.setArea (places.view, touchTarget::minimum + 12);
    activity.toFront (false);

    // The sheet slides out from behind the transport.
    detailsPane.toFront (false);
    strip.toFront (false);
}

bool MainComponent::goBack()
{
    // From the top: a phone's other windows are hidden behind their tabs.
    auto& desktop = juce::Desktop::getInstance();

    for (int i = desktop.getNumComponents(); --i >= 0;)
        if (auto* window = dynamic_cast<juce::DocumentWindow*> (desktop.getComponent (i));
            window != nullptr && window->isVisible() && ! window->isParentOf (this))
        {
            window->closeButtonPressed();
            return true;
        }

    if (! phone)
        return false;

    if (areDetailsShown())
    {
        toggleProperties();
        return true;
    }

    if (phoneView == PhoneView::playlist)
        return false;

    setPhoneView (PhoneView::playlist);
    return true;
}

void MainComponent::setPhoneView (PhoneView view)
{
    phoneView = view;
    showPhoneView();
}

void MainComponent::showPhoneView()
{
    // The roll only ever shows a pattern: with it gone -- its track deleted,
    // the clip that made it undone -- there is nothing to stay for.
    const auto generator = song.findGenerator (selectedGeneratorId);

    if (! generator || ! generator->findPattern (selectedPatternId))
        phoneView = PhoneView::playlist;

    const bool roll = phone && phoneView == PhoneView::pianoRoll;
    playlistViewport.setVisible (! roll);
    gestureHelpButton.setVisible (isTouchUi && ! roll);   // what it lists is the playlist's
    transportBar->setPhoneRollTitle (roll ? generator->getName() : juce::String());

    if (phoneRoll != nullptr && phoneRoll->isVisible() != roll)
    {
        phoneRoll->setVisible (roll);

        if (phone)
            layOutForPhone();
    }

    updateEmptyHint();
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

    emptyHint.setState (area.getHeight() < 24 || ! playlistViewport.isVisible() ? State::hidden : state);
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

void MainComponent::showPictureMenu (juce::Rectangle<int> screenArea)
{
    juce::PopupMenu menu;

    // The one being drawn, first: it may be all that is missing.
    if (const auto open = generatorController->getFlipbookNameToPlace(); open.isNotEmpty())
    {
        menu.addItem (1, TRANS ("Place <name> in Song").replace ("<name>", open));
        menu.addSeparator();
    }

    menu.addItem (2, TRANS ("New Flipbook..."));
    menu.addItem (3, TRANS ("Load GIF..."));

    showMenuForThisPlatform (menu, juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                             [safe = juce::Component::SafePointer (this)] (int result)
    {
        if (safe == nullptr)
            return;

        if (result == 1)
            safe->generatorController->placeOpenFlipbook();
        else if (result == 2)
            safe->generatorController->newFlipbookInSong();
        else if (result == 3)
            safe->generatorController->loadGif();
    });
}

void MainComponent::editRowOffset (const juce::String& generatorId)
{
    // Pattern mode shows no clips to select.
    transportBar->setPatternMode (false);

    if (! playlist.selectFirstClipOf (generatorId))
        return;

    setPropertiesShown (true);
    clipProperties.editOffset();
}

std::unique_ptr<juce::Component> createMainComponent (AudioDevices& devices)
{
    return std::make_unique<MainComponent> (devices);
}

} // namespace carve::app

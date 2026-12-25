// The windows and panels the main window opens and keeps: export, settings,
// the sound library, video, the mixer, the browser and properties panels,
// the on-screen keyboard and the plugin manager, and the transient messages
// and toggles the transport bar asks for.

#include "MainComponent.h"
#include "Shortcuts.h"
#include "AppSettings.h"
#include "ReducedMotion.h"
#include "base/PerfProbe.h"
#include "KeyNames.h"
#include "sync/CoreRender.h"
#include "sync/TempoMap.h"

namespace carve::app
{

void MainComponent::openExport()
{
    if (exportWindow != nullptr)
    {
        bringForward (*exportWindow);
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
    if (corePlayback != nullptr)
        exportWindow->setLeftOut (corePlayback->getSkipped());
    exportWindow->setOnAddPictures ([safe = juce::Component::SafePointer (this)] (juce::Rectangle<int> screenArea)
    {
        if (safe != nullptr)
            safe->showPictureMenu (screenArea);
    });
    exportWindow->setOnQuickVideo ([safe = juce::Component::SafePointer (this)]
    {
        if (safe != nullptr)
            safe->openQuickVideo();
    });

    exportWindow->setOnGetVoice ([safe = juce::Component::SafePointer (this)] (const juce::String& generatorId)
    {
        if (safe != nullptr)
            safe->getVoiceFor (generatorId);
    });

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

void MainComponent::openQuickVideo()
{
    if (quickVideoWindow != nullptr)
    {
        bringForward (*quickVideoWindow);
        return;
    }

    quickVideoWindow = std::make_unique<QuickVideoWindow> (song, undoManager, [safe = juce::Component::SafePointer (this)] (bool wasPut, bool exports)
    {
        juce::MessageManager::callAsync ([safe, wasPut, exports]
        {
            if (safe == nullptr)
                return;

            safe->quickVideoWindow.reset();

            // Pictures are seen in Song mode only.
            if (wasPut && safe->patternMode)
                safe->transportBar->setPatternMode (false);

            if (exports)
            {
                safe->openExport();
                safe->exportWindow->chooseVideo();
            }
        });
    });
}

void MainComponent::capturePlayed()
{
    // Shift-Cmd-R reaches here whether or not the button is lit.
    if (! midiInput->canCapture())
    {
        showTransientMessage (TRANS ("Nothing to capture: play something on a MIDI keyboard or the computer keyboard (<typingKeyboard>) first"));
        return;
    }

    if (generatorController->capturePattern (midiInput->getPlayed()))
        midiInput->clearPlayed();
}

void MainComponent::showTransientMessage (const juce::String& text, const juce::String& buttonText,
                                          std::function<void()> buttonAction)
{
    transientMessage.show (shortcuts::fill (text), buttonText, std::move (buttonAction));
}

void MainComponent::toggleTypingKeyboard()
{
    auto& typing = midiInput->getTypingKeyboard();
    typing.setEnabled (! typing.isEnabled());

    // The touch build's keyboard button is the on-screen keyboard's; on the
    // desktop it is this one's, lit while the letters are notes.
    if (! isTouchUi)
        transportBar->setKeyboardShown (typing.isEnabled());

    showTransientMessage (typing.isEnabled() ? TRANS ("The computer keyboard plays notes (<typingKeyboard> to stop)")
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
    retryCorePlayback();
    if (corePlayback == nullptr || corePlayback->getLoadError().isEmpty())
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

void MainComponent::openSettings()
{
    if (settingsWindow != nullptr)
    {
        bringForward (*settingsWindow);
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
    generatorController->libraryOpened();
    auto& window = showSoundLibraryWindow();
    window.setVoicebanksOnly (false);

    if (packId.isNotEmpty())
        window.select (packId);
}

void MainComponent::getVoiceFor (const juce::String& generatorId)
{
    generatorController->selectGenerator (generatorId);
    generatorController->getVoiceForSelected();
}

// Back to the song, where there is something to do with it: under tabs the
// library covers it, and stayed exactly as it was when its button was pressed.
void MainComponent::voiceUsed (const juce::String& voicebank, const juce::StringArray& singers)
{
    if (windowTabs.isWindowUp())
        windowTabs.show (nullptr);

    showTransientMessage ((singers.isEmpty() ? TRANS ("<voicebank> was added as a new singer")
                                             : TRANS ("<voicebank> sings now (<parts>)"))
                              .replace ("<voicebank>", voicebank)
                              .replace ("<parts>", singers.joinIntoString (", ")));
}

void MainComponent::openVoiceLibrary()
{
    showSoundLibraryWindow().setVoicebanksOnly (true);
}

SoundLibraryWindow& MainComponent::showSoundLibraryWindow()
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
                                                           : kind == SoundLibrary::Kind::sfz     ? MediaKind::sfz
                                                                                                  : MediaKind::voicebank,
                                                           entry);
        };

        soundLibraryWindow = std::make_unique<SoundLibraryWindow> (*soundLibrary, std::move (onUse), std::move (onClose));
        soundLibraryWindow->setDescribeVoicebankUse ([safe = juce::Component::SafePointer (this)]
        {
            return safe != nullptr ? safe->generatorController->describeVoiceTargets() : juce::String();
        },
        [safe = juce::Component::SafePointer (this)]
        {
            return safe != nullptr ? safe->generatorController->describeMissingVoice() : juce::String();
        });
    }

    bringForward (*soundLibraryWindow);
    return *soundLibraryWindow;
}

void MainComponent::openVideo()
{
    if (videoWindow != nullptr)
    {
        bringForward (*videoWindow);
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
    videoWindow = std::make_unique<VideoWindow> (visual::getVideoSize (song.getVideoShape()), std::move (onClose), std::move (keyHandler));

    auto& view = videoWindow->getView();
    view.getPositionSeconds = [this] { return getPlayheadSeconds(); };
    view.getScene = [this]() -> const visual::VisualScene& { return getVisualScene(); };
    view.getSpectrum = [this] { return getHeardSpectrum(); };
    view.onChooseShape = [this] (model::Song::VideoShape shape) { chooseVideoShape (song, shape, &undoManager); };
}

double MainComponent::getPlayheadSeconds() const
{
    return sync::TempoMap (song).secondsAt (transportBar->getTransport().getPositionBeat());
}

const visual::VisualScene& MainComponent::getVisualScene()
{
    if (visualSceneIsStale && liveSync != nullptr)
    {
        // Pattern mode shows what it plays: the auditioned patterns, looped.
        const auto& audition = liveSync->getAudition();
        portraits->wantAllOf (song);
        visualScene = visual::VisualScene::build (song, audition ? &*audition : nullptr);
        // Every picture on the playlist stays decoded, shown or not: the
        // clip panel's preview and the clips' thumbnails read them too.
        std::vector<juce::File> files;
        for (const auto& clip : song.getPlaylist().getVisualClips())
            if (clip.namesFile())
                files.push_back (clip.getFile());
        visual::getSharedMediaCache().retainOnly (files);
        visualSceneIsStale = false;
    }

    return visualScene;
}

visual::SpectrumLevels MainComponent::getHeardSpectrum() const
{
    if (analyzer == nullptr)
        return {};

    constexpr auto count = visual::spectrumSamplesNeeded;
    static_assert (count <= plugins::MasterAnalyzer::ringSize);
    std::vector<float> left ((size_t) count), right ((size_t) count);
    analyzer->copyRecentSamples (left.data(), right.data(), count);

    for (size_t i = 0; i < left.size(); ++i)
        left[i] = 0.5f * (left[i] + right[i]);

    return visual::spectrumAt (left.data(), count, analyzer->getReadings().sampleRate);
}

void MainComponent::videoChanged()
{
    visualSceneIsStale = true;

    if (transportBar == nullptr)
        return;

    const auto generators = song.getGenerators();
    transportBar->setVideoAvailable (std::any_of (generators.begin(), generators.end(),
                                                  [] (const model::Generator& g) { return g.isVisual(); }));
}

void MainComponent::wireEffectWindows()
{
    // An effect's window draws in the tempo at the playhead (the Ducker's
    // beat): the app's transport, which carve-core plays from.
    effectWindows.setPlayheadSource ([safe = juce::Component::SafePointer (this)]
    {
        return safe != nullptr && safe->transportBar != nullptr ? safe->getPlayheadSeconds() : 0.0;
    });
    effectWindows.setLoopSource ([safe = juce::Component::SafePointer (this)]
    {
        if (safe == nullptr || safe->transportBar == nullptr || ! safe->transportBar->getTransport().isLooping())
            return juce::Range<double>();
        const auto beats = safe->transportBar->getTransport().getLoopRange();
        const sync::TempoMap tempo (safe->song);
        return juce::Range<double> (tempo.secondsAt (beats.getStart()), tempo.secondsAt (beats.getEnd()));
    });
    // The one playback is playing (coreSongChanged loads it), so the preview
    // and what is heard never disagree about Pattern mode.
    effectWindows.setAuditionSource ([safe = juce::Component::SafePointer (this)]
    {
        return safe != nullptr && safe->liveSync != nullptr ? safe->liveSync->getAudition() : std::nullopt;
    });
}

void MainComponent::openMixer()
{
    if (mixerWindow != nullptr)
    {
        bringForward (*mixerWindow);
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
    mixerWindow = std::make_unique<MixerWindow> (undoManager, effectWindows, std::move (onClose), std::move (keyHandler));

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
    peakSource = {};
    if (corePlayback != nullptr)
        peakSource = [this] (const juce::String& id, const void* reader)
        {
            return corePlayback != nullptr ? corePlayback->takePeaks (id, reader) : std::nullopt;
        };
    transportBar->setPeakSource (peakSource);
    if (mixerWindow != nullptr)
        mixerWindow->setPeakSource (peakSource);
}

void MainComponent::setMasteringMode (bool on)
{
    masteringMode = on;
    effectWindows.setMasteringMode (on);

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
    setBrowserShown (! browserSlide.isOpen());
}

void MainComponent::setBrowserShown (bool shown)
{
    transportBar->setBrowserShown (shown);
    slidePane (browserSlide, shown);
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
    // A drawer is part of what an open window covers, so it is the song that
    // is asked for as much as its details.
    if (windowTabs.isWindowUp() && detailsAreDrawer)
    {
        windowTabs.show (nullptr);
        setPropertiesShown (true);
        return;
    }

    setPropertiesShown (! detailsSlide.isOpen());
}

void MainComponent::setPropertiesShown (bool shown)
{
    if (! isTouchUi)
        AppSettings::get().setValue (detailsShownSetting, shown);

    updateSidePanel();
    transportBar->setPropertiesShown (shown);
    slidePane (detailsSlide, shown);
}

void MainComponent::slidePane (PaneSlide& slide, bool open)
{
    slide.setOpen (open, isShowing() && ! isMotionReduced(), juce::Time::getMillisecondCounterHiRes());

    if (slide.isMoving() && paneFrames.isEmpty())
        paneFrames = juce::VBlankAttachment (this, [this] { panesMoved(); });

    panesMoved();
}

void MainComponent::panesMoved()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const bool browserMoves = browserSlide.advance (now), detailsMove = detailsSlide.advance (now);

    // There until it has gone all the way. The browser remembers its own.
    browser.setVisible (! phone && browserSlide.isPresent());
    detailsPane.setVisible (detailsSlide.isPresent());
    resized();

    // Not from inside its own call.
    if (! browserMoves && ! detailsMove && ! paneFrames.isEmpty())
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer (this)]
        {
            if (safe != nullptr && ! safe->browserSlide.isMoving() && ! safe->detailsSlide.isMoving())
                safe->paneFrames = {};
        });
}

void MainComponent::updateSidePanel()
{
    // With no track at all, the clip panel says that nothing is selected.
    const bool showTrack = ! clipsSelected && song.findGenerator (selectedGeneratorId).has_value();
    detailsPane.show (showTrack ? DetailsPane::Shows::track : DetailsPane::Shows::clip);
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
        bringForward (*pluginScanWindow);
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

} // namespace carve::app

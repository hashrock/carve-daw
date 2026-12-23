#include "GeneratorWindow.h"
#include "AppSettings.h"
#include "HelpLink.h"

#include "plugins/HostedInstance.h"
#include "plugins/LiveShared.h"
#include "plugins/NoteMonitorKernel.h"
#include "kernels/sampler/Sampler.h"
#include "KeyNames.h"

#include "InstrumentEditors.h"
#include "plugins/InstrumentData.h"
#include "plugins/InstrumentTargets.h"
#include "voice/Arpasing.h"
#include "voice/Korean.h"
#include "voice/VocalScore.h"

namespace carve::app
{

PatternPicker::PatternPicker()
{
    patterns.setTextWhenNothingSelected ("(no pattern)");
    patterns.onChange = [this]
    {
        const int index = patterns.getSelectedItemIndex();

        if (index >= 0 && index < patternIds.size() && onPatternPicked)
            onPatternPicked (patternIds[index]);
    };

    newButton.onClick   = [this] { if (onNewPattern) onNewPattern(); };
    cloneButton.onClick = [this] { if (onClonePattern) onClonePattern(); };

    newButton.setTooltip (TRANS ("New pattern"));
    cloneButton.setTooltip (keynames::forPlatform (TRANS ("Clone this pattern (<clonePattern>)")));
    menuButton.setTooltip (TRANS ("Rename, delete, copy, transpose, MIDI in/out"));

    menuButton.onClick = [this]
    {
        if (onPatternMenu)
            onPatternMenu (localAreaToGlobal (menuButton.getBounds()));
    };

    newButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    cloneButton.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    menuButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    for (auto* child : std::initializer_list<juce::Component*> { &patterns, &newButton, &cloneButton, &menuButton })
    {
        child->setWantsKeyboardFocus (false);
        addAndMakeVisible (child);
    }
}

void PatternPicker::setFromGenerator (const std::optional<model::Generator>& generator,
                       const juce::String& selectedPatternId)
{
    patternIds.clear();
    patterns.clear (juce::dontSendNotification);

    // An audio generator's clips are the files placed on it, a visual
    // sampler's the pictures: neither has patterns, so there is nothing
    // here to pick or to make.
    const bool hasPatterns = generator.has_value() && generator->playsPatterns();

    if (hasPatterns)
    {
        const auto list = generator->getPatterns();

        for (int i = 0; i < (int) list.size(); ++i)
        {
            const auto name = list[(size_t) i].getName();

            patternIds.add (list[(size_t) i].getId());
            patterns.addItem (name.isNotEmpty() ? name : "(unnamed)", i + 1);
        }

        if (const int index = patternIds.indexOf (selectedPatternId); index >= 0)
            patterns.setSelectedItemIndex (index, juce::dontSendNotification);
    }

    patterns.setEnabled (hasPatterns);
    newButton.setEnabled (hasPatterns);

    // Nothing selected means nothing to copy or to act on, which is the
    // state a song with no generators at all opens in.
    const bool hasSelection = hasPatterns && patterns.getSelectedItemIndex() >= 0;
    cloneButton.setEnabled (hasSelection);
    menuButton.setEnabled (hasSelection);
}

void PatternPicker::resized()
{
    auto area = getLocalBounds();

    // The buttons keep their width and the list takes the rest, so Clone
    // never moves out from under the pointer.
    menuButton.setBounds (area.removeFromRight (buttonSize));
    cloneButton.setBounds (area.removeFromRight (buttonSize));
    newButton.setBounds (area.removeFromRight (buttonSize));
    area.removeFromRight (4);
    patterns.setBounds (area);
}

std::optional<juce::Point<int>> InstrumentView::getPreferredSize() const
{
    if (externalEditor != nullptr)
        return juce::Point<int> (externalEditor->getWidth(),
                                 externalEditor->getHeight() + (presetBar != nullptr ? PresetBar::height : 0));

    if (shownKind == Kind::drumKit)
        return juce::Point<int> (640, 384);

    if (shownKind == Kind::visualSampler)
        return juce::Point<int> (560, 160);

    // The built-in editors size themselves, or say what they would like
    // to be when they fill the window they are given.
    if (builtInEditor != nullptr)
        return builtInEditor->getPreferredSize();

    return std::nullopt;
}

std::optional<juce::Point<int>> InstrumentView::getMinimumSize() const
{
    if (externalEditor != nullptr || shownKind == Kind::drumKit || shownKind == Kind::visualSampler)
        return getPreferredSize();

    return std::nullopt;
}

void InstrumentView::childBoundsChanged (juce::Component* child)
{
    if (child != nullptr && child == externalEditor.get()
         && child->getBounds().withZeroOrigin() != lastEditorSize)
    {
        lastEditorSize = child->getBounds().withZeroOrigin();

        if (onPreferredSizeChanged)
            onPreferredSizeChanged();
    }
}

InstrumentView::InstrumentView (EditorHost& hostToUse, juce::UndoManager& um)
    : host (hostToUse), undoManager (um)
{
    info.setJustificationType (juce::Justification::centred);
    info.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    addAndMakeVisible (info);

    // The controller hangs its replace/clear menu off the pad itself.
    pads.onPadClicked = [this] (int pad)
    {
        selectPad (pad);
        host.padClicked (pad, pads.localAreaToGlobal (pads.getPadBounds (pad)));
    };
    pads.onPadTriggered = [this] (int pad)
    {
        selectPad (pad);

        // The same guide-note path the piano roll previews through, on the
        // note the pad is mapped to.
        if (onPreviewNote)
            onPreviewNote (drumkit::getNoteForPad (pad), drumkit::previewVelocity);
    };
    pads.onFilesDropped = [this] (int startPad, const juce::StringArray& files)
    {
        host.padFilesDropped (startPad, files);
    };
    pads.isInterestedInFiles = [this] (const juce::StringArray& files)
    {
        return host.canImportAudioFiles (files);
    };
    addChildComponent (pads);

    const char* names[] = { "Volume", "Pitch", "Length" };
    const char* units[] = { " dB", " st", " %" };
    for (int i = 0; i < 3; ++i)
    {
        auto& slider = padControls[(size_t) i];
        padLabels[(size_t) i].setText (names[i], juce::dontSendNotification);
        slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 90, 20);
        setAccentColour (slider, juce::Slider::rotarySliderFillColourId, palette::accent);
        slider.setDoubleClickReturnValue (true, i == 2 ? 100.0 : 0.0);
        slider.setRange (i == 0 ? -48.0 : i == 1 ? -24.0 : 1.0,
                         i == 0 ? 48.0 : i == 1 ? 24.0 : 100.0,
                         i == 0 ? 0.1 : i == 1 ? 1.0 : 0.1);
        slider.setTextValueSuffix (units[i]);
        slider.onValueChange = [this, i]
        {
            const auto value = padControls[(size_t) i].getValue();
            // Keep the document's seconds representation; zero means
            // the whole source, including when that source is replaced.
            host.setPadParameterForSelected (selectedPad, i,
                i == 2 ? (value >= 100.0 ? 0.0 : padSourceSeconds * value / 100.0) : value);
        };
        addChildComponent (slider);
        addChildComponent (padLabels[(size_t) i]);
    }
    padControls[2].setTooltip (TRANS ("Percentage of the sample to play. 100% plays all of it (the whole slice, for one sent from the Break Slicer). Double-click to reset."));
    addChildComponent (padTitle);


    loadSampleButton.onClick = [this] { host.chooseSampleForSelected(); };
    addChildComponent (loadSampleButton);

    sampleName.setJustificationType (juce::Justification::centred);
    sampleName.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
    addChildComponent (sampleName);

    recentSamples.onChosen = [this] (const juce::File& file)
    {
        host.recentMediaChosen (MediaKind::sample, file);
    };
    addChildComponent (recentSamples);

    samplerHelpButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff3d3d46));
    samplerHelpButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xffd8d8dc));
    samplerHelpButton.setTooltip (TRANS ("How this works, with the sound to try, in the interactive help (opens the browser)"));
    samplerHelpButton.onClick = [] { helpPageFor (kernels::sampler::Sampler::info.xmlTypeName).launchInDefaultBrowser(); };
    addChildComponent (samplerHelpButton);

    dropHint.setText (TRANS ("or drop an audio file here"), juce::dontSendNotification);
    dropHint.setJustificationType (juce::Justification::centred);
    dropHint.setColour (juce::Label::textColourId, juce::Colour (0xff5e5e68));
    addChildComponent (dropHint);
}

bool InstrumentView::isInterestedInFileDrag (const juce::StringArray& files)
{
    return shownKind == Kind::sampler && host.canImportAudioFiles (files);
}

void InstrumentView::filesDropped (const juce::StringArray& files, int, int)
{
    setSampleDragOver (false);
    host.sampleFilesDropped (files);
}

void InstrumentView::paint (juce::Graphics& g)
{
    if (shownKind == Kind::drumKit)
    {
        g.setColour (juce::Colour (0xff2b2b30));
        g.fillRoundedRectangle (padPanelBounds.toFloat(), 6.0f);
    }
    if (shownKind != Kind::sampler)
        return;

    // The drop zone is the whole view; the outline says so while a file
    // is over it, and dashed, so it reads as a target rather than a box.
    juce::Path outline;
    outline.addRoundedRectangle (getLocalBounds().toFloat().reduced (12.0f), 6.0f);

    juce::Path dashed;
    const float dashes[] = { 6.0f, 4.0f };
    juce::PathStrokeType (sampleDragOver ? 2.0f : 1.0f).createDashedStroke (dashed, outline, dashes, 2);

    g.setColour (sampleDragOver ? juce::Colours::white : juce::Colour (0xff3a3a40));
    g.fillPath (dashed);
}

InstrumentView::~InstrumentView()
{
    clearEditors();
}

void InstrumentView::setGenerator (const std::optional<model::Generator>& generator)
{
    const auto kind = kindFor (generator);

    // What the view shows is told apart by the generator, the type of its
    // built-in editor and the tree that editor edits (a new instrument is a
    // new tree), or the external instance; a kit by what lights its pads.
    const auto generatorId = generator ? generator->getId() : juce::String();
    const auto editorType = generator && kind == Kind::instrument ? getInstrumentEditorType (*generator) : juce::String();
    const auto state = editorType.isNotEmpty() && generator->keepsPluginState() ? generator->getInternalState (editorType)
                                                                                : juce::ValueTree();
    auto hosted = generator && kind == Kind::instrument && editorType.isEmpty()
                      ? plugins::LiveShared::findObject<plugins::HostedInstance> (plugins::LiveShared::instrumentKey (generatorId))
                      : nullptr;

    // A drum kit's pads light from the counts carve-core keeps of the notes
    // its sampler is handed (CoreRender). Anything else has no pads to light.
    const auto monitor = kind == Kind::drumKit
                             ? plugins::LiveShared::obtain<plugins::NoteMonitorKernel> (plugins::LiveShared::monitorKey (generatorId))
                             : nullptr;

    if (kind == shownKind && generatorId == shownGeneratorId && editorType == shownEditorType
         && state == shownState && hosted == shownHosted
         && (kind != Kind::drumKit || monitor == pads.getActivitySource()))
        return;

    clearEditors();
    shownKind = kind;
    shownGeneratorId = generatorId;
    shownEditorType = editorType;
    shownState = state;

    const bool hasPads = kind == Kind::drumKit;
    pads.setActivitySource (monitor);

    pads.setVisible (hasPads);
    padTitle.setVisible (kind == Kind::drumKit);
    for (int i = 0; i < 3; ++i)
    {
        padControls[(size_t) i].setVisible (kind == Kind::drumKit);
        padLabels[(size_t) i].setVisible (kind == Kind::drumKit);
    }
    loadSampleButton.setVisible (kind == Kind::sampler);
    recentSamples.setVisible (false);   // refresh() shows it, for an empty sampler
    sampleName.setVisible (kind == Kind::sampler);
    dropHint.setVisible (kind == Kind::sampler);
    samplerHelpButton.setVisible (kind == Kind::sampler || kind == Kind::drumKit);
    info.setVisible (false);
    repaint();

    if (kind == Kind::instrument)
    {
        if (auto editor = editorType.isNotEmpty() ? createInstrumentEditor (*generator, &undoManager, host) : nullptr)
        {
            // Every editor with something to play previews it the same way.
            editor->onPreviewNote = [this] (int note, int velocity)
            {
                if (onPreviewNote)
                    onPreviewNote (note, velocity);
            };
            editor->showRecentMedia (host);

            builtInEditor = std::move (editor);
            viewport.setViewedComponent (builtInEditor.get(), false);
            viewport.setScrollBarsShown (true, true);
            addAndMakeVisible (viewport);
        }
        else if (hosted != nullptr)
        {
            shownHosted = hosted;

            if (auto* instance = hosted->getPlugin())
            {
                presetBar = std::make_unique<PresetBar> (hosted);
                externalEditor.reset (instance->createEditorAndMakeActive());
                addAndMakeVisible (presetBar.get());

                if (externalEditor != nullptr)
                    addAndMakeVisible (externalEditor.get());
            }

            if (externalEditor == nullptr)
                showInfo ("This plugin has no editor");
        }
        else
        {
            showInfo ("No instrument on this generator");
        }
    }
    else if (kind == Kind::audio)
    {
        showInfo ("Audio track: its clips are the files placed on the playlist");
    }
    else if (kind == Kind::visualSampler)
    {
        // Never opened for one (see MainComponent::openGeneratorWindow),
        // but an open window follows the selection onto it.
        showInfo (TRANS ("Video track: drag pictures from the browser or Finder onto its row. "
                         "Select a picture clip to set how it looks."));
    }
    else if (kind == Kind::none)
    {
        showInfo ("No generator selected");
    }

    if (externalEditor != nullptr)
        lastEditorSize = externalEditor->getBounds().withZeroOrigin();

    resized();

    if (onPreferredSizeChanged)
        onPreferredSizeChanged();
}

void InstrumentView::refresh (const std::optional<model::Generator>& generator,
              const juce::String& selectedPatternId)
{
    currentGenerator = generator;

    if (builtInEditor != nullptr)
        builtInEditor->refreshFromModel (generator ? &*generator : nullptr, selectedPatternId, host);

    // The histories, which loading anything has just added to.
    const bool emptyInstrument = generator && generator->getSounds().empty();

    if (emptyInstrument)
    {
        if (builtInEditor != nullptr)
            builtInEditor->showRecentMedia (host);

        if (shownKind == Kind::sampler)
            recentSamples.setItems (host.getRecentMedia (MediaKind::sample));
    }

    const bool showRecentSamples = shownKind == Kind::sampler && emptyInstrument;

    if (recentSamples.isVisible() != showRecentSamples)
    {
        recentSamples.setVisible (showRecentSamples);
        resized();
    }
    refreshPadControls();

    if (shownKind == Kind::drumKit && generator)
    {
        // Which pads the pattern being edited plays, so the kit and the
        // piano roll line up without switching tabs.
        std::array<bool, (size_t) drumkit::numPads> used {};

        if (auto pattern = generator->findPattern (selectedPatternId))
            for (const auto& note : pattern->getNotes())
                if (auto pad = drumkit::getPadForNote (note.getPitch()))
                    used[(size_t) *pad] = true;

        // The live sampler knows how long each sound runs and whether it
        // plays through, which is what bounds a pad's light; the model
        // only names the file. Read from the Shared the sync fills for the
        // kit's model id, as it fills it from the model.
        const auto sampler = plugins::LiveShared::find<kernels::sampler::Sampler> (plugins::LiveShared::instrumentKey (generator->getId()));

        for (int pad = 0; pad < drumkit::numPads; ++pad)
        {
            const auto sound = drumkit::findSoundForPad (*generator, pad);
            DrumPadGrid::PadInfo padInfo;
            padInfo.sampleName = sound ? sound->getName() : juce::String();
            padInfo.usedByPattern = used[(size_t) pad];

            // Every sound stops with its note: none plays through.
            if (sound && sampler != nullptr)
                for (const auto& loaded : sampler->summary)
                    if (loaded.minNote == drumkit::getNoteForPad (pad) && loaded.maxNote == drumkit::getNoteForPad (pad))
                    {
                        padInfo.soundSeconds = loaded.seconds
                            / std::pow (2.0, (drumkit::getNoteForPad (pad) - loaded.rootNote) / 12.0);
                        padInfo.oneShot = false;
                        break;
                    }

            pads.setPadState (pad, padInfo);
        }

        pads.repaint();
    }

    if (shownKind == Kind::sampler && generator)
    {
        const auto sounds = generator->getSounds();
        sampleName.setText (sounds.empty() ? "No sample loaded"
                                           : sounds.front().getName(),
                            juce::dontSendNotification);
    }
}

void InstrumentView::resized()
{
    auto area = getLocalBounds();
    info.setBounds (area);

    if (pads.isVisible())
    {
        auto kit = area.reduced (16);
        auto panel = kit.removeFromRight (200);
        padPanelBounds = panel;
        kit.removeFromRight (16);
        pads.setBounds (kit.withHeight (DrumPadGrid::getPreferredHeight()));
        panel = panel.reduced (10);
        auto titleRow = panel.removeFromTop (24);
        samplerHelpButton.setBounds (titleRow.removeFromRight (24));
        padTitle.setBounds (titleRow);
        panel.removeFromTop (8);
        for (int i = 0; i < 3; ++i)
        {
            auto row = panel.removeFromTop (100);
            padLabels[(size_t) i].setBounds (row.removeFromLeft (64));
            padControls[(size_t) i].setBounds (row);
        }
    }

    if (loadSampleButton.isVisible())
    {
        samplerHelpButton.setBounds (area.reduced (8).removeFromTop (24).removeFromRight (24));

        // With the history under it while the sampler is empty, the pair
        // sits higher so both fit.
        const auto recentHeight = recentSamples.isVisible() ? juce::jmin (220, area.getHeight() - 140) : 0;
        auto column = area.withSizeKeepingCentre (juce::jmin (area.getWidth() - 32, 360), 88 + (recentHeight > 0 ? recentHeight + 16 : 0));
        auto centre = column.removeFromTop (88);
        loadSampleButton.setBounds (centre.removeFromTop (28));
        centre.removeFromTop (8);
        sampleName.setBounds (centre.removeFromTop (24));
        dropHint.setBounds (centre);

        if (recentHeight > 0)
        {
            column.removeFromTop (16);
            recentSamples.setBounds (column);
        }
    }

    if (builtInEditor != nullptr)
    {
        viewport.setBounds (area);   // the editor sized itself...

        // ...unless it is one that fills the window it is given.
        builtInEditor->fitTo (area, viewport.getScrollBarThickness());
    }

    if (externalEditor != nullptr || presetBar != nullptr)
    {
        if (presetBar != nullptr)
            presetBar->setBounds (area.removeFromTop (PresetBar::height));

        if (externalEditor != nullptr)
        {
            // The plugin picks its own size; centre it rather than
            // stretching a fixed-layout editor.
            const auto w = juce::jmin (area.getWidth(), externalEditor->getWidth());
            const auto h = juce::jmin (area.getHeight(), externalEditor->getHeight());
            externalEditor->setTopLeftPosition (area.getX() + (area.getWidth() - w) / 2,
                                                area.getY() + (area.getHeight() - h) / 2);
        }
    }
}

InstrumentView::Kind InstrumentView::kindFor (const std::optional<model::Generator>& generator)
{
    if (! generator)
        return Kind::none;

    switch (generator->getFamily())
    {
        case model::GeneratorFamily::audio:   return Kind::audio;
        case model::GeneratorFamily::visual:  return Kind::visualSampler;
        case model::GeneratorFamily::instrument:  break;
    }

    // The two whose surface is the window's own, not their plugin's.
    if (generator->isDrumKit())
        return Kind::drumKit;
    if (generator->isSampler())
        return Kind::sampler;

    return Kind::instrument;
}

void InstrumentView::showInfo (const juce::String& text)
{
    info.setVisible (true);
    info.setText (text, juce::dontSendNotification);
}

void InstrumentView::setSampleDragOver (bool over)
{
    if (sampleDragOver != over)
    {
        sampleDragOver = over;
        repaint();
    }
}

void InstrumentView::clearEditors()
{
    externalEditor.reset();
    presetBar.reset();
    shownHosted.reset();   // after its editor
    viewport.setViewedComponent (nullptr, false);
    removeChildComponent (&viewport);
    builtInEditor.reset();
    shownEditorType = {};
    shownState = {};
    shownKind = Kind::none;
}

void InstrumentView::selectPad (int pad)
{
    selectedPad = pad;
    pads.setSelectedPad (pad);

    refreshPadControls();
}

void InstrumentView::refreshPadControls()
{
    auto sound = currentGenerator && currentGenerator->isDrumKit()
                     ? drumkit::findSoundForPad (*currentGenerator, selectedPad) : std::nullopt;
    padTitle.setText (drumkit::getNoteName (drumkit::getNoteForPad (selectedPad))
                         + juce::String::fromUTF8 (" \xe2\x80\x94 ")
                         + (sound ? sound->getName() : "No sample"), juce::dontSendNotification);
    for (auto& control : padControls)
        control.setEnabled (sound.has_value());
    padControls[0].setValue (sound ? sound->getGainDb() : 0.0, juce::dontSendNotification);
    padControls[1].setValue (sound ? drumkit::getNoteForPad (selectedPad) - sound->getRootNote() : 0.0, juce::dontSendNotification);
    const auto file = sound ? sound->getFile() : juce::File();
    const auto stamp = file.getLastModificationTime();
    if (file != padSourceFile || stamp != padSourceStamp)
    {
        padSourceFile = file;
        padSourceStamp = stamp;
        padFileSeconds = model::readAudioFileLengthSeconds (file);
    }
    // The knob's 100% is the sound's own stretch of the file: all of it
    // for a plain sample, the slice for one taken from a break.
    padSourceSeconds = ! sound ? 0.0
                     : sound->getSpanSeconds() > 0.0 ? sound->getSpanSeconds()
                                                     : juce::jmax (0.0, padFileSeconds - sound->getStartSeconds());
    padControls[2].setEnabled (sound.has_value() && padSourceSeconds > 0.0);
    const auto length = sound ? sound->getLengthSeconds() : 0.0;
    padControls[2].setValue (length > 0.0 && padSourceSeconds > 0.0
                                ? 100.0 * length / padSourceSeconds : 100.0,
                            juce::dontSendNotification);
}

GeneratorWindow::GeneratorWindow (juce::UndoManager& um, EditorHost& host,
                 std::function<void()> onCloseCallback,
                 std::function<bool (const juce::KeyPress&)> keyHandler)
    : juce::DocumentWindow ("Generator",
                            juce::Colour (0xff232327),
                            juce::DocumentWindow::closeButton),
      onClose (std::move (onCloseCallback)),
      onKey (std::move (keyHandler)),
      appSettings (AppSettings::get()),
      instrumentView (host, um),
      rollContent (um)
{
    // The window only reports gestures; the host stays the selection and
    // model-edit authority, and its refresh comes back around through
    // updatePatterns to restock the picker and recolour the pads.
    patternPicker.onPatternPicked = [&host] (const juce::String& patternId) { host.selectPattern (patternId); };
    patternPicker.onNewPattern = [&host] { host.createPattern(); };
    patternPicker.onClonePattern = [&host] { host.clonePattern(); };
    patternPicker.onPatternMenu = [this, &host] (juce::Rectangle<int> screenArea)
    {
        host.showPatternMenu (screenArea, [this] (juce::PopupMenu& menu) { rollContent.addTransposeMenu (menu); });
    };

    splitPreferred = appSettings.getBoolValue (generatorSplitSettingKey, false);
    appSettings.addChangeListener (this);

    rollContent.onPatternRenamed = [this] (const juce::String& name) { updateTitle (name); };
    rollContent.setToolbarLead (&patternPicker, PatternPicker::preferredWidth);

    rollContent.onSeekPatternBeat = [this] (double beat)
    {
        if (onSeekPatternBeat)
            onSeekPatternBeat (beat);
    };

    content.header.onViewChosen = [this] (GeneratorView chosen) { setView (chosen); };

    content.body.setComponents (instrumentView, rollContent);
    content.body.setTopCollapsed (appSettings.getBoolValue (generatorInstCollapsedSettingKey, false));
    content.body.onTopCollapsedChanged = [this] (bool collapsed)
    {
        appSettings.setValue (generatorInstCollapsedSettingKey, collapsed);

        // Closing gives the roll the room and leaves the window be; opening
        // grows the window, if it must, to fit the instrument back in.
        if (! collapsed)
            fitToInstrument();
    };
    instrumentView.onPreferredSizeChanged = [this]
    {
        // A new editor, or a plugin that resized its own: the split shows
        // it at its own height again.
        content.body.resetDivider();
        fitToInstrument();
    };

    // The roll's size. The Inst tab sizes the window to whatever it shows
    // and the roll gets this back when it returns, so each tab is seen at
    // the size it wants rather than the bigger of the two.
    rollContentSize = { 1000, tabsHeight + 554 + PianoRollRuler::preferredHeight
                                             + PianoRollVelocityLane::preferredHeight
                                             + ShortcutHelpBar::preferredHeight };
    content.setSize (rollContentSize.x, rollContentSize.y);

    setContentNonOwned (&content, true);
    useSystemTitleBar (*this);
    setResizable (true, false);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
    toFront (true);

    rollContent.scrollToContent();
    showTab (Tab::pianoRoll);
}

GeneratorWindow::~GeneratorWindow()
{
    appSettings.removeChangeListener (this);
}

void GeneratorWindow::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // Any key at all changes the file; only this one matters here.
    if (appSettings.getBoolValue (generatorSplitSettingKey, false) != splitPreferred)
        applySplitSetting();
}

void GeneratorWindow::applySplitSetting()
{
    splitPreferred = appSettings.getBoolValue (generatorSplitSettingKey, false);

    if (splitPreferred && hasRoll)
        setView (GeneratorView::split);
    else if (! splitPreferred && view == GeneratorView::split)
        setView (GeneratorView::pianoRoll);   // the tab the window opens on
}

void GeneratorWindow::setPlayheadPatternBeat (std::optional<double> beat, bool follow)
{
    rollContent.setPlayheadBeat (beat, follow);
}

void GeneratorWindow::showTab (Tab tab)
{
    if (splitPreferred && hasRoll)
    {
        if (view != GeneratorView::split)
            setView (GeneratorView::split);

        // Both sides are on show already. The keys stay with the roll,
        // as they do while a knob is turned (knobs take no focus).
        if (tab == Tab::pianoRoll)
            rollContent.focusRoll();

        return;
    }

    setView (tab == Tab::pianoRoll ? GeneratorView::pianoRoll : GeneratorView::instrument);
}

void GeneratorWindow::setView (GeneratorView next)
{
    if (! hasRoll)
        next = GeneratorView::instrument;

    // Also when it is the view already: coming back to the size it was
    // left at must not undo the user's resize of it.
    rememberViewSize();

    view = next;
    content.header.setView (next);
    content.header.setVisible (next != GeneratorView::split);
    content.body.setView (next);
    content.resized();

    if (next == GeneratorView::pianoRoll)
    {
        setContentSizeOnScreen (rollContentSize);
        rollContent.focusRoll();
    }
    else if (next == GeneratorView::split)
    {
        setContentSizeOnScreen (splitContentSize.value_or (splitContentSizeWanted()));
        fitToInstrument();
        rollContent.focusRoll();
    }
    else
    {
        fitToInstrument();
    }
}

void GeneratorWindow::rememberViewSize()
{
    // Not a size of our own making on the way to another view.
    if (fitting)
        return;

    const juce::Point<int> size { content.getWidth(), content.getHeight() };

    if (view == GeneratorView::pianoRoll)
        rollContentSize = size;
    else if (view == GeneratorView::split)
        splitContentSize = size;
}

juce::Point<int> GeneratorWindow::splitContentSizeWanted() const
{
    const auto instrument = instrumentView.getPreferredSize().value_or (juce::Point<int> (0, 300));
    const auto width = juce::jmax (minContentWidth, instrument.x, rollContentSize.x);

    // Closed away, the instrument takes no height: the roll gets what its
    // own tab would, with the bar where the tabs were.
    if (content.body.isTopCollapsed())
        return { width, rollContentSize.y - tabsHeight + InstrumentRollSplit::barThickness };

    return { width, headerHeightFor (GeneratorView::split) + instrument.y + InstrumentRollSplit::barThickness + splitRollHeight };
}

void GeneratorWindow::setPreviewNoteCallback (std::function<void (int, int)> callback)
{
    instrumentView.onPreviewNote = callback;
    rollContent.setPreviewNoteCallback (std::move (callback));
}

void GeneratorWindow::setSong (model::Song song)
{
    rollContent.setSong (std::move (song));
}

void GeneratorWindow::updatePatterns (const std::optional<model::Generator>& generator,
                     const juce::String& selectedPatternId)
{
    patternPicker.setFromGenerator (generator, selectedPatternId);
    instrumentView.refresh (generator, selectedPatternId);
    rollContent.setDrumMap (buildDrumMap (generator));
    rollContent.setShowsLyrics (generator && generator->singsLyrics());
    // A singer on an English (ARPAsing) bank reads lyrics as words too, and
    // one on a Korean bank as Hangul.
    const auto bank = generator && generator->isUtau() ? voicebankWithDictionary (generator->getVoicebankFolder()) : nullptr;
    const auto englishBank = bank != nullptr && bank->isArpasing();
    const auto koreanBank = bank != nullptr && bank->isKoreanCvvc();
    rollContent.setLyricReading (generator && (generator->isEnglishVocalModel() || englishBank) ? voice::lyrics::Reading::english
                                 : koreanBank                                  ? voice::lyrics::Reading::korean
                                 : generator && generator->isVocalModel()      ? voice::lyrics::Reading::modelled
                                                                                : voice::lyrics::Reading::voicebank);
    rollContent.setShowsPlayModes (generator && generator->readsPlayModes());
    rollContent.setShowsTechniques (generator && generator->readsTechniques());
    rollContent.setLaneKinds (generator ? lanes::kindsFor (*generator) : std::vector<lanes::Kind> { lanes::Kind::velocity });
    rollContent.setLyricCheck (lyricCheckFor (generator));

    // The phoneme band reads the same voicebank, through the cache below,
    // as it paints: a bank loaded while the window is open shows at once.
    if (generator && generator->isUtau())
        rollContent.setPhonemeBank ([this, singer = *generator]
        {
            return voicebankAt (singer.getVoicebankFolder());
        });
    else
        rollContent.setPhonemeBank (nullptr);

    // Read as the roll paints, so the line follows the Inst tab's knobs.
    if (generator && generator->isUtau())
        rollContent.setSingingVoice ([singer = *generator]() -> std::optional<PianoRollComponent::SingingVoice>
        {
            const auto style = singer.getVoiceStyle();
            return PianoRollComponent::SingingVoice { style.vibrato, style.vibratoRate, style.portamento, style.snap,
                                                         style.overshoot, style.scoop };
        });
    else
        rollContent.setSingingVoice (nullptr);
}

std::shared_ptr<const voice::Voicebank> GeneratorWindow::voicebankWithDictionary (const juce::File& folder)
{
    auto bank = voicebankAt (folder);

    if (bank != nullptr && bank->isArpasing())
        plugins::useEnglishDictionary();

    return bank;
}

std::shared_ptr<const voice::Voicebank> GeneratorWindow::voicebankAt (const juce::File& folder)
{
    if (folder != checkedVoicebankFolder)
    {
        checkedVoicebankFolder = folder;
        juce::String error;
        checkedVoicebank = folder.isDirectory() ? voice::Voicebank::loadShared (folder, error) : nullptr;
    }

    return checkedVoicebank;
}

PianoRollComponent::LyricCheck GeneratorWindow::lyricCheckFor (const std::optional<model::Generator>& generator)
{
    // The modelled singer sings whatever reads as kana or romaji; its
    // English self, whatever reads as words, ARPAbet or "+".
    if (generator && generator->isVocalModel())
        return [english = generator->isEnglishVocalModel()] (const juce::String& lyric, const juce::String&, int)
        {
            // A note with no lyric arrives as the default, which the
            // English singer sings as its own "ah".
            if (english && lyric == model::Note::getDefaultLyric())
                return true;

            const auto text = lyric.trim().toStdString();
            return ! (english ? voice::vocal::parseEnglish (text) : voice::vocal::parseLyrics (text)).empty();
        };

    if (! generator || ! generator->isUtau())
        return {};

    const auto bank = voicebankWithDictionary (generator->getVoicebankFolder());

    // An English bank's words: whatever the dictionary has, or "+".
    if (bank != nullptr && bank->isArpasing())
        return [] (const juce::String& lyric, const juce::String&, int)
        {
            const auto text = lyric == model::Note::getDefaultLyric() ? juce::String() : lyric;
            return voice::arpasing::isExtender (text) || ! voice::arpasing::symbolsOf (text).isEmpty();
        };

    if (bank != nullptr && bank->isKoreanCvvc())
        return [bank] (const juce::String& lyric, const juce::String&, int pitch)
        {
            return voice::korean::sings (*bank, lyric, pitch);
        };

    return [bank] (const juce::String& lyric, const juce::String& previousLyric, int pitch)
    {
        return bank != nullptr && bank->resolve (lyric, previousLyric, pitch) != nullptr;
    };
}

std::map<int, PianoRollComponent::DrumRow>
    GeneratorWindow::buildDrumMap (const std::optional<model::Generator>& generator)
{
    std::map<int, PianoRollComponent::DrumRow> map;

    if (! generator)
        return map;

    if (generator->isDrumSynth())
    {
        // Fixed circuits at fixed notes, all of them always there.
        using Drum = plugins::DrumSynthTarget::Drum;

        for (int i = 0; i < plugins::DrumSynthTarget::numDrums; ++i)
        {
            const auto drum = (Drum) i;
            map[plugins::DrumSynthTarget::getNoteForDrum (drum)] =
                { plugins::DrumSynthTarget::getDrumName (drum), true };
        }
    }
    else if (generator->isAcousticDrums())
    {
        // Every drum at every note it answers to.
        for (const auto& pad : plugins::AcousticDrumsTarget::getPads())
            for (auto note : pad.notes)
                if (note > 0)
                    map[note] = { pad.name, true };
    }
    else if (generator->isBreak())
    {
        // A lane per slice, numbered as the editor numbers them.
        const auto slices = generator->getBreakSlices();

        for (int i = 0; i < (int) slices.size(); ++i)
            map[model::Generator::breakFirstNote + i] = { "Slice " + juce::String (i + 1), true };
    }
    else if (generator->hasPads())
    {
        // Sixteen pads, some of them empty: a lane with no sample in it is
        // still worth naming, because it is where a sample would go.
        for (int pad = 0; pad < drumkit::numPads; ++pad)
        {
            const auto sound = drumkit::findSoundForPad (*generator, pad);
            map[drumkit::getNoteForPad (pad)] =
                { sound ? sound->getName() : juce::String ("Pad " + juce::String (pad + 1)),
                  sound.has_value() };
        }
    }

    return map;
}

void GeneratorWindow::setGenerator (const std::optional<model::Generator>& generator,
                   std::optional<model::Pattern> pattern,
                   const juce::String& title)
{
    instrumentView.setGenerator (generator);
    updatePatterns (generator, pattern ? pattern->getId() : juce::String());

    // The modelled English singer's sounds under the roll, timed with its
    // Speed knob as it stands when the band paints.
    if (generator && generator->isEnglishVocalModel())
        rollContent.setModelledPhonemes ([singer = std::make_shared<plugins::VocalModelTarget> (plugins::PluginRef {
                                              plugins::LiveShared::instrumentKey (generator->getId()),
                                              generator->getInternalState (plugins::VocalModelTarget::xmlTypeName) })]
        {
            PhonemeBand::ModelledVoice voice;
            voice.speed = singer->speed->getCurrentValue();
            return std::optional<PhonemeBand::ModelledVoice> (voice);
        });
    else
        rollContent.setModelledPhonemes (nullptr);

    // No patterns, no piano roll: the Inst tab is the whole window. The
    // split comes back with the next generator that has a roll.
    hasRoll = ! generator || generator->playsPatterns();
    content.header.setRollAvailable (hasRoll);

    if (! hasRoll && view != GeneratorView::instrument)
        setView (GeneratorView::instrument);
    else if (hasRoll && splitPreferred && view != GeneratorView::split)
        setView (GeneratorView::split);

    titlePrefix = {};
    juce::String name;

    if (pattern)
    {
        name = pattern->getName();
        if (name.isNotEmpty() && title.endsWith (name))
            titlePrefix = title.dropLastCharacters (name.length());
    }

    rollContent.setPattern (std::move (pattern));
    updateTitle (name);
}

void GeneratorWindow::closeButtonPressed()
{
    if (onClose)
        onClose();   // owner destroys this window (deferred)
}

bool GeneratorWindow::keyPressed (const juce::KeyPress& key)
{
    if (onKey != nullptr && onKey (key))
        return true;
    return juce::DocumentWindow::keyPressed (key);
}

void GeneratorWindow::updateTitle (const juce::String& patternName)
{
    setName (patternName.isNotEmpty() ? titlePrefix + patternName : "Generator");
}

void GeneratorWindow::fitToInstrument()
{
    const auto wanted = instrumentView.getPreferredSize();
    content.body.setTopMinimumSize (instrumentView.getMinimumSize());
    content.body.setTopNaturalHeight (wanted ? wanted->y : 300);

    if (view == GeneratorView::instrument)
    {
        if (wanted)
            setContentSizeOnScreen ({ juce::jmax (minContentWidth, wanted->x), tabsHeight + wanted->y });
    }
    else if (view == GeneratorView::split)
    {
        // Room for the new instrument, without undoing a window the user
        // has made bigger.
        const auto needed = splitContentSizeWanted();
        setContentSizeOnScreen ({ juce::jmax (content.getWidth(), needed.x),
                                  juce::jmax (content.getHeight(), needed.y) });
    }
}

void GeneratorWindow::setContentSizeOnScreen (juce::Point<int> size)
{
    auto screen = juce::Rectangle<int> (1280, 800);

    if (auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds()))
        screen = display->userBounds.toNearestInt();

    const auto border = getContentComponentBorder();
    const auto width = juce::jmin (size.x, screen.getWidth() - border.getLeftAndRight());
    const auto height = juce::jmin (size.y, screen.getHeight() - border.getTopAndBottom());

    if (width == content.getWidth() && height == content.getHeight())
        return;

    const juce::ScopedValueSetter<bool> svs (fitting, true);
    setContentComponentSize (width, height);
    setBoundsConstrained (getBounds());
}

GeneratorWindow::Content::Content()
{
    addAndMakeVisible (header);
    addAndMakeVisible (body);
}

void GeneratorWindow::Content::resized()
{
    auto area = getLocalBounds();
    header.setBounds (area.removeFromTop (header.isVisible() ? tabsHeight : 0));
    body.setBounds (area);
}

} // namespace carve::app

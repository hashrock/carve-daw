#include "GeneratorWindow.h"
#include "KeyNames.h"

#include "sync/EngineIds.h"
#include "DrumSynthEditor.h"
#include "GabberKickEditor.h"
#include "AcousticDrumsEditor.h"
#include "ElectricBassEditor.h"
#include "PianoEditor.h"
#include "WavetableEditor.h"
#include "WavetablePluginControls.h"
#include "BassModelEditor.h"
#include "DrumModelEditor.h"
#include "SlateEditor.h"
#include "SoundFontEditor.h"
#include "BreakEditor.h"
#include "UtauEditor.h"
#include "VocalModelEditor.h"
#include "plugins/InstrumentData.h"
#include "voice/Arpasing.h"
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
    cloneButton.setTooltip (keynames::forPlatform (TRANS ("Clone this pattern (cmd-D)")));
    menuButton.setTooltip (TRANS ("Rename, delete, copy, MIDI in/out"));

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

    // The built-in editors size themselves -- but for the kick designer,
    // which fills the window it is given, from this size up.
    if (gabberKick != nullptr)
        return juce::Point<int> (GabberKickEditor::defaultWidth, GabberKickEditor::getMinHeight());

    if (builtInEditor != nullptr)
        return juce::Point<int> (builtInEditor->getWidth(), builtInEditor->getHeight());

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

InstrumentView::InstrumentView()
{
    info.setJustificationType (juce::Justification::centred);
    info.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    addAndMakeVisible (info);

    pads.onPadClicked = [this] (int pad)
    {
        selectPad (pad);
        if (onPadClicked)
            onPadClicked (pad, pads.localAreaToGlobal (pads.getPadBounds (pad)));
    };
    pads.onPadTriggered = [this] (int pad)
    {
        selectPad (pad);
        if (onPadTriggered)
            onPadTriggered (pad);
    };
    pads.onFilesDropped = [this] (int startPad, const juce::StringArray& files)
    {
        if (onPadFilesDropped)
            onPadFilesDropped (startPad, files);
    };
    pads.isInterestedInFiles = [this] (const juce::StringArray& files)
    {
        return isInterestedInAudioFiles && isInterestedInAudioFiles (files);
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
        slider.setColour (juce::Slider::rotarySliderFillColourId, juce::Colour (0xffe0a24f));
        slider.setDoubleClickReturnValue (true, i == 2 ? 100.0 : 0.0);
        slider.setRange (i == 0 ? -48.0 : i == 1 ? -24.0 : 1.0,
                         i == 0 ? 48.0 : i == 1 ? 24.0 : 100.0,
                         i == 0 ? 0.1 : i == 1 ? 1.0 : 0.1);
        slider.setTextValueSuffix (units[i]);
        slider.onValueChange = [this, i]
        {
            if (onPadParameterChanged)
            {
                const auto value = padControls[(size_t) i].getValue();
                // Keep the document's seconds representation; zero means
                // the whole source, including when that source is replaced.
                onPadParameterChanged (selectedPad, i,
                    i == 2 ? (value >= 100.0 ? 0.0 : padSourceSeconds * value / 100.0) : value);
            }
        };
        addChildComponent (slider);
        addChildComponent (padLabels[(size_t) i]);
    }
    padControls[2].setTooltip (TRANS ("Percentage of the sample to play. 100% plays all of it (the whole slice, for one sent from the Break Slicer). Double-click to reset."));
    addChildComponent (padTitle);


    loadSampleButton.onClick = [this]
    {
        if (onLoadSample)
            onLoadSample();
    };
    addChildComponent (loadSampleButton);

    sampleName.setJustificationType (juce::Justification::centred);
    sampleName.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
    addChildComponent (sampleName);

    recentSamples.onChosen = [this] (const juce::File& file)
    {
        if (onRecentMediaChosen)
            onRecentMediaChosen (MediaKind::sample, file);
    };
    addChildComponent (recentSamples);

    dropHint.setText (TRANS ("or drop an audio file here"), juce::dontSendNotification);
    dropHint.setJustificationType (juce::Justification::centred);
    dropHint.setColour (juce::Label::textColourId, juce::Colour (0xff5e5e68));
    addChildComponent (dropHint);
}

bool InstrumentView::isInterestedInFileDrag (const juce::StringArray& files)
{
    return shownKind == Kind::sampler && isInterestedInAudioFiles && isInterestedInAudioFiles (files);
}

void InstrumentView::filesDropped (const juce::StringArray& files, int, int)
{
    setSampleDragOver (false);

    if (onSampleFilesDropped)
        onSampleFilesDropped (files);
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

void InstrumentView::setGenerator (const std::optional<model::Generator>& generator, te::Plugin* instrument)
{
    const auto kind = kindFor (generator);

    // The editor components hold pointers into the plugin, so tearing them
    // down before pointing anywhere else is not optional. A visual sampler
    // has no plugin to tell one from another by, so its id does.
    const auto generatorId = generator ? generator->getId() : juce::String();

    if (kind == shownKind && instrument == shownInstrument
         && (kind != Kind::visualSampler || generatorId == shownGeneratorId))
        return;

    clearEditors();
    shownKind = kind;
    shownInstrument = instrument;
    shownGeneratorId = generatorId;

    // A drum kit's pads light from the note monitor on its track (see
    // NoteMonitorPlugin.h). Anything else has no pads to light.
    const bool hasPads = kind == Kind::drumKit;
    auto kitTrack = kind == Kind::drumKit && instrument != nullptr
                        ? dynamic_cast<te::AudioTrack*> (instrument->getOwnerTrack())
                        : nullptr;

    pads.setActivitySource (kitTrack != nullptr ? sync::findNoteMonitorPlugin (*kitTrack) : nullptr);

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
    info.setVisible (false);
    repaint();

    if (kind == Kind::instrument)
    {
        if (auto editor = createBuiltInEditor (instrument, generator))
        {
            builtInEditor = std::move (editor);
            viewport.setViewedComponent (builtInEditor.get(), false);
            viewport.setScrollBarsShown (true, true);
            addAndMakeVisible (viewport);
        }
        else if (auto external = dynamic_cast<te::ExternalPlugin*> (instrument))
        {
            if (auto instance = external->getAudioPluginInstance())
            {
                presetBar = std::make_unique<PresetBar> (*external);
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

    if (breakEditor != nullptr && generator)
        breakEditor->setModel (generator->getBreakSlices(), generator->getBreakBars(),
                               generator->isBreakRepitched(), getBeatsPerBar ? getBeatsPerBar() : 4.0);

    if (utau != nullptr)
    {
        utau->setPattern (generator ? generator->findPattern (selectedPatternId) : std::nullopt);

        if (generator)
            utau->setVoiceStyle (generator->getVoiceStyle());
    }

    // The histories, which loading anything has just added to.
    const bool emptyInstrument = generator && generator->getSounds().empty();

    if (getRecentMedia && emptyInstrument)
    {
        if (utau != nullptr)
            utau->setRecentItems (getRecentMedia (MediaKind::voicebank));

        if (soundFont != nullptr)
            soundFont->setRecentItems (getRecentMedia (MediaKind::soundFont));

        if (breakEditor != nullptr)
            breakEditor->setRecentItems (getRecentMedia (MediaKind::breakLoop));

        if (shownKind == Kind::sampler)
            recentSamples.setItems (getRecentMedia (MediaKind::sample));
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
        // only names the file. Matched by name, the way the sync fills
        // the sampler from the model.
        const auto sampler = dynamic_cast<te::SamplerPlugin*> (shownInstrument);

        for (int pad = 0; pad < drumkit::numPads; ++pad)
        {
            const auto sound = drumkit::findSoundForPad (*generator, pad);
            DrumPadGrid::PadInfo padInfo;
            padInfo.sampleName = sound ? sound->getName() : juce::String();
            padInfo.usedByPattern = used[(size_t) pad];

            if (sound && sampler != nullptr)
                for (int i = 0; i < sampler->getNumSounds(); ++i)
                    if (sampler->getMinKey (i) == drumkit::getNoteForPad (pad)
                         && sampler->getMaxKey (i) == drumkit::getNoteForPad (pad))
                    {
                        padInfo.soundSeconds = sampler->getSoundLength (i)
                            / std::pow (2.0, (drumkit::getNoteForPad (pad) - sampler->getKeyNote (i)) / 12.0);
                        padInfo.oneShot = sampler->isSoundOpenEnded (i);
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
        padTitle.setBounds (panel.removeFromTop (24));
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
        viewport.setBounds (area);   // the editor sized itself

    // ...except this one, which fills the window it is given.
    if (gabberKick != nullptr)
    {
        const auto minWidth = GabberKickEditor::minWidth, minHeight = GabberKickEditor::getMinHeight();
        const auto bar = viewport.getScrollBarThickness();

        gabberKick->setSize (juce::jmax (minWidth, area.getWidth() - (area.getHeight() < minHeight ? bar : 0)),
                             juce::jmax (minHeight, area.getHeight() - (area.getWidth() < minWidth ? bar : 0)));
    }

    // ...and the singer's, down to its knobs.
    if (utau != nullptr)
    {
        const auto bar = viewport.getScrollBarThickness();
        const auto width = juce::jmax (utau->getMinWidth(), area.getWidth());
        auto minHeight = utau->getMinHeightFor (width);

        // A scroll bar along the bottom takes from the height, one down
        // the side from the width (which may then stack the sections).
        const auto across = width > area.getWidth();
        auto fitWidth = width;

        if (minHeight > area.getHeight() - (across ? bar : 0))
        {
            fitWidth = juce::jmax (utau->getMinWidth(), area.getWidth() - bar);
            minHeight = utau->getMinHeightFor (fitWidth);
        }

        utau->setSize (fitWidth, juce::jmax (minHeight, area.getHeight() - (fitWidth > area.getWidth() ? bar : 0)));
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

std::unique_ptr<juce::Component> InstrumentView::createBuiltInEditor (te::Plugin* instrument,
                                                      const std::optional<model::Generator>& generator)
{
    // Every editor with something to play previews it the same way.
    auto previewing = [this] (auto editor) -> std::unique_ptr<juce::Component>
    {
        editor->onPreviewNote = [this] (int note, int velocity)
        {
            if (onPreviewNote)
                onPreviewNote (note, velocity);
        };
        return editor;
    };

    if (auto p = dynamic_cast<te::FourOscPlugin*> (instrument))         return std::make_unique<SlateEditor> (*p);
    if (auto p = dynamic_cast<plugins::VocalModelPlugin*> (instrument)) return std::make_unique<VocalModelEditor> (*p);
    if (auto p = dynamic_cast<plugins::DrumSynthPlugin*> (instrument))     return previewing (std::make_unique<DrumSynthEditor> (*p));
    if (auto p = dynamic_cast<plugins::AcousticDrumsPlugin*> (instrument)) return previewing (std::make_unique<AcousticDrumsEditor> (*p));
    if (auto p = dynamic_cast<plugins::ElectricBassPlugin*> (instrument))  return previewing (std::make_unique<ElectricBassEditor> (*p));
    if (auto p = dynamic_cast<plugins::WavetablePlugin*> (instrument))     return previewing (std::make_unique<WavetableEditor> (std::make_unique<WavetablePluginControls> (*p)));
    if (auto p = dynamic_cast<plugins::PianoPlugin*> (instrument))         return previewing (std::make_unique<PianoEditor> (*p));
    if (auto p = dynamic_cast<plugins::BassModelPlugin*> (instrument))     return previewing (std::make_unique<BassModelEditor> (*p));
    if (auto p = dynamic_cast<plugins::DrumModelPlugin*> (instrument))     return previewing (std::make_unique<DrumModelEditor> (*p));

    // The four the window goes on talking to after building them.
    if (auto kick = dynamic_cast<plugins::GabberKickPlugin*> (instrument))
    {
        auto editor = std::make_unique<GabberKickEditor> (*kick);
        gabberKick = editor.get();
        return previewing (std::move (editor));
    }

    if (auto player = dynamic_cast<plugins::SoundFontPlugin*> (instrument))
    {
        auto editor = std::make_unique<SoundFontEditor> (*player);
        editor->onLoadSoundFont = [this] { if (onLoadSoundFont) onLoadSoundFont(); };
        editor->onSoundFontDropped = [this] (const juce::File& file)
        {
            if (onSoundFontDropped)
                onSoundFontDropped (file);
        };
        editor->onPresetChosen = [this] (int bank, int program)
        {
            if (onSoundFontPresetChosen)
                onSoundFontPresetChosen (bank, program);
        };
        editor->onRecentChosen = [this] (const juce::File& file)
        {
            if (onRecentMediaChosen)
                onRecentMediaChosen (MediaKind::soundFont, file);
        };

        if (getRecentMedia)
            editor->setRecentItems (getRecentMedia (MediaKind::soundFont));

        soundFont = editor.get();
        return previewing (std::move (editor));
    }

    if (auto slicer = dynamic_cast<plugins::BreakPlugin*> (instrument))
    {
        auto editor = std::make_unique<BreakEditor> (*slicer);
        editor->onLoadBreak = [this] { if (onLoadBreak) onLoadBreak(); };
        editor->onBreakDropped = [this] (const juce::File& file) { if (onBreakDropped) onBreakDropped (file); };
        editor->isInterestedInAudioFiles = [this] (const juce::StringArray& files)
        {
            return isInterestedInAudioFiles && isInterestedInAudioFiles (files);
        };
        editor->onRecentChosen = [this] (const juce::File& file)
        {
            if (onRecentMediaChosen)
                onRecentMediaChosen (MediaKind::breakLoop, file);
        };
        editor->onCutsReplaced = [this] (const std::vector<double>& cuts)
        {
            if (onBreakCutsReplaced)
                onBreakCutsReplaced (cuts);
        };
        editor->onCutMoved = [this] (int index, double seconds)
        {
            if (onBreakCutMoved)
                onBreakCutMoved (index, seconds);
        };
        editor->onCutAdded = [this] (double seconds) { if (onBreakCutAdded) onBreakCutAdded (seconds); };
        editor->onCutRemoved = [this] (int index) { if (onBreakCutRemoved) onBreakCutRemoved (index); };
        editor->onBarsChanged = [this] (int bars) { if (onBreakBarsChanged) onBreakBarsChanged (bars); };
        editor->onRepitchChanged = [this] (bool on) { if (onBreakRepitchChanged) onBreakRepitchChanged (on); };
        editor->getDrumKits = [this]
        {
            return getDrumKits ? getDrumKits() : std::vector<std::pair<juce::String, juce::String>>();
        };
        editor->onSendSlicesToKit = [this] (const std::vector<int>& chosen, const juce::String& kitId)
        {
            if (onSendBreakSlicesToKit)
                onSendBreakSlicesToKit (chosen, kitId);
        };

        if (getRecentMedia)
            editor->setRecentItems (getRecentMedia (MediaKind::breakLoop));

        if (generator)
            editor->setModel (generator->getBreakSlices(), generator->getBreakBars(),
                              generator->isBreakRepitched(), getBeatsPerBar ? getBeatsPerBar() : 4.0);

        breakEditor = editor.get();
        return previewing (std::move (editor));
    }

    if (auto singer = dynamic_cast<plugins::UtauPlugin*> (instrument))
    {
        auto editor = std::make_unique<UtauEditor> (*singer);
        editor->onLoadVoicebank = [this] { if (onLoadVoicebank) onLoadVoicebank(); };
        editor->onOpenSoundLibrary = [this] { if (onOpenSoundLibrary) onOpenSoundLibrary(); };
        editor->getSingers = [this]
        {
            return getRecentMedia ? getRecentMedia (MediaKind::voicebank)
                                  : std::vector<RecentMediaList::Item>();
        };
        editor->onVoicebankDropped = [this] (const juce::File& folder)
        {
            if (onVoicebankDropped)
                onVoicebankDropped (folder);
        };
        editor->onVoiceStyleChanged = [this] (const juce::Identifier& id, double value)
        {
            if (onVoiceStyleChanged)
                onVoiceStyleChanged (id, value);
        };
        editor->onRecentChosen = [this] (const juce::File& folder)
        {
            if (onRecentMediaChosen)
                onRecentMediaChosen (MediaKind::voicebank, folder);
        };

        if (getRecentMedia)
            editor->setRecentItems (getRecentMedia (MediaKind::voicebank));

        if (generator)
            editor->setVoiceStyle (generator->getVoiceStyle());

        utau = editor.get();
        return editor;
    }

    return nullptr;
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
    viewport.setViewedComponent (nullptr, false);
    removeChildComponent (&viewport);
    gabberKick = nullptr;
    soundFont = nullptr;
    breakEditor = nullptr;
    utau = nullptr;
    builtInEditor.reset();
    shownInstrument = nullptr;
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

GeneratorWindow::GeneratorWindow (te::Engine& engine, juce::UndoManager& um,
                 std::function<void()> onCloseCallback,
                 std::function<bool (const juce::KeyPress&)> keyHandler)
    : juce::DocumentWindow ("Generator",
                            juce::Colour (0xff232327),
                            juce::DocumentWindow::closeButton),
      onClose (std::move (onCloseCallback)),
      onKey (std::move (keyHandler)),
      appSettings (engine.getPropertyStorage().getPropertiesFile()),
      rollContent (engine, um)
{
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

void GeneratorWindow::setPlayheadPatternBeat (std::optional<double> beat)
{
    rollContent.setPlayheadBeat (beat);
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
    // A singer on an English (ARPAsing) bank reads lyrics as words too.
    const auto englishBank = generator && generator->isUtau()
                             && voicebankWithDictionary (generator->getVoicebankFolder()) != nullptr
                             && voicebankAt (generator->getVoicebankFolder())->isArpasing();
    rollContent.setLyricReading (generator && (generator->isEnglishVocalModel() || englishBank) ? voice::lyrics::Reading::english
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
        using Drum = plugins::DrumSynthPlugin::Drum;

        for (int i = 0; i < plugins::DrumSynthPlugin::numDrums; ++i)
        {
            const auto drum = (Drum) i;
            map[plugins::DrumSynthPlugin::getNoteForDrum (drum)] =
                { plugins::DrumSynthPlugin::getDrumName (drum), true };
        }
    }
    else if (generator->isAcousticDrums())
    {
        // Every drum at every note it answers to.
        for (const auto& pad : plugins::AcousticDrumsPlugin::getPads())
            for (auto note : pad.notes)
                if (note > 0)
                    map[note] = { pad.name, true };
    }
    else if (generator->isDrumModel())
    {
        for (const auto& n : plugins::DrumModelPlugin::getNotes())
            map[n.note] = { plugins::drummodel::pieceName (n.piece), true };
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
                   te::Plugin* instrument,
                   std::optional<model::Pattern> pattern,
                   const juce::String& title)
{
    instrumentView.setGenerator (generator, instrument);
    updatePatterns (generator, pattern ? pattern->getId() : juce::String());

    // The modelled English singer's sounds under the roll, timed with its
    // Speed knob as it stands when the band paints.
    if (generator && generator->isEnglishVocalModel())
        rollContent.setModelledPhonemes ([plugin = te::Plugin::Ptr (instrument)]
        {
            PhonemeBand::ModelledVoice voice;

            if (auto* singer = dynamic_cast<plugins::VocalModelPlugin*> (plugin.get()))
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

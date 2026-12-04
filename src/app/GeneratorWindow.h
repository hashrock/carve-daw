#pragma once

#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "DrumPadGrid.h"
#include "VisualPadPanel.h"
#include "visual/MediaCache.h"
#include "sync/EngineIds.h"
#include "DrumSynthEditor.h"
#include "GabberKickEditor.h"
#include "AcousticDrumsEditor.h"
#include "ElectricBassEditor.h"
#include "PianoEditor.h"
#include "WavetableEditor.h"
#include "BassModelEditor.h"
#include "DrumModelEditor.h"
#include "SlateEditor.h"
#include "SoundFontEditor.h"
#include "BreakEditor.h"
#include "UtauEditor.h"
#include "VocalModelEditor.h"
#include "IconButton.h"
#include "PianoRollWindow.h"
#include "PresetManager.h"
#include "model/SongModel.h"
#include "TouchUi.h"
#include "plugins/InstrumentData.h"
#include "voice/Arpasing.h"
#include "voice/VocalScore.h"

namespace carve::app
{

// The pattern picker: which of the generator's patterns is being edited, and
// the gestures that make more of them.
//
// Patterns are named things now rather than cells of a fixed A1..D9 grid, so
// the list is as long as the user has made it and every entry says what it is.
// What the grid was actually good for -- reaching another pattern, or a copy
// of this one, without stopping to think -- is kept by the two buttons: New
// and Clone both name their result themselves and select it on the spot, so
// neither ever opens a dialog.
class PatternPicker : public juce::Component
{
public:
    PatternPicker()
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

        newButton.setTooltip ("New pattern");
        cloneButton.setTooltip ("Clone this pattern (cmd-D)");
        menuButton.setTooltip ("Rename, delete, copy, MIDI in/out");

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

    std::function<void (const juce::String& patternId)> onPatternPicked;
    std::function<void()> onNewPattern;
    std::function<void()> onClonePattern;
    std::function<void (juce::Rectangle<int> screenArea)> onPatternMenu;   // screen coords

    static constexpr int preferredHeight = 26;

    void setFromGenerator (const std::optional<model::Generator>& generator,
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

    // It sits at the head of the piano roll's toolbar, at this width.
    static constexpr int preferredWidth = 190 + 4 + 3 * 26;

    void resized() override
    {
        auto area = getLocalBounds();

        // The buttons keep their width and the list takes the rest, so Clone
        // never moves out from under the pointer.
        menuButton.setBounds (area.removeFromRight (26));
        cloneButton.setBounds (area.removeFromRight (26));
        newButton.setBounds (area.removeFromRight (26));
        area.removeFromRight (4);
        patterns.setBounds (area);
    }

private:
    juce::ComboBox patterns;
    IconButton newButton { "", Icon::plus }, cloneButton { "", Icon::clone },
               menuButton { "", Icon::menu };
    juce::StringArray patternIds;   // parallel to the combo's items

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PatternPicker)
};

//==============================================================================
// The Inst tab's content: whichever editing surface the generator offers.
// A 4OSC gets our editor, an external plugin its own hosted inline, a drum
// kit its 16 pads, a plain sampler its Load Sample chooser; an audio row just
// says what it is. The model edits behind the pads and the sample button live
// in GeneratorController -- this view only reports gestures and shows state.
//
// A plain sampler's whole surface takes a file drop, the way a pad does: the
// Load Sample button is the same gesture with a chooser in it, and a browser
// drag that has to find a button is a drag that misses.
class InstrumentView : public juce::Component,
                       public juce::FileDragAndDropTarget
{
public:
    // Pad gestures, forwarded from the grid with the pad's screen area so the
    // controller can hang its replace/clear menu off the pad itself.
    std::function<void (int pad, juce::Rectangle<int> screenArea)> onPadClicked;
    std::function<void (int pad)> onPadTriggered;
    std::function<void (int startPad, const juce::StringArray&)> onPadFilesDropped;
    std::function<bool (const juce::StringArray&)> isInterestedInAudioFiles;
    std::function<void()> onLoadSample;
    std::function<void (int pad, int parameter, double value)> onPadParameterChanged;

    // A visual sampler's pad settings, as a function to run on the pad's
    // model inside an undo transaction (see VisualPadPanel).
    std::function<void (int pad, VisualPadPanel::Edit, bool newTransaction)> onVisualPadEdited;

    // The notes of a visual sampler on screen at the playhead: what lights
    // its pads, since it has no track for a note monitor to sit on.
    std::function<std::vector<int> (const juce::String& generatorId)> getShownVisualNotes;

    // Files dropped on a plain sampler: the first readable one replaces its
    // sample.
    std::function<void (const juce::StringArray&)> onSampleFilesDropped;

    // The drum synth's pads audition through this, the same route as the
    // piano roll's previews.
    std::function<void (int note, int velocity)> onPreviewNote;

    // The SF2 player's gestures: its Load button, an .sf2 dropped on it, and
    // a preset picked from its list.
    std::function<void()> onLoadSoundFont;
    std::function<void (const juce::File&)> onSoundFontDropped;
    std::function<void (int bank, int program)> onSoundFontPresetChosen;

    // The singer's: its Load button and a voicebank folder dropped on it.
    std::function<void()> onLoadVoicebank;
    std::function<void()> onOpenSoundLibrary;   // the singer's "Get More Singers..."
    std::function<void (const juce::File&)> onVoicebankDropped;
    std::function<void (const juce::Identifier&, double)> onVoiceStyleChanged;

    // The break slicer's: its loop, and every edit of its cuts and tempo.
    std::function<void()> onLoadBreak;
    std::function<void (const juce::File&)> onBreakDropped;
    std::function<void (const std::vector<double>&)> onBreakCutsReplaced;
    std::function<void (int index, double seconds)> onBreakCutMoved;
    std::function<void (double seconds)> onBreakCutAdded;
    std::function<void (int index)> onBreakCutRemoved;
    std::function<void (int bars)> onBreakBarsChanged;
    std::function<void (bool)> onBreakRepitchChanged;
    std::function<std::vector<std::pair<juce::String, juce::String>>()> getDrumKits;
    std::function<void (const std::vector<int>& slices, const juce::String& kitId)> onSendBreakSlicesToKit;

    // The song's bar length, which the slicer turns its bars into a tempo
    // with. The view has no song of its own to ask.
    std::function<double()> getBeatsPerBar;

    // The history an empty instrument offers (see RecentMediaList), and a
    // click on one of its entries.
    std::function<std::vector<RecentMediaList::Item> (MediaKind)> getRecentMedia;
    std::function<void (MediaKind, const juce::File&)> onRecentMediaChosen;

    // Fired when what the view would like to be has changed: a new editor was
    // put up, or a plugin's own UI changed its size. The window fits itself
    // around it (see GeneratorWindow::fitToInstrument).
    std::function<void()> onPreferredSizeChanged;

    // What the view wants to be, when it is showing something with a size of
    // its own: a plugin's editor plus the preset bar, or one of the built-in
    // editors at its natural size. Nothing for the pads and the sampler, which
    // take whatever they are given.
    std::optional<juce::Point<int>> getPreferredSize() const
    {
        if (externalEditor != nullptr)
            return juce::Point<int> (externalEditor->getWidth(),
                                     externalEditor->getHeight() + (presetBar != nullptr ? PresetBar::height : 0));

        if (shownKind == Kind::drumKit)
            return juce::Point<int> (640, 384);

        if (shownKind == Kind::visualSampler)
            return juce::Point<int> (720, juce::jmax (384, VisualPadPanel::getPreferredHeight() + 32));

        // The built-in editors size themselves -- but for the kick designer,
        // which fills the window it is given, from this size up.
        if (gabberKick != nullptr)
            return juce::Point<int> (GabberKickEditor::defaultWidth, GabberKickEditor::getMinHeight());

        if (builtInEditor != nullptr)
            return juce::Point<int> (builtInEditor->getWidth(), builtInEditor->getHeight());

        return std::nullopt;
    }

    // A plugin can resize its own editor (a collapsible panel, a zoom menu);
    // this is where that arrives. Only a change of *size* counts -- resized()
    // below moves the editor to centre it, and that must not come back round
    // as a request to fit the window again.
    void childBoundsChanged (juce::Component* child) override
    {
        if (child != nullptr && child == externalEditor.get()
             && child->getBounds().withZeroOrigin() != lastEditorSize)
        {
            lastEditorSize = child->getBounds().withZeroOrigin();

            if (onPreferredSizeChanged)
                onPreferredSizeChanged();
        }
    }

    InstrumentView()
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
        padControls[2].setTooltip ("Percentage of the sample to play. 100% plays all of it (the whole slice, for one sent from the Break Slicer). Double-click to reset.");
        addChildComponent (padTitle);

        visualPanel.onEdit = [this] (VisualPadPanel::Edit edit, bool newTransaction)
        {
            if (onVisualPadEdited)
                onVisualPadEdited (selectedPad, std::move (edit), newTransaction);
        };
        addChildComponent (visualPanel);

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

        dropHint.setText ("or drop an audio file here", juce::dontSendNotification);
        dropHint.setJustificationType (juce::Justification::centred);
        dropHint.setColour (juce::Label::textColourId, juce::Colour (0xff5e5e68));
        addChildComponent (dropHint);
    }

    // Only a plain sampler takes a drop on the view itself; a drum kit's
    // drops belong to its pads, which are a target of their own.
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        return shownKind == Kind::sampler && isInterestedInAudioFiles && isInterestedInAudioFiles (files);
    }

    void fileDragEnter (const juce::StringArray&, int, int) override  { setSampleDragOver (true); }
    void fileDragExit (const juce::StringArray&) override             { setSampleDragOver (false); }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        setSampleDragOver (false);

        if (onSampleFilesDropped)
            onSampleFilesDropped (files);
    }

    void paint (juce::Graphics& g) override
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

    ~InstrumentView() override
    {
        clearEditors();
    }

    // The static half of a retarget: which surface to show. The dynamic half
    // (pad states, the sampler's sound name) is refresh(), called on every
    // model change as well.
    void setGenerator (const std::optional<model::Generator>& generator, te::Plugin* instrument)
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
        // NoteMonitorPlugin.h); a visual sampler's, which has no track, from
        // the model at the playhead. Anything else has no pads to light.
        const bool hasPads = kind == Kind::drumKit || kind == Kind::visualSampler;
        auto kitTrack = kind == Kind::drumKit && instrument != nullptr
                            ? dynamic_cast<te::AudioTrack*> (instrument->getOwnerTrack())
                            : nullptr;

        if (kind == Kind::visualSampler && generator)
            pads.setActivitySource ([this, id = generator->getId()]
            {
                return getShownVisualNotes ? getShownVisualNotes (id) : std::vector<int>();
            });
        else
            pads.setActivitySource (kitTrack != nullptr ? sync::findNoteMonitorPlugin (*kitTrack) : nullptr);

        // A visual sampler opens on the pad the playlist paints with.
        if (kind == Kind::visualSampler && generator)
            if (const auto note = model::getCurrentPadNote (*generator))
                if (const auto pad = drumkit::getPadForNote (*note))
                {
                    selectedPad = *pad;
                    pads.setSelectedPad (*pad);
                }

        pads.setVisible (hasPads);
        visualPanel.setVisible (kind == Kind::visualSampler);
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

    // Pad states and the sampler's sound name, pushed on every model refresh
    // so a drop or an undo shows up while the window is open.
    void refresh (const std::optional<model::Generator>& generator,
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

        if (shownKind == Kind::visualSampler && generator)
            refreshVisualPads (*generator, selectedPatternId);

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

    void resized() override
    {
        auto area = getLocalBounds();
        info.setBounds (area);

        if (visualPanel.isVisible())
        {
            auto kit = area.reduced (16);
            visualPanel.setBounds (kit.removeFromRight (VisualPadPanel::preferredWidth)
                                       .withHeight (juce::jmin (kit.getHeight(), VisualPadPanel::getPreferredHeight())));
            kit.removeFromRight (16);
            pads.setBounds (kit.withHeight (DrumPadGrid::getPreferredHeight()));
        }
        else if (pads.isVisible())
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

private:
    // A drum kit's instrument is a sampler plugin too, so the view is picked
    // from the generator's type, never from the plugin's.
    enum class Kind { none, instrument, sampler, drumKit, visualSampler, audio };

    static Kind kindFor (const std::optional<model::Generator>& generator)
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

    // The editor for a built-in instrument, wired to the window, or null for
    // an instrument with none of its own (a hosted plugin, or nothing yet).
    // Picked by the plugin rather than by the generator's type because the
    // editor is built on the plugin; which plugin a type gets is the engine's
    // table (sync/EngineIds.h).
    std::unique_ptr<juce::Component> createBuiltInEditor (te::Plugin* instrument,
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
        if (auto p = dynamic_cast<plugins::WavetablePlugin*> (instrument))     return previewing (std::make_unique<WavetableEditor> (*p));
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

    void showInfo (const juce::String& text)
    {
        info.setVisible (true);
        info.setText (text, juce::dontSendNotification);
    }

    void setSampleDragOver (bool over)
    {
        if (sampleDragOver != over)
        {
            sampleDragOver = over;
            repaint();
        }
    }

    void clearEditors()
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

    void selectPad (int pad)
    {
        selectedPad = pad;
        pads.setSelectedPad (pad);

        // What the playlist paints a visual sampler's row with.
        if (shownKind == Kind::visualSampler && currentGenerator)
            model::setCurrentPadNote (*currentGenerator, drumkit::getNoteForPad (pad));

        refreshPadControls();

        if (shownKind == Kind::visualSampler && currentGenerator)
            refreshVisualPanel (*currentGenerator);
    }

    // A visual sampler's pads: names, thumbnails and which the pattern plays,
    // as a drum kit's are filled, then the panel for the selected one. The
    // pads light from the note monitor alone -- with no sound to run out,
    // a pad is lit for as long as its note is held.
    void refreshVisualPads (const model::Generator& generator, const juce::String& selectedPatternId)
    {
        std::array<bool, (size_t) drumkit::numPads> used {};

        if (auto pattern = generator.findPattern (selectedPatternId))
            for (const auto& note : pattern->getNotes())
                if (auto pad = drumkit::getPadForNote (note.getPitch()))
                    used[(size_t) *pad] = true;

        auto& cache = visual::getSharedMediaCache();

        for (int pad = 0; pad < drumkit::numPads; ++pad)
        {
            const auto sound = drumkit::findSoundForPad (generator, pad);
            DrumPadGrid::PadInfo padInfo;
            padInfo.sampleName = sound ? sound->getName() : juce::String();
            padInfo.usedByPattern = used[(size_t) pad];

            if (sound)
                padInfo.thumbnail = visual::getThumbnail (cache, sound->getFile());

            pads.setPadState (pad, padInfo);
        }

        pads.repaint();
        refreshVisualPanel (generator);
    }

    void refreshVisualPanel (const model::Generator& generator)
    {
        const auto sound = drumkit::findSoundForPad (generator, selectedPad);
        const auto heading = drumkit::getNoteName (drumkit::getNoteForPad (selectedPad))
                                + juce::String::fromUTF8 (" \xe2\x80\x94 ")
                                + (sound ? sound->getName() : TRANS ("No image"));
        visualPanel.setPad (sound ? std::optional<model::VisualPad> (model::VisualPad (sound->state)) : std::nullopt,
                            heading);
    }

    void refreshPadControls()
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

    juce::Rectangle<int> padPanelBounds;
    juce::File padSourceFile;
    juce::Time padSourceStamp;
    double padFileSeconds = 0.0;
    double padSourceSeconds = 0.0;
    int selectedPad = 0;
    std::optional<model::Generator> currentGenerator;
    juce::Label padTitle;
    std::array<juce::Label, 3> padLabels;
    std::array<juce::Slider, 3> padControls;
    Kind shownKind = Kind::none;
    te::Plugin* shownInstrument = nullptr;
    juce::String shownGeneratorId;
    juce::Rectangle<int> lastEditorSize;
    juce::Label info;
    DrumPadGrid pads;
    VisualPadPanel visualPanel { visual::getSharedMediaCache() };
    juce::TextButton loadSampleButton { "Load Sample..." };
    RecentMediaList recentSamples;
    juce::Label sampleName, dropHint;
    bool sampleDragOver = false;
    BarScrolledViewport viewport;
    // The built-in instrument's editor, whichever it is (createBuiltInEditor).
    // The four below point into it, for the editors the window goes on
    // talking to: null unless that is the one on show.
    std::unique_ptr<juce::Component> builtInEditor;
    GabberKickEditor* gabberKick = nullptr;
    SoundFontEditor* soundFont = nullptr;
    BreakEditor* breakEditor = nullptr;
    UtauEditor* utau = nullptr;
    std::unique_ptr<PresetBar> presetBar;
    std::unique_ptr<juce::AudioProcessorEditor> externalEditor;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InstrumentView)
};

//==============================================================================
// One window per selected generator, Orion-style: a header with an
// Inst / Pianoroll tab pair and the pattern picker, over whichever view the
// tab picks. Replaces the separate pattern-editor and instrument windows.
class GeneratorWindow : public juce::DocumentWindow
{
public:
    enum class Tab { instrument, pianoRoll };

    // The engine is only passed through: the roll keeps its view settings in
    // the engine's prefs folder, beside the rest of the app's.
    GeneratorWindow (te::Engine& engine, juce::UndoManager& um,
                     std::function<void()> onCloseCallback,
                     std::function<bool (const juce::KeyPress&)> keyHandler)
        : juce::DocumentWindow ("Generator",
                                juce::Colour (0xff232327),
                                juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback)),
          onKey (std::move (keyHandler)),
          rollContent (engine, um)
    {
        rollContent.onPatternRenamed = [this] (const juce::String& name) { updateTitle (name); };
        rollContent.setToolbarLead (&patternPicker, PatternPicker::preferredWidth);

        rollContent.onSeekPatternBeat = [this] (double beat)
        {
            if (onSeekPatternBeat)
                onSeekPatternBeat (beat);
        };

        content.header.instTab.onClick = [this] { showTab (Tab::instrument); };
        content.header.rollTab.onClick = [this] { showTab (Tab::pianoRoll); };

        content.body.addAndMakeVisible (instrumentView);
        content.body.addChildComponent (rollContent);
        content.onLayout = [this] { layoutBody(); };
        instrumentView.onPreferredSizeChanged = [this] { fitToInstrument(); };

        // The roll's size. The Inst tab sizes the window to whatever it shows
        // and the roll gets this back when it returns, so each tab is seen at
        // the size it wants rather than the bigger of the two.
        rollContentSize = { 1000, headerHeight + 554 + PianoRollRuler::preferredHeight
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

    PatternPicker& getPatternPicker()    { return patternPicker; }
    InstrumentView& getInstrumentView()  { return instrumentView; }

    // The roll's ruler asked for the transport to move to this pattern beat;
    // mapping that into a song position is the owner's job.
    std::function<void (double patternBeat)> onSeekPatternBeat;

    // Where in the edited pattern the transport currently is, or nothing
    // while it plays somewhere this pattern is not placed.
    void setPlayheadPatternBeat (std::optional<double> beat)
    {
        rollContent.setPlayheadBeat (beat);
    }

    void showTab (Tab tab)
    {
        // Leaving the roll: remember the size it was being used at, which is
        // the user's if they resized the window, so it comes back the same.
        if (activeTab == Tab::pianoRoll && tab != Tab::pianoRoll && ! fitting)
            rollContentSize = { content.getWidth(), content.getHeight() };

        activeTab = tab;
        instrumentView.setVisible (tab == Tab::instrument);
        rollContent.setVisible (tab == Tab::pianoRoll);
        content.header.instTab.setToggleState (tab == Tab::instrument, juce::dontSendNotification);
        content.header.rollTab.setToggleState (tab == Tab::pianoRoll, juce::dontSendNotification);

        if (tab == Tab::pianoRoll)
        {
            setContentSizeOnScreen (rollContentSize);
            rollContent.focusRoll();
        }
        else
        {
            fitToInstrument();
        }
    }

    void setPreviewNoteCallback (std::function<void (int, int)> callback)
    {
        instrumentView.onPreviewNote = callback;
        rollContent.setPreviewNoteCallback (std::move (callback));
    }

    void setSong (model::Song song)
    {
        rollContent.setSong (std::move (song));
    }

    // The dynamic state: the picker's list and selection, and the Inst tab's
    // pad states and sample name. Cheap and editor-free, so it is safe to call
    // on every model refresh -- a pattern made, cloned, renamed or deleted
    // while the window is open shows up here.
    void updatePatterns (const std::optional<model::Generator>& generator,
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
        rollContent.setShowsPlayModes (generator && generator->isBreak());
        rollContent.setShowsTechniques (generator && generator->isElectricBass());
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

    // The same, with the pronouncing dictionary handed to voice::vocal when
    // it is an English bank: what its words are read with, in the roll as
    // by the singer.
    std::shared_ptr<const voice::Voicebank> voicebankWithDictionary (const juce::File& folder)
    {
        auto bank = voicebankAt (folder);

        if (bank != nullptr && bank->isArpasing() && ! voice::vocal::hasEnglishDictionary())
            if (const auto dict = plugins::findInstrumentData ("en-dict.txt"); dict.data != nullptr)
                voice::vocal::setEnglishDictionary (static_cast<const char*> (dict.data), dict.size);

        return bank;
    }

    // The voicebank in a folder, parsed again only when the folder changes.
    std::shared_ptr<const voice::Voicebank> voicebankAt (const juce::File& folder)
    {
        if (folder != checkedVoicebankFolder)
        {
            checkedVoicebankFolder = folder;
            juce::String error;
            checkedVoicebank = folder.isDirectory() ? voice::Voicebank::loadShared (folder, error) : nullptr;
        }

        return checkedVoicebank;
    }

    // What the roll marks silent notes by: the generator's voicebank, read
    // from the model's folder rather than from the plugin, which only has it
    // once the sync after a change has run. Parsed again only when the folder
    // changes.
    PianoRollComponent::LyricCheck lyricCheckFor (const std::optional<model::Generator>& generator)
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

    // Which rows of the roll are sounds, for the two generators whose notes
    // are not pitches. Rebuilt on every refresh, so a sample dropped on a pad
    // names its lane straight away.
    static std::map<int, PianoRollComponent::DrumRow>
        buildDrumMap (const std::optional<model::Generator>& generator)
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
            // still worth naming, because it is where a sample would go. A
            // visual sampler's lanes are named after its pictures the same way.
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

    // The whole retarget in one call: the picker's list, the Inst view's
    // editor, and the roll's pattern.
    void setGenerator (const std::optional<model::Generator>& generator,
                       te::Plugin* instrument,
                       std::optional<model::Pattern> pattern,
                       const juce::String& title)
    {
        instrumentView.setGenerator (generator, instrument);
        updatePatterns (generator, pattern ? pattern->getId() : juce::String());

        // No patterns, no piano roll: the Inst tab is the whole window.
        const bool hasRoll = ! generator || generator->playsPatterns();
        content.header.rollTab.setVisible (hasRoll);

        if (! hasRoll && activeTab == Tab::pianoRoll)
            showTab (Tab::instrument);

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

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();   // owner destroys this window (deferred)
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (onKey != nullptr && onKey (key))
            return true;
        return juce::DocumentWindow::keyPressed (key);
    }

private:
    static constexpr int tabRowHeight = 30;
    static constexpr int headerHeight = tabRowHeight;

    // Narrower than this and the header's tabs and picker would not fit,
    // however small the plugin's editor is.
    static constexpr int minContentWidth = 520;

    void updateTitle (const juce::String& patternName)
    {
        setName (patternName.isNotEmpty() ? titlePrefix + patternName : "Generator");
    }

    void layoutBody()
    {
        const auto area = content.body.getLocalBounds();
        instrumentView.setBounds (area);
        rollContent.setBounds (area);
    }

    // Sizes the window to the instrument being shown -- a plugin's own UI is a
    // fixed picture, and a window that is bigger leaves it floating in dark
    // space while a smaller one cuts it off. Only while the Inst tab is up:
    // an editor arriving behind the roll must not yank the roll about.
    void fitToInstrument()
    {
        if (activeTab != Tab::instrument)
            return;

        if (const auto wanted = instrumentView.getPreferredSize())
            setContentSizeOnScreen ({ juce::jmax (minContentWidth, wanted->x), headerHeight + wanted->y });
    }

    // Resizes the content, capped at what the display can show, and keeps the
    // window on the screen if growing it would have pushed it off.
    void setContentSizeOnScreen (juce::Point<int> size)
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

    // A tab: the chosen one is cut from the same cloth as the view under it
    // and joins it, the others sit back in the header.
    struct TabButton : juce::Button
    {
        TabButton (const juce::String& name, Icon iconToShow) : juce::Button (name), icon (iconToShow)
        {
            setWantsKeyboardFocus (false);
        }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto selected = getToggleState();
            auto area = getLocalBounds().toFloat();

            if (selected || highlighted || down)
            {
                juce::Path shape;
                shape.addRoundedRectangle (area.getX(), area.getY(), area.getWidth(), area.getHeight() + 4.0f,
                                           6.0f, 6.0f, true, true, false, false);
                g.setColour (selected ? tabFill : juce::Colours::white.withAlpha (down ? 0.1f : 0.05f));
                g.fillPath (shape);

                if (selected)
                {
                    g.setColour (juce::Colour (0xff4a4a54));
                    g.strokePath (shape, juce::PathStrokeType (1.0f));
                    g.setColour (tabFill);
                    g.fillRect (area.getX() + 1.0f, area.getBottom() - 1.0f, area.getWidth() - 2.0f, 2.0f);
                    g.setColour (juce::Colour (0xffe08a3c));
                    g.fillRoundedRectangle (area.getX() + 10.0f, area.getY() + 1.0f, area.getWidth() - 20.0f, 2.0f, 1.0f);
                }
            }

            const auto text = selected ? juce::Colour (0xfff0f0f4) : juce::Colour (highlighted ? 0xffc8c8d0 : 0xff8a8a94);
            const auto font = uiFont (fonts::normal, selected ? juce::Font::bold : juce::Font::plain);
            const auto label = getButtonText();
            const auto textWidth = juce::GlyphArrangement::getStringWidth (font, label);
            constexpr float iconSize = 12.0f, gap = 6.0f;
            const auto x = area.getCentreX() - (iconSize + gap + textWidth) * 0.5f;
            const auto cy = area.getCentreY() + 1.0f;

            g.setColour (text);
            g.fillPath (icons::make (icon, { x, cy - iconSize * 0.5f, iconSize, iconSize }));
            g.setFont (font);
            g.drawText (label, juce::Rectangle<float> (x + iconSize + gap, area.getY(), textWidth + 2.0f, area.getHeight()).translated (0.0f, 1.0f),
                        juce::Justification::centredLeft, false);
        }

        static inline const juce::Colour tabFill { 0xff2a2a2f };   // the roll's toolbar
        Icon icon;
    };

    struct Header : public juce::Component
    {
        Header()
        {
            for (auto* tab : { &instTab, &rollTab })
            {
                tab->setClickingTogglesState (false);
                addAndMakeVisible (tab);
            }
        }

        void resized() override
        {
            auto tabRow = getLocalBounds().withTrimmedTop (5).withTrimmedLeft (8);
            instTab.setBounds (tabRow.removeFromLeft (92));
            tabRow.removeFromLeft (2);
            rollTab.setBounds (tabRow.removeFromLeft (122));
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1c1c20));
            g.setColour (juce::Colour (0xff4a4a54));
            g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
        }

        TabButton instTab { "Inst", Icon::instrument }, rollTab { "Pianoroll", Icon::pianoRoll };
    };

    struct Content : public juce::Component
    {
        Content()
        {
            addAndMakeVisible (header);
            addAndMakeVisible (body);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            header.setBounds (area.removeFromTop (headerHeight));
            body.setBounds (area);

            if (onLayout)
                onLayout();
        }

        Header header;
        juce::Component body;
        std::function<void()> onLayout;
    };

    juce::File checkedVoicebankFolder;
    std::shared_ptr<const voice::Voicebank> checkedVoicebank;
    std::function<void()> onClose;
    std::function<bool (const juce::KeyPress&)> onKey;
    juce::String titlePrefix;
    Tab activeTab = Tab::pianoRoll;
    juce::Point<int> rollContentSize;
    bool fitting = false;   // a resize of our own doing, not the user's

    PatternPicker patternPicker;   // shown at the head of the roll's toolbar
    Content content;
    InstrumentView instrumentView;
    PianoRollContent rollContent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GeneratorWindow)
};

} // namespace carve::app

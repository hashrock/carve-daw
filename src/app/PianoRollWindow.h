#pragma once

#include <array>
#include "PerfProbe.h"
#include <cmath>
#include <iterator>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>
#include <tracktion_engine/tracktion_engine.h>

#include "TouchUi.h"
#include "Fonts.h"
#include "IconButton.h"
#include "PianoRollComponent.h"
#include "PhonemeBand.h"
#include "PlayModeGlyphs.h"
#include "ShortcutHelpBar.h"
#include "SingBar.h"

namespace carve::app
{

// The quantise settings, shown in a call-out from the toolbar button.
//
// Not in the toolbar itself: two sliders and a button do not fit beside
// everything already there, and quantise is a command rather than a mode --
// the panel is opened, aimed, fired and dismissed. What it aims is kept on the
// roll rather than here, so the Q key can repeat it with the panel shut.
class QuantisePanel : public juce::Component
{
public:
    QuantisePanel (double strength, double swing, const juce::String& gridName)
    {
        strengthHeader.setText ("Strength", juce::dontSendNotification);
        swingHeader.setText ("Swing", juce::dontSendNotification);

        for (auto* header : { &strengthHeader, &swingHeader })
        {
            header->setFont (uiFont (fonts::small));
            header->setJustificationType (juce::Justification::centredRight);
        }

        for (auto* slider : { &strengthSlider, &swingSlider })
        {
            slider->setSliderStyle (juce::Slider::LinearHorizontal);
            slider->setTextBoxStyle (juce::Slider::TextBoxRight, false, 46, 20);
            slider->setTextValueSuffix ("%");
        }

        strengthSlider.setRange (0.0, 100.0, 1.0);

        // Swing on the scale every sequencer prints it on: 50% is straight
        // and 66% the triplet feel (see gestures::QuantiseSettings). The top
        // is the dotted feel, which is as far as anyone calls it swing.
        swingSlider.setRange (50.0, 75.0, 1.0);

        strengthSlider.setValue (strength * 100.0, juce::dontSendNotification);
        swingSlider.setValue (swing * 100.0, juce::dontSendNotification);

        // The unit quantising moves notes to is the toolbar's grid, not a
        // setting of its own: the grid is already what the user has been
        // drawing against, and two units to keep in step would be one too many.
        unitLabel.setText (TRANS ("to the <grid> grid").replace ("<grid>", gridName), juce::dontSendNotification);
        unitLabel.setFont (uiFont (fonts::small));
        unitLabel.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));

        applyButton.onClick = [this]
        {
            if (onApply)
                onApply (strengthSlider.getValue() / 100.0, swingSlider.getValue() / 100.0);

            // a call-out is a one-shot: it has done what it was opened for
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                box->dismiss();
        };

        for (auto* c : std::initializer_list<juce::Component*> {
                 &strengthHeader, &strengthSlider, &swingHeader, &swingSlider,
                 &unitLabel, &applyButton })
            addAndMakeVisible (c);

        setSize (290, 96);
    }

    std::function<void (double strength, double swing)> onApply;

    void resized() override
    {
        auto area = getLocalBounds().reduced (8);

        auto row = [&area] (juce::Label& header, juce::Slider& slider)
        {
            auto line = area.removeFromTop (24);
            header.setBounds (line.removeFromLeft (56));
            line.removeFromLeft (4);
            slider.setBounds (line);
            area.removeFromTop (4);
        };

        row (strengthHeader, strengthSlider);
        row (swingHeader, swingSlider);

        auto footer = area.removeFromTop (24);
        applyButton.setBounds (footer.removeFromRight (72));
        footer.removeFromRight (6);
        unitLabel.setBounds (footer);
    }

private:
    juce::Label strengthHeader, swingHeader, unitLabel;
    juce::Slider strengthSlider, swingSlider;
    juce::TextButton applyButton { TRANS ("Apply") };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (QuantisePanel)
};

// Lyrics in bulk, in a call-out from the toolbar's Lyrics button (or Cmd+L):
// a box of text poured over a run of notes, a lyric a note. It opens on what
// those notes sing now, so the same box types a song in and rewrites one; as
// it is typed, the notes show where it lands, and the ones with nothing to
// sing it with show struck through, before anything is written. Apply (or
// Cmd+Return) writes it as one undo step; Escape or a click away leaves the
// notes as they were.
class LyricsPanel : public juce::Component
{
public:
    LyricsPanel (const juce::String& text, voice::lyrics::Reading readingToUse, int numNotesToFill,
                 const juce::String& whichNotes)
        : reading (readingToUse), numNotes (numNotesToFill)
    {
        header.setText ("Lyrics for " + whichNotes, juce::dontSendNotification);
        header.setFont (uiFont (fonts::normal, juce::Font::bold));

        hint.setText (reading == voice::lyrics::Reading::english
                          ? "A note a syllable: a word, then + for each syllable after its first. "
                            "Hyphens count them by hand (twin-kle); [ ] puts anything on one note."
                          : reading == voice::lyrics::Reading::modelled
                              ? juce::String (juce::CharPointer_UTF8 (
                                    "A note a mora; \xe3\x81\xa3, \xe3\x82\x93 and \xe3\x83\xbc stay on the note before "
                                    "unless a space parts them. [ ] puts anything on one note."))
                              : juce::String (juce::CharPointer_UTF8 (
                                    "A note a mora, \xe3\x81\xa3, \xe3\x82\x93 and \xe3\x83\xbc each their own. "
                                    "Spaces part but are not notes; [ ] puts anything on one note.")),
                      juce::dontSendNotification);
        hint.setFont (uiFont (fonts::small));
        hint.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
        hint.setJustificationType (juce::Justification::topLeft);

        count.setFont (uiFont (fonts::small));

        editor.setMultiLine (true, true);
        editor.setReturnKeyStartsNewLine (true);
        editor.setScrollbarsShown (true);
        editor.setFont (uiFont (fonts::title));
        editor.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff1c1c20));
        editor.setText (text, juce::dontSendNotification);
        editor.onTextChange = [this] { textChanged(); };
        editor.onEscapeKey = [this] { dismiss(); };
        editor.onCommandReturn = [this] { apply(); };

        applyButton.setTooltip ("Write the lyrics to the notes (Cmd+Return)");
        applyButton.onClick = [this] { apply(); };
        cancelButton.onClick = [this] { dismiss(); };

        for (auto* c : std::initializer_list<juce::Component*> { &header, &editor, &hint, &count, &applyButton, &cancelButton })
            addAndMakeVisible (c);

        setSize (460, 260);
    }

    ~LyricsPanel() override
    {
        if (onClosed)
            onClosed();
    }

    std::function<void (const std::vector<juce::String>&)> onPreview, onApply;
    std::function<void()> onClosed;

    // Once it is on screen, which is when it can take the keyboard: what is
    // there is selected, so pasting a song over it replaces it whole.
    void visibilityChanged() override
    {
        if (isShowing() && ! focused)
        {
            focused = true;

            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LyricsPanel> (this)]
            {
                if (safe != nullptr)
                {
                    safe->editor.grabKeyboardFocus();
                    safe->editor.selectAll();
                }
            });
        }
    }

    void parentHierarchyChanged() override  { visibilityChanged(); }

    void resized() override
    {
        auto area = getLocalBounds().reduced (10);
        header.setBounds (area.removeFromTop (22));
        area.removeFromTop (4);

        auto footer = area.removeFromBottom (24);
        applyButton.setBounds (footer.removeFromRight (72));
        footer.removeFromRight (6);
        cancelButton.setBounds (footer.removeFromRight (72));
        footer.removeFromRight (6);
        count.setBounds (footer);

        area.removeFromBottom (4);
        hint.setBounds (area.removeFromBottom (32));
        area.removeFromBottom (4);
        editor.setBounds (area);
    }

    // The first refresh: the count and the preview for the text it opened on.
    void start()  { textChanged(); }

private:
    // Cmd+Return: TextEditor takes Return with any modifier as a new line.
    struct Editor : juce::TextEditor
    {
        std::function<void()> onCommandReturn;

        bool keyPressed (const juce::KeyPress& key) override
        {
            if (key == juce::KeyPress (juce::KeyPress::returnKey, juce::ModifierKeys::commandModifier, 0))
            {
                if (onCommandReturn)
                    onCommandReturn();

                return true;
            }

            return juce::TextEditor::keyPressed (key);
        }
    };

    void textChanged()
    {
        lyrics = voice::lyrics::split (editor.getText(), reading);
        const auto n = (int) lyrics.size();

        auto plural = [] (int k, const char* one, const char* many) { return juce::String (k) + " " + (k == 1 ? one : many); };
        juce::String text = plural (n, "lyric", "lyrics") + " for " + plural (numNotes, "note", "notes");
        auto colour = juce::Colour (0xff8a8a94);

        if (n > numNotes)
        {
            text << ": " << (n - numNotes) << " left over";
            colour = juce::Colour (0xffe0a24f);
        }
        else if (n < numNotes && n > 0)
        {
            text << ": " << plural (numNotes - n, "note keeps its own", "notes keep their own");
        }

        count.setText (text, juce::dontSendNotification);
        count.setColour (juce::Label::textColourId, colour);
        applyButton.setEnabled (n > 0);

        if (onPreview)
            onPreview (lyrics);
    }

    void apply()
    {
        if (lyrics.empty())
            return;

        if (onApply)
            onApply (lyrics);

        dismiss();
    }

    void dismiss()
    {
        if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
            box->dismiss();
    }

    voice::lyrics::Reading reading;
    int numNotes = 0;
    std::vector<juce::String> lyrics;
    bool focused = false;

    juce::Label header, hint, count;
    Editor editor;
    juce::TextButton applyButton { TRANS ("Apply") }, cancelButton { TRANS ("Cancel") };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LyricsPanel)
};

// A singer's strip under the toolbar: what the pattern sings, read back as one
// line, and how many of its notes have no lyric yet. The line is the way in --
// a click (or Cmd+L) opens the Lyrics panel on it -- so typing a song in is
// in sight from the moment the roll opens, rather than behind a button.
class LyricsBar : public juce::Component
{
public:
    static constexpr int preferredHeight = 32;

    std::function<void()> onEdit;

    LyricsBar()
    {
        field.onClick = [this] { if (onEdit) onEdit(); };
        field.setTooltip ("Lyrics (Cmd+L): type or paste a line of lyrics over the notes -- "
                          "the selected ones, or from the selected one on, or all of them");
        field.setWantsKeyboardFocus (false);
        addAndMakeVisible (field);

        status.setFont (uiFont (fonts::small));
        status.setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (status);
    }

    void show (const juce::String& text, int numNotes, int numWithout)
    {
        field.text = text.replace ("\n", "  /  ").trim();
        field.repaint();

        auto plural = [] (int n, const char* one, const char* many) { return juce::String (n) + " " + (n == 1 ? one : many); };

        if (numNotes == 0)
        {
            status.setText ("No notes yet", juce::dontSendNotification);
            status.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
        }
        else if (numWithout > 0)
        {
            status.setText (plural (numWithout, "note", "notes") + " without lyrics", juce::dontSendNotification);
            status.setColour (juce::Label::textColourId, juce::Colour (0xfff0b070));
        }
        else
        {
            status.setText (plural (numNotes, "note", "notes"), juce::dontSendNotification);
            status.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
        }
    }

    juce::Rectangle<int> getFieldBounds() const  { return field.getBounds(); }

    void setEnabledForPattern (bool enabled)  { field.setEnabled (enabled); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff24242a));
        g.setColour (juce::Colour (0xff3a3a40));
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

        // The badge: which kind of strip this is, as the tab colour of a voice.
        const auto badge = badgeBounds().toFloat();
        const auto colour = juce::Colour (0xff5aa0d0);
        g.setColour (colour.withAlpha (0.15f));
        g.fillRoundedRectangle (badge, 3.0f);
        g.setColour (colour);
        g.drawRoundedRectangle (badge.reduced (0.5f), 3.0f, 1.0f);
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        g.drawText ("LYRICS", badge.toNearestInt(), juce::Justification::centred, false);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (8, 4);
        area.removeFromLeft (badgeBounds().getWidth() + 8);
        status.setBounds (area.removeFromRight (170));
        area.removeFromRight (8);
        field.setBounds (area);
    }

private:
    juce::Rectangle<int> badgeBounds() const
    {
        return { 8, 7, 58, getHeight() - 14 };
    }

    // Looks like a text box, opens the panel: the panel is where lyrics are
    // typed, with the preview on the notes, so the strip never edits in place.
    struct Field : juce::Button
    {
        Field() : juce::Button ("Lyrics")  { setMouseCursor (juce::MouseCursor::IBeamCursor); }

        juce::String text;

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto area = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (juce::Colour (0xff1b1b1f));
            g.fillRoundedRectangle (area, 4.0f);
            g.setColour (juce::Colour (highlighted || down ? 0xff8a8a94 : 0xff4a4a54));
            g.drawRoundedRectangle (area, 4.0f, 1.0f);

            auto inner = getLocalBounds().reduced (8, 0);
            g.setFont (uiFont (fonts::small));
            g.setColour (juce::Colour (0xff6a6a74));
            g.drawText ("Cmd+L", inner.removeFromRight (44), juce::Justification::centredRight, false);

            const bool empty = text.isEmpty();
            g.setFont (uiFont (fonts::normal));
            g.setColour (juce::Colour (empty ? 0xff6a6a74 : 0xffe6e6ea).withMultipliedAlpha (isEnabled() ? 1.0f : 0.5f));
            g.drawText (empty ? juce::String ("Click to type the lyrics...") : text,
                        inner, juce::Justification::centredLeft, true);
        }
    };

    Field field;
    juce::Label status;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LyricsBar)
};

// Content of the pattern editor window: a toolbar over a scrolling piano roll,
// with a velocity lane under it and a shortcut help bar along the bottom.
//
// The toolbar mixes two kinds of setting. The pattern name and length belong to
// the song, so they go through the model and the UndoManager; the tool, the
// zoom, the grid unit and the snap toggle are view state that only the roll
// cares about, so they never touch the model and are not undoable. Snap is
// remembered across launches, in a settings file of its own beside the
// mixer's and the browser's: whoever turns it off means it as a way of
// working, not as a choice about one pattern.
//
// The length is stepped in bars, which is how a pattern is thought about, but
// bars are not a property of a pattern: the model stores a length in beats, and
// the same pattern can be placed under two different time signatures. So the
// spinner names the signature it counts in -- the roll's, i.e. the one the song
// opens in -- the beat count is always spelled out beside it, and a song that
// does change signature says that its bars vary.
// A break slicer's strip under the toolbar: how notes play their slices.
// Three groups, left to right, in the order a note is shaped:
//
//   Play  how the slice sounds -- one button per mode, each showing the
//         mark the note will carry; a buzz's note and ramp beside it,
//         shown only while a buzz is what is chosen
//   Roll  restarting it -- the rate, then the hairpin and the climb (how
//         many semitones each restart moves on), shown only when there is
//         a roll to shape
//   Tune  up or down, in semitones
//
// and at the right, what all of it applies to: the selected notes, or with
// nothing selected the next note drawn, plus a reset back to a plain note.
// Reports choices; the roll applies them.
class PlayModeBar : public juce::Component
{
public:
    static constexpr int preferredHeight = 30;

    using Mode = model::Note::PlayMode;
    using Dynamics = model::Note::RollDynamics;

    std::function<void (Mode)> onPlayModeChosen;
    std::function<void (int divisionsPerBeat)> onRetriggerChosen;
    std::function<void (int midiNote)> onBuzzPitchChosen;
    std::function<void (bool)> onBuzzRampChosen;
    std::function<void (int semitones)> onTuneChosen;
    std::function<void (Dynamics)> onRollDynamicsChosen;
    std::function<void (int semitones)> onRollStepChosen;
    std::function<void()> onReset;

    PlayModeBar()
    {
        for (auto* header : { &playHeader, &rollHeader, &tuneHeader })
        {
            header->setFont (uiFont (fonts::small));
            header->setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
            header->setJustificationType (juce::Justification::centredRight);
            addAndMakeVisible (header);
        }

        playHeader.setText ("Play", juce::dontSendNotification);
        rollHeader.setText ("Roll", juce::dontSendNotification);
        tuneHeader.setText ("Tune", juce::dontSendNotification);

        // Play: the modes, as the marks they leave on a note.
        const char* modeTips[] = {
            "Forward: the slice as recorded",
            "Reverse: the slice backwards, from the next cut to its own",
            "Tape Stop: slowing to a halt over the note, like a tape machine losing power",
            "Fade In: rising from silence to full over the note",
            "Fade Out: falling from full to silence over the note",
            "Buzz: the slice's head restarted so fast it sounds as a note",
        };

        for (size_t i = 0; i < modes.size(); ++i)
        {
            const auto mode = modes[i];
            auto button = std::make_unique<playmode::GlyphButton> (modeTips[i],
                [this, mode] (juce::Graphics& g, juce::Rectangle<float> box, juce::Colour ink)
                {
                    playmode::drawGlyph (g, mode, box, mode == Mode::buzz && buzzRampToggle.getToggleState(), ink);
                });
            styleSegment (*button, i, modes.size());
            button->onClick = [this, mode] { if (onPlayModeChosen) onPlayModeChosen (mode); };
            addAndMakeVisible (*button);
            modeButtons.push_back (std::move (button));
        }

        // The buzz's own settings, beside it.
        for (int note = model::Note::lowestBuzzPitch; note <= model::Note::highestBuzzPitch; ++note)
            buzzPitchBox.addItem (juce::MidiMessage::getMidiNoteName (note, true, true, 3), note);

        buzzPitchBox.setTooltip ("The note the buzz sounds, the same at any tempo");
        buzzPitchBox.setWantsKeyboardFocus (false);
        buzzPitchBox.onChange = [this]
        {
            if (onBuzzPitchChosen && buzzPitchBox.getSelectedId() > 0)
                onBuzzPitchChosen (buzzPitchBox.getSelectedId());
        };
        addChildComponent (buzzPitchBox);

        buzzRampToggle.setTooltip ("Start as a sixteenth-note roll and speed up into the note over its length");
        buzzRampToggle.setWantsKeyboardFocus (false);
        buzzRampToggle.onClick = [this] { if (onBuzzRampChosen) onBuzzRampChosen (buzzRampToggle.getToggleState()); };
        addChildComponent (buzzRampToggle);

        // Roll: the rate, then the hairpin.
        rollBox.addItem ("Off", rollIdFor (0));
        const char* rollNames[] = { "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T", "1/64" };

        for (size_t i = 0; i < std::size (model::Note::retriggerDivisions); ++i)
            rollBox.addItem (rollNames[i], rollIdFor (model::Note::retriggerDivisions[i]));

        rollBox.setTooltip ("Restart the slice at this rate for as long as the note lasts");
        rollBox.setWantsKeyboardFocus (false);
        rollBox.onChange = [this]
        {
            if (onRetriggerChosen && rollBox.getSelectedId() > 0)
                onRetriggerChosen (rollBox.getSelectedId() - 1);
        };
        addAndMakeVisible (rollBox);

        const char* dynamicsTips[] = { "Every restart as loud", "Crescendo: rising out of near silence",
                                       "Decrescendo: dying away" };

        for (size_t i = 0; i < dynamics.size(); ++i)
        {
            const auto shape = dynamics[i];
            auto button = std::make_unique<playmode::GlyphButton> (dynamicsTips[i],
                [shape] (juce::Graphics& g, juce::Rectangle<float> box, juce::Colour ink)
                {
                    playmode::drawDynamicsGlyph (g, shape, box, ink);
                });
            styleSegment (*button, i, dynamics.size());
            button->onClick = [this, shape] { if (onRollDynamicsChosen) onRollDynamicsChosen (shape); };
            addChildComponent (*button);
            dynamicsButtons.push_back (std::move (button));
        }

        // The climb: a stepper like the tune's, in semitones per restart.
        styleSemitoneStepper (rollStepSlider, model::Note::maxRollStep);
        rollStepSlider.setTooltip ("Each restart this many semitones higher (or lower) than the one before, "
                                   "so the roll climbs as it goes. Double-click for none");
        rollStepSlider.onValueChange = [this]
        {
            if (! updating && onRollStepChosen)
                onRollStepChosen (juce::roundToInt (rollStepSlider.getValue()));
        };
        addChildComponent (rollStepSlider);

        // Tune: a stepper, double-click for none.
        styleSemitoneStepper (tuneSlider, model::Note::maxTune);
        tuneSlider.setTooltip ("This note's slice higher or lower, in semitones -- faster or slower, as a sampler "
                               "would. Double-click for none");
        tuneSlider.onValueChange = [this]
        {
            if (! updating && onTuneChosen)
                onTuneChosen (juce::roundToInt (tuneSlider.getValue()));
        };
        addAndMakeVisible (tuneSlider);

        // What it all applies to, and the way back to plain.
        target.setFont (uiFont (fonts::small));
        target.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
        target.setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (target);

        resetButton.setTooltip ("Back to a plain note: forward, no roll, no tune");
        resetButton.setWantsKeyboardFocus (false);
        resetButton.onClick = [this] { if (onReset) onReset(); };
        addAndMakeVisible (resetButton);
    }

    // What the roll says is shown: nothing lit for a setting the selected
    // notes differ on.
    void show (std::optional<Mode> mode, std::optional<int> retrigger, std::optional<int> buzzPitch,
               std::optional<bool> buzzRamped, std::optional<int> tune, std::optional<Dynamics> shape,
               std::optional<int> rollStep, int numSelected)
    {
        const juce::ScopedValueSetter<bool> guard (updating, true);

        for (size_t i = 0; i < modes.size(); ++i)
            modeButtons[i]->setToggleState (mode && *mode == modes[i], juce::dontSendNotification);

        buzzPitchBox.setSelectedId (buzzPitch ? *buzzPitch : 0, juce::dontSendNotification);
        buzzRampToggle.setToggleState (buzzRamped.value_or (false), juce::dontSendNotification);

        rollBox.setSelectedId (retrigger ? rollIdFor (*retrigger) : 0, juce::dontSendNotification);

        for (size_t i = 0; i < dynamics.size(); ++i)
            dynamicsButtons[i]->setToggleState (shape && *shape == dynamics[i], juce::dontSendNotification);

        tuneSlider.setValue (tune.value_or (0), juce::dontSendNotification);
        tuneSlider.setAlpha (tune ? 1.0f : 0.5f);   // differs across the selection
        rollStepSlider.setValue (rollStep.value_or (0), juce::dontSendNotification);
        rollStepSlider.setAlpha (rollStep ? 1.0f : 0.5f);

        target.setText (numSelected == 0 ? "next note"
                                         : numSelected == 1 ? "1 note" : juce::String (numSelected) + " notes",
                        juce::dontSendNotification);

        // Only what the choice above it makes meaningful.
        showsBuzzOptions = mode && *mode == Mode::buzz;
        showsDynamics = ! retrigger || *retrigger != 0;

        for (auto& button : modeButtons)
            button->repaint();   // the buzz mark follows the ramp

        resized();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff26262b));

        // A rule between the groups.
        g.setColour (juce::Colour (0xff3a3a40));

        for (auto x : dividers)
            g.drawVerticalLine (x, 6.0f, (float) getHeight() - 6.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (8, 4);
        dividers.clear();

        auto divide = [&]
        {
            area.removeFromLeft (8);
            dividers.push_back (area.getX());
            area.removeFromLeft (9);
        };

        // The right end first: it is always there, and whatever is left in
        // the middle is what the groups get.
        resetButton.setBounds (area.removeFromRight (52));
        area.removeFromRight (6);
        target.setBounds (area.removeFromRight (64));

        playHeader.setBounds (area.removeFromLeft (30));
        area.removeFromLeft (6);

        for (auto& button : modeButtons)
            button->setBounds (area.removeFromLeft (30));

        buzzPitchBox.setVisible (showsBuzzOptions);
        buzzRampToggle.setVisible (showsBuzzOptions);

        if (showsBuzzOptions)
        {
            area.removeFromLeft (6);
            buzzPitchBox.setBounds (area.removeFromLeft (62));
            area.removeFromLeft (4);
            buzzRampToggle.setBounds (area.removeFromLeft (60));
        }

        divide();
        rollHeader.setBounds (area.removeFromLeft (28));
        area.removeFromLeft (6);
        rollBox.setBounds (area.removeFromLeft (72));

        for (auto& button : dynamicsButtons)
            button->setVisible (showsDynamics);

        rollStepSlider.setVisible (showsDynamics);

        if (showsDynamics)
        {
            area.removeFromLeft (6);

            for (auto& button : dynamicsButtons)
                button->setBounds (area.removeFromLeft (28));

            area.removeFromLeft (6);
            rollStepSlider.setBounds (area.removeFromLeft (84));
        }

        divide();
        tuneHeader.setBounds (area.removeFromLeft (30));
        area.removeFromLeft (6);
        tuneSlider.setBounds (area.removeFromLeft (84));

        repaint();
    }

private:
    static int rollIdFor (int divisionsPerBeat)  { return divisionsPerBeat + 1; }

    // A whole number of semitones, -range..range, signed on screen.
    static void styleSemitoneStepper (juce::Slider& slider, int range)
    {
        slider.setSliderStyle (juce::Slider::IncDecButtons);
        slider.setIncDecButtonsMode (juce::Slider::incDecButtonsDraggable_Vertical);
        slider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 34, 22);
        slider.setRange (-range, range, 1.0);
        slider.setDoubleClickReturnValue (true, 0.0);
        slider.textFromValueFunction = [] (double value)
        {
            const auto semitones = juce::roundToInt (value);
            return (semitones > 0 ? "+" : "") + juce::String (semitones);
        };
        slider.valueFromTextFunction = [] (const juce::String& text) { return text.getDoubleValue(); };
        slider.setColour (juce::Slider::textBoxBackgroundColourId, juce::Colour (0xff2c2c31));
        slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colour (0xff3a3a40));
    }

    static void styleSegment (juce::Button& button, size_t index, size_t count)
    {
        button.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe08a3c));
        button.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        button.setConnectedEdges ((index > 0 ? juce::Button::ConnectedOnLeft : 0)
                                  | (index + 1 < count ? juce::Button::ConnectedOnRight : 0));
    }

    const std::array<Mode, 6> modes { Mode::forward, Mode::reverse, Mode::tapeStop,
                                      Mode::fadeIn, Mode::fadeOut, Mode::buzz };
    const std::array<Dynamics, 3> dynamics { Dynamics::flat, Dynamics::crescendo, Dynamics::decrescendo };

    juce::Label playHeader, rollHeader, tuneHeader, target;
    std::vector<std::unique_ptr<playmode::GlyphButton>> modeButtons, dynamicsButtons;
    juce::ComboBox buzzPitchBox, rollBox;
    juce::ToggleButton buzzRampToggle { "Ramp" };
    juce::Slider tuneSlider, rollStepSlider;
    juce::TextButton resetButton { "Reset" };

    bool showsBuzzOptions = false, showsDynamics = false, updating = false;
    std::vector<int> dividers;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayModeBar)
};

//==============================================================================
// The strip over the roll for an electric bass: how a note is reached from
// the one before -- left to the bass's own setting (Auto), plucked, hammered
// on (or pulled off) or slid to -- and what that applies to: the selected
// notes, or with nothing selected the next note drawn.
class TechniqueBar : public juce::Component
{
public:
    static constexpr int preferredHeight = 30;

    using Technique = model::Note::Technique;
    std::function<void (Technique)> onTechniqueChosen;
    std::function<void (double beats)> onSlideLengthChosen;
    std::function<void (double signedBeats)> onSlideOutChosen;

    TechniqueBar()
    {
        header.setFont (uiFont (fonts::small));
        header.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
        header.setText ("Into the note", juce::dontSendNotification);
        addAndMakeVisible (header);

        const char* tips[] = {
            "Auto: plucked, unless it starts over a held note -- then as the bass's Left Hand setting says",
            "Pluck: plucked afresh, even over a held note",
            "Hammer: from the note before without plucking -- a hammer-on going up, a pull-off going down",
            "Slide: slid to from the note before, through the frets in between, landing on this note's beat",
        };

        for (size_t i = 0; i < techniques.size(); ++i)
        {
            auto& b = buttons[i];
            b.setButtonText (model::Note::getTechniqueName (techniques[i]));
            b.setTooltip (tips[i]);
            b.setClickingTogglesState (false);
            b.setWantsKeyboardFocus (false);
            b.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe0a24f));
            b.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff232327));
            b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0)
                                 | (i + 1 < techniques.size() ? juce::Button::ConnectedOnRight : 0));
            const auto technique = techniques[i];
            b.onClick = [this, technique] { if (onTechniqueChosen) onTechniqueChosen (technique); };
            addAndMakeVisible (b);
        }

        target.setFont (uiFont (fonts::small));
        target.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
        target.setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (target);

        // How far ahead of the beat the slide leaves, in note values so it
        // keeps time.
        const char* names[] = { "1/32", "1/16", "1/8", "1/4", "1/2" };

        for (size_t i = 0; i < std::size (model::Note::slideLengths); ++i)
            lengthBox.addItem (juce::String (names[i]) + " slide", lengthIdFor (model::Note::slideLengths[i]));

        lengthBox.setTooltip ("How long before this note's beat the slide leaves the note before");
        lengthBox.setWantsKeyboardFocus (false);
        lengthBox.onChange = [this]
        {
            if (! updating && onSlideLengthChosen && lengthBox.getSelectedId() > 0)
                onSlideLengthChosen ((lengthBox.getSelectedId() - 1) / 1000.0);
        };
        addChildComponent (lengthBox);

        // Out of the note: stay, or slide off its end into nothing.
        outHeader.setFont (uiFont (fonts::small));
        outHeader.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
        outHeader.setJustificationType (juce::Justification::centredRight);
        outHeader.setText ("Out", juce::dontSendNotification);
        addAndMakeVisible (outHeader);

        outBox.addItem ("Stay", outIdFor (0.0));
        outBox.addSeparator();

        for (const auto sign : { -1.0, 1.0 })
            for (size_t i = 0; i < std::size (model::Note::slideLengths); ++i)
                outBox.addItem (juce::String (sign < 0.0 ? "Slide down " : "Slide up ") + names[i],
                                outIdFor (sign * model::Note::slideLengths[i]));

        outBox.setTooltip ("Slide off the end of the note into nothing, over its last this-much. "
                           "How far is the bass's Out Frets");
        outBox.setWantsKeyboardFocus (false);
        outBox.onChange = [this]
        {
            if (! updating && onSlideOutChosen && outBox.getSelectedId() > 0)
                onSlideOutChosen ((outBox.getSelectedId() - outIdFor (0.0)) / 1000.0);
        };
        addAndMakeVisible (outBox);
    }

    void show (std::optional<Technique> technique, std::optional<double> slideLength,
               std::optional<double> slideOut, int numSelected)
    {
        {
            const juce::ScopedValueSetter<bool> guard (updating, true);
            outBox.setSelectedId (slideOut ? outIdFor (*slideOut) : 0, juce::dontSendNotification);
            lengthBox.setSelectedId (slideLength ? lengthIdFor (*slideLength) : 0, juce::dontSendNotification);
            lengthBox.setVisible (technique && *technique == Technique::slide);
        }

        for (size_t i = 0; i < techniques.size(); ++i)
            buttons[i].setToggleState (technique && *technique == techniques[i], juce::dontSendNotification);

        target.setText (numSelected == 0 ? "next note"
                                         : numSelected == 1 ? "1 note" : juce::String (numSelected) + " notes",
                        juce::dontSendNotification);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff26262b));
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (6, 4);
        header.setBounds (area.removeFromLeft (96));

        for (auto& b : buttons)
            b.setBounds (area.removeFromLeft (70));

        area.removeFromLeft (10);
        lengthBox.setBounds (area.removeFromLeft (120));
        area.removeFromLeft (10);
        outHeader.setBounds (area.removeFromLeft (34));
        outBox.setBounds (area.removeFromLeft (150));
        target.setBounds (area);
    }

private:
    static int lengthIdFor (double beats)  { return 1 + juce::roundToInt (beats * 1000.0); }
    static int outIdFor (double signedBeats)  { return 5000 + juce::roundToInt (signedBeats * 1000.0); }

    juce::ComboBox lengthBox, outBox;
    juce::Label outHeader;
    bool updating = false;

    static constexpr std::array<Technique, 4> techniques { Technique::automatic, Technique::pluck,
                                                          Technique::hammer, Technique::slide };
    juce::Label header, target;
    std::array<juce::TextButton, 4> buttons;
};

// The iPad's stand-in for right clicks and edge drags: a small bar under the
// selected notes while there are any. Two of its buttons are handles -- press
// and drag the four-way one and the selection moves with the finger, in time
// and in pitch; drag the other one sideways and every selected note gets
// longer or shorter -- and three are taps: duplicate, delete, and a tick that
// lets go of the selection (a tap on the grid would draw a note). Each drag
// or edit is one step of undo. Only the touch build makes one (see
// PianoRollContent).
class NoteActionBar : public juce::Component
{
public:
    explicit NoteActionBar (PianoRollComponent& rollToEdit)
        : roll (rollToEdit)
    {
        moveHandle.onDrag = [this] (juce::Point<float> moved)
        {
            roll.moveSelectionBy (moved.x / roll.getPixelsPerBeat(),
                                  -juce::roundToInt (moved.y / (float) roll.getPitchRowHeight()));
        };

        stretchHandle.onDrag = [this] (juce::Point<float> moved)
        {
            roll.stretchSelectionBy (moved.x / roll.getPixelsPerBeat());
        };

        for (auto* handle : { &moveHandle, &stretchHandle })
        {
            handle->onBegin = [this] { roll.beginHandleGesture(); };
            handle->onEnd = [this] { roll.endHandleGesture(); };
        }

        duplicateButton.onTap = [this] { roll.duplicateSelection(); };
        deleteButton.onTap = [this] { roll.deleteSelectedNotes(); };
        doneButton.onTap = [this] { roll.deselectAll(); };

        for (auto* c : { &moveHandle, &stretchHandle, &duplicateButton, &deleteButton, &doneButton })
            addAndMakeVisible (*c);
    }

    static constexpr int preferredHeight = 40;
    static constexpr int preferredWidth = 5 * 40 + 2 * 3 + 8;

    void resized() override
    {
        auto area = getLocalBounds().reduced (4, 3);
        const auto w = area.getWidth() / 5;

        for (auto* c : { &moveHandle, &stretchHandle, &duplicateButton, &deleteButton, &doneButton })
            c->setBounds (area.removeFromLeft (w));
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (juce::Colour (0xf0222226));
        g.fillRoundedRectangle (area, 8.0f);
        g.setColour (juce::Colour (0xff4a4a54));
        g.drawRoundedRectangle (area, 8.0f, 1.0f);
    }

private:
    enum class Glyph { move, stretch, duplicate, remove, done };

    // One square of the bar: a glyph, lit while the finger is on it. A handle
    // reports how far the finger has gone since it came down, in screen
    // pixels -- the bar follows the notes while they move, so its own
    // coordinates would slide out from under the finger. A tap button fires
    // when the finger lifts still over it.
    class Pad : public juce::Component
    {
    public:
        Pad (Glyph g, juce::Colour c) : glyph (g), colour (c) {}

        std::function<void()> onBegin, onEnd, onTap;
        std::function<void (juce::Point<float>)> onDrag;

        void mouseDown (const juce::MouseEvent& e) override
        {
            pressed = true;
            origin = e.getScreenPosition().toFloat();
            repaint();

            if (onBegin)
                onBegin();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (onDrag)
                onDrag (e.getScreenPosition().toFloat() - origin);
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            pressed = false;
            repaint();

            if (onEnd)
                onEnd();

            if (onTap && getScreenBounds().contains (e.getScreenPosition()))
                onTap();
        }

        void paint (juce::Graphics& g) override
        {
            auto area = getLocalBounds().toFloat().reduced (2.0f);

            if (pressed)
            {
                g.setColour (juce::Colour (0xff3d4a5c));
                g.fillRoundedRectangle (area, 6.0f);
            }

            const auto r = area.withSizeKeepingCentre (18.0f, 18.0f);
            const auto c = r.getCentre();
            juce::Path p;

            switch (glyph)
            {
                case Glyph::move:
                {
                    p.startNewSubPath (r.getX(), c.y);      p.lineTo (r.getRight(), c.y);
                    p.startNewSubPath (c.x, r.getY());      p.lineTo (c.x, r.getBottom());

                    auto head = [&p] (juce::Point<float> tip, juce::Point<float> back)
                    {
                        const auto side = juce::Point<float> (back.y - tip.y, tip.x - back.x) * 0.8f;
                        p.startNewSubPath (back + side);
                        p.lineTo (tip);
                        p.lineTo (back - side);
                    };

                    head ({ r.getX(), c.y }, { r.getX() + 4.0f, c.y });
                    head ({ r.getRight(), c.y }, { r.getRight() - 4.0f, c.y });
                    head ({ c.x, r.getY() }, { c.x, r.getY() + 4.0f });
                    head ({ c.x, r.getBottom() }, { c.x, r.getBottom() - 4.0f });
                    break;
                }

                case Glyph::stretch:
                    p.startNewSubPath (r.getX(), r.getY() + 3.0f);       p.lineTo (r.getX(), r.getBottom() - 3.0f);
                    p.startNewSubPath (r.getX() + 3.0f, c.y);            p.lineTo (r.getRight(), c.y);
                    p.startNewSubPath (r.getRight() - 5.0f, c.y - 5.0f); p.lineTo (r.getRight(), c.y);
                    p.lineTo (r.getRight() - 5.0f, c.y + 5.0f);
                    break;

                case Glyph::duplicate:
                    p.addRoundedRectangle (r.getX(), r.getY() + 5.0f, 12.0f, 12.0f, 2.0f);
                    p.addRoundedRectangle (r.getX() + 6.0f, r.getY(), 12.0f, 12.0f, 2.0f);
                    break;

                case Glyph::remove:
                    p.startNewSubPath (r.getX() + 2.0f, r.getY() + 2.0f);       p.lineTo (r.getRight() - 2.0f, r.getBottom() - 2.0f);
                    p.startNewSubPath (r.getRight() - 2.0f, r.getY() + 2.0f);   p.lineTo (r.getX() + 2.0f, r.getBottom() - 2.0f);
                    break;

                case Glyph::done:   // a tick: finished with these, let them go
                    p.startNewSubPath (r.getX() + 1.0f, c.y + 1.0f);
                    p.lineTo (r.getX() + 6.5f, r.getBottom() - 2.0f);
                    p.lineTo (r.getRight() - 1.0f, r.getY() + 3.0f);
                    break;
            }

            g.setColour (colour);
            g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

    private:
        Glyph glyph;
        juce::Colour colour;
        bool pressed = false;
        juce::Point<float> origin;
    };

    PianoRollComponent& roll;
    Pad moveHandle { Glyph::move, juce::Colour (0xffe8e8ee) };
    Pad stretchHandle { Glyph::stretch, juce::Colour (0xffe8e8ee) };
    Pad duplicateButton { Glyph::duplicate, juce::Colour (0xffe8e8ee) };
    Pad deleteButton { Glyph::remove, juce::Colour (0xffff8a80) };
    Pad doneButton { Glyph::done, juce::Colour (0xff8fd19e) };
};

class PianoRollContent : public juce::Component,
                         private juce::ValueTree::Listener
{
public:
    PianoRollContent (te::Engine& engine, juce::UndoManager& um)
        : undoManager (um), settings (createSettingsFile (engine)), pianoRoll (um)
    {
        // The length is set where it shows: the handle on the ruler at the
        // pattern's end. One undo step a drag. Shrinking leaves notes past the
        // new end in the pattern, deliberately, so that undoing a mistaken
        // shorten restores everything.
        ruler.onLengthDragStarted = [this] { undoManager.beginNewTransaction(); };
        ruler.onLengthDragged = [this] (double beats)
        {
            if (pattern)
                pattern->setLengthBeats (beats, &undoManager);
        };

        gridHeader.setFont (uiFont (fonts::small));
        gridHeader.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
        gridHeader.setText ("Grid", juce::dontSendNotification);
        gridHeader.setJustificationType (juce::Justification::centredRight);

        for (int i = 0; i < numGridOptions; ++i)
            gridBox.addItem (gridOptions[i].name, i + 1);

        gridBox.onChange = [this]
        {
            const auto index = gridBox.getSelectedId() - 1;
            if (juce::isPositiveAndBelow (index, numGridOptions))
                pianoRoll.setGridBeats (gridOptions[index].beats);
        };

        pianoRoll.setSnapEnabled (settings->getBoolValue (snapKey, pianoRoll.isSnapEnabled()));
        snapButton.setClickingTogglesState (true);
        snapButton.setTooltip ("Snap to the grid (hold Ctrl to ignore it)");
        snapButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
        snapButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe08a3c));
        snapButton.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        snapButton.setWantsKeyboardFocus (false);
        snapButton.setToggleState (pianoRoll.isSnapEnabled(), juce::dontSendNotification);
        snapButton.onClick = [this]
        {
            pianoRoll.setSnapEnabled (snapButton.getToggleState());
            settings->setValue (snapKey, snapButton.getToggleState());
            updateShortcutBar();   // the override key only means something while snap is on
        };

        drawToolButton.setTooltip ("Draw (D): click empty grid to add a note");
        selectToolButton.setTooltip ("Select (E): rubber-band notes, then move or delete them");
        pitchToolButton.setTooltip ("Pitch (P): draw the line the singer sings over the notes; "
                                    "alt-drag or right-drag puts it back to the singer's own");
        zoomOutButton.setTooltip ("Zoom out (- key, or cmd-scroll)");
        zoomInButton.setTooltip ("Zoom in (= key, or cmd-scroll)");
        rowsShorterButton.setTooltip ("Shorter rows");
        rowsTallerButton.setTooltip ("Taller rows");
        quantiseButton.setTooltip ("Quantise (Q): pull the whole pattern's note starts onto the grid, with swing");

        quantiseButton.setWantsKeyboardFocus (false);
        quantiseButton.onClick = [this] { showQuantisePanel(); };

        lyricsBar.onEdit = [this] { showLyricsPanel(); };
        pianoRoll.onLyricsRequested = [this] { showLyricsPanel(); };

        for (auto* b : { &drawToolButton, &selectToolButton, &pitchToolButton, &zoomOutButton, &zoomInButton,
                         &rowsShorterButton, &rowsTallerButton })
        {
            b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe08a3c));
            b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
            // Buttons never take focus themselves: the roll owns the tool keys
            // and Backspace, and clicking one must not steal the keyboard.
            b->setWantsKeyboardFocus (false);
        }

        drawToolButton.setConnectedEdges (juce::Button::ConnectedOnRight);
        selectToolButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
        zoomOutButton.setConnectedEdges (juce::Button::ConnectedOnRight);
        zoomInButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
        rowsShorterButton.setConnectedEdges (juce::Button::ConnectedOnRight);
        rowsTallerButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

        drawToolButton.onClick = [this] { pianoRoll.setTool (PianoRollComponent::Tool::draw); };
        selectToolButton.onClick = [this] { pianoRoll.setTool (PianoRollComponent::Tool::select); };
        pitchToolButton.onClick = [this] { pianoRoll.setTool (PianoRollComponent::Tool::pitch); };
        pitchToolButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
        addChildComponent (pitchToolButton);
        zoomOutButton.onClick = [this] { pianoRoll.zoomBy (1.0 / 1.5); };
        zoomInButton.onClick = [this] { pianoRoll.zoomBy (1.5); };

        // How tall a row is is remembered, as the grid and snap are: a hand
        // that wanted bigger rows once wants them in the next pattern too.
        pianoRoll.setRowZoom (settings->getDoubleValue (rowZoomKey, PianoRollComponent::defaultRowZoom));

        auto zoomRows = [this] (double factor)
        {
            pianoRoll.rowZoomBy (factor);
            settings->setValue (rowZoomKey, pianoRoll.getRowZoom());
        };

        rowsShorterButton.onClick = [zoomRows] { zoomRows (1.0 / 1.25); };
        rowsTallerButton.onClick = [zoomRows] { zoomRows (1.25); };

        // The tool can also change from the keyboard, and the modifiers change
        // without any click at all, so the strip and the help bar are refreshed
        // from the roll rather than from whatever was pressed.
        // The selection also decides what the velocity lane will let a drag
        // touch, and it says so by dimming the rest, so it redraws from here too.
        pianoRoll.onShortcutContextChanged = [this]
        {
            refreshPlayModeBar();
            updateToolStrip();
            updateShortcutBar();
            velocityLane.repaint();
            updateNoteBar();
        };

        // Zooming rescales the roll under the ruler and the lane, and nothing
        // else tells them that the arithmetic they copy has changed. The roll
        // fires this for a signature change too, for the same reason.
        pianoRoll.onViewChanged = [this] { updateStrips(); ruler.repaint(); velocityLane.repaint(); phonemeBand.repaint(); updateNoteBar(); };

        // What the lane shows is remembered, as the grid is: a hand bending
        // notes in one pattern is likely to want the bend lane in the next.
        velocityLane.onKindChanged = [this] (lanes::Kind kind)
        {
            settings->setValue (laneKey, (int) kind);
            updateShortcutBar();
        };

        ruler.onSeek = [this] (double beat)
        {
            if (onSeekPatternBeat)
                onSeekPatternBeat (beat);
        };

        // The lane is a sibling of the roll rather than a child of it, so the
        // roll's own repaint does not reach it.
        pianoRoll.onNotesChanged = [this] { carve::perf::Scope perfProbe ("content.notesChanged"); velocityLane.repaint(); phonemeBand.repaint(); refreshPlayModeBar(); refreshLyricsBar(); updateNoteBar(); };

        techniqueBar.onTechniqueChosen = [this] (model::Note::Technique technique)
        {
            pianoRoll.setTechnique (technique);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        techniqueBar.onSlideOutChosen = [this] (double signedBeats)
        {
            pianoRoll.setSlideOut (signedBeats);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        techniqueBar.onSlideLengthChosen = [this] (double beats)
        {
            pianoRoll.setSlideLength (beats);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        addChildComponent (techniqueBar);

        playModeBar.onPlayModeChosen = [this] (model::Note::PlayMode mode)
        {
            pianoRoll.setPlayMode (mode);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        playModeBar.onBuzzPitchChosen = [this] (int note)
        {
            pianoRoll.setBuzzPitch (note);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        playModeBar.onBuzzRampChosen = [this] (bool ramped)
        {
            pianoRoll.setBuzzRamped (ramped);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        playModeBar.onReset = [this]
        {
            pianoRoll.resetPlayModes();
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        playModeBar.onTuneChosen = [this] (int semitones)
        {
            pianoRoll.setTune (semitones);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        playModeBar.onRollDynamicsChosen = [this] (model::Note::RollDynamics dynamics)
        {
            pianoRoll.setRollDynamics (dynamics);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        playModeBar.onRollStepChosen = [this] (int semitones)
        {
            pianoRoll.setRollStep (semitones);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        playModeBar.onRetriggerChosen = [this] (int divisions)
        {
            pianoRoll.setRetrigger (divisions);
            refreshPlayModeBar();
            pianoRoll.grabKeyboardFocus();
        };
        addChildComponent (playModeBar);

        singBar.onGestureStart = [this] { undoManager.beginNewTransaction(); };
        singBar.onValueChosen = [this] (model::Note::SingParam param, int value)
        {
            pianoRoll.setSingParam (param, value);
            phonemeBand.repaint();
        };
        singBar.onReset = [this]
        {
            undoManager.beginNewTransaction();

            for (const auto param : { model::Note::SingParam::preutter, model::Note::SingParam::consonant,
                                      model::Note::SingParam::overlap })
                pianoRoll.setSingParam (param, 0);

            phonemeBand.repaint();
            pianoRoll.grabKeyboardFocus();
        };
        addChildComponent (singBar);   // a UTAU singer's only: setPhonemeBank

        // A signature change moves what a bar means, so the spinner's value,
        // its unit and the beat count beside it all have to be rewritten.
        timeSigWatcher.onChanged = [this] { refreshFromPattern(); };

        // select the entry matching the roll's own default rather than
        // assuming an index, so the two cannot drift apart
        for (int i = 0; i < numGridOptions; ++i)
            if (std::abs (gridOptions[i].beats - pianoRoll.getGridBeats()) < 1.0e-9)
                gridBox.setSelectedId (i + 1, juce::dontSendNotification);

        viewport.setViewedComponent (&pianoRoll, false);
        viewport.setScrollBarsShown (true, true);
        leaveDragsToContent (viewport);
        viewport.onVisibleAreaChanged = [this] { updateStrips(); updateNoteBar(); };

        for (auto* c : std::initializer_list<juce::Component*> {
                 &drawToolButton, &selectToolButton, &gridHeader, &gridBox,
                 &snapButton, &quantiseButton, &ruler, &viewport, &velocityLane, &shortcutBar })
            addAndMakeVisible (c);

        addChildComponent (phonemeBand);   // a UTAU singer's only: setPhonemeBank

        // Zoom is a corner of the roll rather than a place in the toolbar:
        // it is reached for now and then, and Cmd-scroll does it anyway.
        for (auto* b : { &zoomOutButton, &zoomInButton, &rowsShorterButton, &rowsTallerButton })
            zoomCorner.addAndMakeVisible (b);

        addAndMakeVisible (zoomCorner);
        addChildComponent (lyricsBar);

        if (isTouchUi)
        {
            noteBar = std::make_unique<NoteActionBar> (pianoRoll);
            addChildComponent (*noteBar);
        }

        updateToolStrip();
        refreshFromPattern();
    }

    ~PianoRollContent() override
    {
        if (pattern)
            pattern->state.removeListener (this);
    }

    // fired after a rename so the window can refresh its title bar
    std::function<void (const juce::String&)> onPatternRenamed;

    // What the toolbar starts with: the window's pattern picker, which is
    // the owner's, so the pattern and the tools that edit it share one line.
    void setToolbarLead (juce::Component* lead, int width)
    {
        toolbarLead = lead;
        toolbarLeadWidth = width;

        if (lead != nullptr)
            addAndMakeVisible (lead);

        resized();
    }

    // A press on the ruler asked for the transport to move to this pattern
    // beat. Where that is in the song is the owner's problem: the editor has
    // no idea which placements the pattern has.
    std::function<void (double patternBeat)> onSeekPatternBeat;

    // Where in this pattern the transport currently is, worked out by the
    // owner from the playlist; nothing while it plays elsewhere.
    void setPlayheadBeat (std::optional<double> beat)
    {
        pianoRoll.setPlayheadBeat (beat);
    }

    // The roll knows nothing about the engine, so whoever does supplies this.
    void setPreviewNoteCallback (std::function<void (int, int)> callback)
    {
        pianoRoll.onPreviewNote = std::move (callback);
    }

    // The song, for its time signatures alone -- the roll needs them for its
    // bar lines and the toolbar for the length spinner's unit. Until one
    // arrives both count 4/4, so the editor works with no song set.
    void setSong (model::Song newSong)
    {
        song = newSong;
        timeSigWatcher.setSong (song->state);
        pianoRoll.setSong (std::move (newSong));
        refreshFromPattern();
    }

    // The sung pitch over the notes and the tool that draws it, for a UTAU
    // singer (see PianoRollComponent::setSingingVoice); null for any other.
    void setSingingVoice (std::function<std::optional<PianoRollComponent::SingingVoice>()> getter)
    {
        const bool shows = getter != nullptr;
        pianoRoll.setSingingVoice (std::move (getter));

        if (pitchToolButton.isVisible() != shows)
        {
            pitchToolButton.setVisible (shows);
            selectToolButton.setConnectedEdges (juce::Button::ConnectedOnLeft | (shows ? juce::Button::ConnectedOnRight : 0));
            resized();
        }

        updateToolStrip();
    }

    // Lyrics on the notes, for a singing generator.
    void setShowsLyrics (bool shouldShow)
    {
        pianoRoll.setShowsLyrics (shouldShow);

        if (lyricsBar.isVisible() != shouldShow)
        {
            lyricsBar.setVisible (shouldShow);
            refreshLyricsBar();
            resized();
        }
    }

    void setLyricReading (voice::lyrics::Reading reading)
    {
        pianoRoll.setLyricReading (reading);
    }

    void setLyricCheck (PianoRollComponent::LyricCheck check)
    {
        pianoRoll.setLyricCheck (std::move (check));
    }

    // A UTAU singer's voicebank, for the phoneme band under the roll; null
    // for any other generator, which has no band.
    void setPhonemeBank (std::function<std::shared_ptr<const voice::Voicebank>()> source)
    {
        const auto shows = source != nullptr;
        phonemeBand.setBankSource (std::move (source));

        if (phonemeBand.isVisible() != shows)
        {
            phonemeBand.setVisible (shows);
            singBar.setVisible (shows);
            refreshPlayModeBar();
            resized();
        }
    }

    // What the lane under the roll can show for this generator (see
    // lanes::kindsFor). It goes back to whatever was last picked from its
    // menu, where that is on offer.
    void setLaneKinds (std::vector<lanes::Kind> kinds)
    {
        velocityLane.setKinds (std::move (kinds));
        velocityLane.setKind ((lanes::Kind) settings->getIntValue (laneKey, (int) lanes::Kind::velocity));
    }

    // The technique bar and the notes' technique marks, for an electric bass.
    void setShowsTechniques (bool shouldShow)
    {
        if (pianoRoll.showsTechniques() == shouldShow)
            return;

        pianoRoll.setShowsTechniques (shouldShow);
        techniqueBar.setVisible (shouldShow);
        refreshPlayModeBar();
        resized();
    }

    // The play-mode bar and the notes' play-mode marks, for a break slicer.
    void setShowsPlayModes (bool shouldShow)
    {
        if (pianoRoll.showsPlayModes() == shouldShow)
            return;

        pianoRoll.setShowsPlayModes (shouldShow);
        playModeBar.setVisible (shouldShow);
        refreshPlayModeBar();
        resized();
    }

    // The rows' names, for a drum generator; empty for everything else.
    void setDrumMap (std::map<int, PianoRollComponent::DrumRow> map)
    {
        const auto before = pianoRoll.getDrumPitchRange();
        pianoRoll.setDrumMap (std::move (map));

        // The window scrolls itself when it opens, which is before it has been
        // told what it is showing; a map arriving is the first moment there is
        // anything to aim at. The range only moves when the generator does, so
        // this does not fight the user's own scrolling afterwards.
        if (const auto after = pianoRoll.getDrumPitchRange(); after && after != before)
            scrollToContent();
    }

    void setPattern (std::optional<model::Pattern> newPattern)
    {
        // Retargeted to the pattern already on screen -- which the host does
        // after every sync -- there is nothing to refresh: the listener below
        // has been following its edits all along.
        if (pattern && newPattern && pattern->state == newPattern->state)
            return;

        if (pattern)
            pattern->state.removeListener (this);

        pattern = newPattern;

        if (pattern)
            pattern->state.addListener (this);

        pianoRoll.setPattern (std::move (newPattern));
        refreshFromPattern();

        // Another pattern is another place to look.
        scrollToContent();
    }

    // Open where there is something to see: on the notes when the pattern
    // has any, on a drum or slicer generator's rows when it has none, and
    // around middle C otherwise. Asked for when the window opens and whenever
    // the pattern or the generator's rows change; done as soon as the viewport
    // has its real size, which on the window's first showing comes later than
    // the ask -- and never again until the next ask, so it does not fight the
    // user's own scrolling.
    void scrollToContent()
    {
        autoScrollPending = true;
        scrollToContentIfReady();
    }

    void scrollToContentIfReady()
    {
        const auto viewHeight = viewport.getMaximumVisibleHeight();
        const auto viewWidth = viewport.getMaximumVisibleWidth();

        if (! autoScrollPending || viewHeight <= 0 || pianoRoll.getHeight() <= 0)
            return;

        autoScrollPending = false;

        const auto notes = pianoRoll.getNotes();
        const auto rowHeight = pianoRoll.getPitchRowHeight();
        std::optional<juce::Range<int>> pitches;
        auto x = 0;

        if (! notes.empty())
        {
            auto low = notes.front().getPitch(), high = low;
            auto first = notes.front().getStart();

            for (const auto& note : notes)
            {
                low = juce::jmin (low, note.getPitch());
                high = juce::jmax (high, note.getPitch());
                first = juce::jmin (first, note.getStart());
            }

            pitches = juce::Range<int> (low, high);

            // Only scrolled sideways when the first note would be off screen:
            // a pattern that starts on its downbeat opens at the start.
            const auto firstX = pianoRoll.beatToViewX (first);

            if (firstX + 40 > viewWidth)
                x = firstX - pianoRoll.beatToViewX (0.0);
        }
        else
        {
            pitches = pianoRoll.getDrumPitchRange();
        }

        int y;

        if (pitches)
        {
            const auto top = pianoRoll.pitchToViewY (pitches->getEnd());
            const auto bottom = pianoRoll.pitchToViewY (pitches->getStart()) + rowHeight;

            // A span that fits is centred. One that does not shows its top for
            // notes -- the tune is usually up there -- and its bottom for a
            // drum map, where the kick and the snare are.
            if (bottom - top <= viewHeight)
                y = (top + bottom) / 2 - viewHeight / 2;
            else
                y = notes.empty() ? bottom - viewHeight : top - rowHeight;
        }
        else
        {
            y = pianoRoll.pitchToViewY (60) - viewHeight / 2;
        }

        viewport.setViewPosition (juce::jmax (0, x), juce::jmax (0, y));
        autoScrolledTo = viewport.getViewPosition();
    }

    // The roll owns the tool keys, Backspace and the zoom keys, so it starts
    // with the keyboard rather than making the user click the grid first.
    // Only works once the window is on screen.
    void focusRoll()
    {
        pianoRoll.grabKeyboardFocus();
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (juce::Colour (0xff2a2a2f));
        g.fillRect (getLocalBounds().removeFromTop (toolbarHeight()));
        g.setColour (juce::Colour (0xff3a3a40));
        g.drawHorizontalLine (toolbarHeight() - 1, 0.0f, (float) getWidth());

        g.setColour (juce::Colour (0xff44444c));
        for (const auto& line : toolbarSeparators)
            g.fillRect (line);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        layOutToolbar();
        area.removeFromTop (toolbarHeight());
        shortcutBar.setBounds (area.removeFromBottom (ShortcutHelpBar::preferredHeight));

        if (lyricsBar.isVisible())
            lyricsBar.setBounds (area.removeFromTop (LyricsBar::preferredHeight));

        if (playModeBar.isVisible())
            playModeBar.setBounds (area.removeFromTop (PlayModeBar::preferredHeight));

        if (techniqueBar.isVisible())
            techniqueBar.setBounds (area.removeFromTop (TechniqueBar::preferredHeight));

        if (singBar.isVisible())
            singBar.setBounds (area.removeFromTop (SingBar::preferredHeight));

        // The ruler and the lane are placed by updateStrips(), which has to
        // keep them to the viewport's *visible* width; here they only reserve
        // their strips above and below it.
        area.removeFromBottom (PianoRollVelocityLane::preferredHeight);

        if (phonemeBand.isVisible())
            area.removeFromBottom (PhonemeBand::preferredHeight);

        area.removeFromTop (PianoRollRuler::preferredHeight);
        viewport.setBounds (area);
        updateStrips();

        // A window that is still being laid out -- full screen on the iPad
        // arrives a size or two after it opens -- aims again at its new size,
        // for as long as the user has not scrolled away from where it aimed.
        if (autoScrolledTo && viewport.getViewPosition() == *autoScrolledTo)
            autoScrollPending = true;

        scrollToContentIfReady();
        updateNoteBar();
        layOutZoomCorner();
    }

private:
    // The toolbar is groups of controls that belong together: the pattern,
    // the tool, the grid, quantise. What belongs to one kind of generator --
    // lyrics, a slicer's play modes, a bass's techniques -- is a strip of its
    // own under it, so this line is the same for every generator. A window
    // too narrow for it all wraps whole groups rather than cutting the last
    // ones off.
    int toolbarRows = 1;
    int toolbarHeight() const  { return toolbarRows * toolStrip::height; }

    static constexpr int separatorGap = 17;   // room for a divider between groups
    static constexpr int iconToolWidth = 30;  // a tool that is only a symbol
    juce::Array<juce::Rectangle<float>> toolbarSeparators;
    juce::Component* toolbarLead = nullptr;
    int toolbarLeadWidth = 0;

    // The zoom buttons, floating in the roll's bottom right corner, clear of
    // its scrollbars.
    struct ZoomCorner : juce::Component
    {
        void paint (juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (juce::Colour (0xeb1e1e22));
            g.fillRoundedRectangle (area, 6.0f);
            g.setColour (juce::Colour (0xff44444c));
            g.drawRoundedRectangle (area, 6.0f, 1.0f);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced (4);
            int i = 0;

            for (auto* child : getChildren())
            {
                child->setBounds (area.removeFromLeft (toolStrip::zoomWidth));

                if (++i == 2)
                    area.removeFromLeft (6);
            }
        }

        static constexpr int width = 4 * toolStrip::zoomWidth + 6 + 8;
        static constexpr int height = toolStrip::buttonHeight + 8;
    };

    ZoomCorner zoomCorner;

    void layOutZoomCorner()
    {
        const auto scrollbar = viewport.getScrollBarThickness();
        const auto view = viewport.getBounds();
        zoomCorner.setBounds (view.getRight() - scrollbar - 8 - ZoomCorner::width,
                              view.getBottom() - scrollbar - 8 - ZoomCorner::height,
                              ZoomCorner::width, ZoomCorner::height);
        zoomCorner.toFront (false);
    }

    void layOutToolbar()
    {
        struct Item { juce::Component* component; int width; int gap; };
        std::vector<std::vector<Item>> groups;

        if (toolbarLead != nullptr)
            groups.push_back ({ { toolbarLead, toolbarLeadWidth, separatorGap } });

        if (pitchToolButton.isVisible())
            groups.push_back ({ { &drawToolButton, iconToolWidth, 0 }, { &selectToolButton, iconToolWidth, 0 },
                                { &pitchToolButton, iconToolWidth, separatorGap } });
        else
            groups.push_back ({ { &drawToolButton, iconToolWidth, 0 }, { &selectToolButton, iconToolWidth, separatorGap } });
        groups.push_back ({ { &gridHeader, 32, 2 }, { &gridBox, 74, 0 }, { &snapButton, iconToolWidth, 12 } });
        groups.push_back ({ { &quantiseButton, 78, 6 } });

        const int left = 6;
        const int right = getWidth() - 6;
        // Too narrow for one line: the pattern on the first, the tools on
        // the second.
        const size_t secondLineFrom = toolbarLead != nullptr ? 1 : groups.size();

        auto widthOf = [] (const std::vector<Item>& group)
        {
            int width = 0;

            for (const auto& item : group)
                if (item.component->isVisible())
                    width += item.width + item.gap;

            return width;
        };

        int total = left;

        for (const auto& group : groups)
            total += widthOf (group);

        const bool split = total - groups.back().back().gap > right;
        int x = left;
        int row = 0;
        std::optional<int> separatorAt;   // after the group just placed, if it asks for one
        toolbarSeparators.clear();

        for (size_t i = 0; i < groups.size(); ++i)
        {
            const auto& group = groups[i];
            const auto width = widthOf (group);

            if (width == 0)
                continue;

            // The gap after a group's last control is only room to the next.
            const auto lastGap = group.back().gap;

            if (x > left && ((split && i == secondLineFrom) || x + width - lastGap > right))
            {
                x = left;
                ++row;
                separatorAt.reset();
            }

            if (separatorAt)
                toolbarSeparators.add ({ (float) *separatorAt, (float) (row * toolStrip::height + 9),
                                         1.0f, (float) (toolStrip::height - 18) });

            for (const auto& item : group)
            {
                if (! item.component->isVisible())
                    continue;

                item.component->setBounds (x, row * toolStrip::height + toolStrip::verticalPadding,
                                           item.width, toolStrip::buttonHeight);
                x += item.width + item.gap;
            }

            separatorAt.reset();

            if (lastGap == separatorGap)
                separatorAt = x - separatorGap / 2;
        }

        toolbarRows = row + 1;
    }
    static constexpr const char* snapKey = "snap";
    static constexpr const char* laneKey = "lane";
    static constexpr const char* rowZoomKey = "rowZoom";

    // Its own file rather than a second handle on the mixer's or the browser's:
    // two PropertiesFile objects on one path would each write the other's keys
    // back out stale. Same folder, so every setting the app has is in one
    // place (see EngineSetup.h).
    static std::unique_ptr<juce::PropertiesFile> createSettingsFile (te::Engine& engine)
    {
        juce::PropertiesFile::Options options;
        options.storageFormat = juce::PropertiesFile::storeAsXML;
        options.millisecondsBeforeSaving = 500;

        return std::make_unique<juce::PropertiesFile> (
            engine.getPropertyStorage().getAppPrefsFolder().getChildFile ("pianoroll.settings"),
            options);
    }

    // Keeps the ruler and the velocity lane over the part of the roll that is
    // actually on screen. Their width follows the viewport's visible area
    // rather than the whole component, so a vertical scrollbar appearing
    // cannot push either out of alignment with the grid between them.
    void updateStrips()
    {
        const auto visibleWidth = viewport.getMaximumVisibleWidth();

        ruler.setBounds (viewport.getX(), viewport.getY() - PianoRollRuler::preferredHeight,
                         visibleWidth, PianoRollRuler::preferredHeight);
        const auto bandHeight = phonemeBand.isVisible() ? PhonemeBand::preferredHeight : 0;
        phonemeBand.setBounds (viewport.getX(), viewport.getBottom(), visibleWidth, bandHeight);
        velocityLane.setBounds (viewport.getX(), viewport.getBottom() + bandHeight,
                                visibleWidth, PianoRollVelocityLane::preferredHeight);

        const auto offsetX = viewport.getViewPositionX();
        ruler.setScrollOffset (offsetX);
        velocityLane.setScrollOffset (offsetX);
        phonemeBand.setScrollOffset (offsetX);
    }

    // Opened from the toolbar button. The roll keeps the settings, so this is
    // only a way of aiming them: what it applies, Q afterwards repeats.
    void showQuantisePanel()
    {
        auto panel = std::make_unique<QuantisePanel> (pianoRoll.getQuantiseStrength(),
                                                      pianoRoll.getQuantiseSwing(),
                                                      gridBox.getText());

        panel->onApply = [safe = juce::Component::SafePointer<PianoRollContent> (this)]
                         (double strength, double swing)
        {
            if (safe == nullptr)
                return;

            safe->pianoRoll.setQuantiseSettings (strength, swing);
            safe->pianoRoll.quantiseNotes();

            // the call-out had the keyboard; the roll owns Q and Backspace
            safe->pianoRoll.grabKeyboardFocus();
        };

        juce::CallOutBox::launchAsynchronously (std::move (panel), quantiseButton.getBounds(), this);
    }

    // Opened from the toolbar button or Cmd+L, on the notes the roll says the
    // lyrics are for -- picked now, so selecting while the box is open does not
    // move them.
    void showLyricsPanel()
    {
        if (! pattern || ! lyricsBar.isVisible())
            return;

        const auto targets = pianoRoll.getLyricTargets();

        if (targets.empty())
            return;

        const auto numTargets = (int) targets.size();
        const auto selected = pianoRoll.getNumSelectedNotes();
        const auto notes = juce::String (numTargets) + (numTargets == 1 ? " note" : " notes");
        const auto whichNotes = selected >= 2 ? "the " + notes + " selected"
                              : selected == 1 ? notes + " from the selected one"
                                              : "all " + notes;

        auto panel = std::make_unique<LyricsPanel> (pianoRoll.getLyricText (targets), pianoRoll.getLyricReading(),
                                                    numTargets, whichNotes);
        const juce::Component::SafePointer<PianoRollContent> safe (this);

        panel->onPreview = [safe, targets] (const std::vector<juce::String>& lyrics)
        {
            if (safe != nullptr)
                safe->pianoRoll.setLyricPreview (targets, lyrics);
        };

        panel->onApply = [safe, targets] (const std::vector<juce::String>& lyrics)
        {
            if (safe != nullptr)
                safe->pianoRoll.applyLyrics (targets, lyrics);
        };

        panel->onClosed = [safe]
        {
            if (safe != nullptr)
            {
                safe->pianoRoll.clearLyricPreview();
                safe->pianoRoll.grabKeyboardFocus();
            }
        };

        panel->start();
        juce::CallOutBox::launchAsynchronously (std::move (panel),
                                                lyricsBar.getFieldBounds().translated (lyricsBar.getX(), lyricsBar.getY()),
                                                this);
    }

    // juce::Viewport only reports scrolling through this virtual, so the ruler
    // needs a subclass to hear about it.
    struct RollViewport : juce::Viewport
    {
        std::function<void()> onVisibleAreaChanged;

        void visibleAreaChanged (const juce::Rectangle<int>&) override
        {
            if (onVisibleAreaChanged)
                onVisibleAreaChanged();
        }
    };

    // Taken from the roll rather than restated, so the spinner and the bar
    // lines under it cannot disagree about where a bar ends.
    double getBeatsPerBar() const  { return pianoRoll.getBeatsPerBar(); }

    struct GridOption { const char* name; double beats; };
    static constexpr GridOption gridOptions[] = {
        { "1/4",   1.0 },
        { "1/8",   0.5 },
        { "1/16",  0.25 },
        { "1/32",  0.125 },
        { "1/8T",  1.0 / 3.0 },
        { "1/16T", 1.0 / 6.0 },
    };
    static constexpr int numGridOptions = (int) std::size (gridOptions);

    // Only the pattern's own properties matter here; note edits arrive on the
    // NOTE children and would just churn the toolbar text.
    void valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property) override
    {
        if (pattern && tree == pattern->state
             && (property == model::ids::name || property == model::ids::lengthBeats))
        {
            refreshFromPattern();

            if (property == model::ids::name && onPatternRenamed)
                onPatternRenamed (pattern->getName());
        }
    }

    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override         {}
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override  {}
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override          {}
    void valueTreeParentChanged (juce::ValueTree&) override                        {}

    void refreshFromPattern()
    {
        // this runs on exactly the changes the ruler and the lane care about -
        // a different pattern, or a new length - so it is where both refresh
        ruler.repaint();
        velocityLane.repaint();

        const auto hasPattern = pattern.has_value();
        quantiseButton.setEnabled (hasPattern);
        lyricsBar.setEnabledForPattern (hasPattern);
        updateLengthUnit();
        updateShortcutBar();
        refreshLyricsBar();
    }

    void refreshLyricsBar()
    {
        if (! lyricsBar.isVisible())
            return;

        const auto notes = pianoRoll.getAllNotesInSingingOrder();
        int without = 0;

        for (const auto& note : notes)
            if (note[model::ids::lyric].toString().trim().isEmpty())
                ++without;

        // Notes with no lyric read back as the singer's default; while none
        // has one there is nothing typed to show, so the prompt shows instead.
        const auto text = without == (int) notes.size() ? juce::String() : pianoRoll.getLyricText (notes);
        lyricsBar.show (text, (int) notes.size(), without);
    }

    // Says what the spinner's bars are bars *of*, and what the length is in the
    // unit the model actually stores. Bars are the natural way to nudge a
    // pattern longer, but they are a reading of a length rather than the length
    // itself: this pattern may also be placed under a signature whose bar is a
    // different number of beats, and when the song has any signature changes at
    // all the note says so rather than implying the bar count travels with it.
    void updateLengthUnit()
    {
        if (! pattern)
        {
            ruler.setLengthLabel ({});
            return;
        }

        // A length that is not a whole number of bars -- an off-bar pattern,
        // or one whose beats do not divide into the signature's bar -- is
        // given in beats alone.
        const auto beats = pattern->getLengthBeats();
        const auto bars = beats / getBeatsPerBar();
        const auto wholeBars = std::abs (bars - std::round (bars)) < 1.0e-6;
        const auto barCount = (int) std::round (bars);

        // The bars the spinner counts are the song's opening ones. If the song
        // changes signature later, this pattern may well be placed there, where
        // the same length is a different number of bars -- say so rather than
        // let the spinner imply its bar count travels with the pattern.
        const bool varies = song && songSignatureVaries (*song);

        juce::String label;

        if (wholeBars)
            label << barCount << (barCount == 1 ? " bar" : " bars") << " (" << timeSigText (pianoRoll.getGridTimeSig()) << ")  ";

        label << trimmedNumber (beats) << " beats";

        if (varies)
            label << ", bars vary";

        ruler.setLengthLabel (label);
    }

    void updateToolStrip()
    {
        const auto tool = pianoRoll.getTool();
        drawToolButton.setToggleState (tool == PianoRollComponent::Tool::draw, juce::dontSendNotification);
        selectToolButton.setToggleState (tool == PianoRollComponent::Tool::select, juce::dontSendNotification);
        pitchToolButton.setToggleState (tool == PianoRollComponent::Tool::pitch, juce::dontSendNotification);
    }

    // The help bar describes what works *here, now*: the entries change with
    // the tool, with the selection, and with a modifier the user is already
    // holding, because that modifier decides what the next drag will do.
    void updateShortcutBar()
    {
        if (! pattern)
        {
            shortcutBar.setEntries ({ { "double click", "a playlist clip to edit its pattern" } });
            return;
        }

        const auto mods = juce::ModifierKeys::getCurrentModifiers();
        const bool extending = selection::isExtendModifier (mods);
        const bool bandExtending = selection::isRubberBandExtendModifier (mods);

        // Shift is the select tool while it is held, so the bar has to say what
        // the roll would actually do, not what the toolbar is set to.
        const bool selectTool = pianoRoll.getEffectiveTool (mods) == PianoRollComponent::Tool::select;

        std::vector<ShortcutHelpBar::Entry> entries;

        // The pitch tool has gestures of its own: alt resets the line rather
        // than erasing notes, and nothing here selects, snaps or pastes.
        if (pianoRoll.singsPitch() && pianoRoll.getEffectiveTool (mods) == PianoRollComponent::Tool::pitch)
        {
            if (mods.isAltDown())
                entries.push_back ({ "drag", "back to the singer's own pitch" });
            else
                entries.push_back ({ "drag", "draw the sung pitch" });

            if (! mods.isAltDown())
                entries.push_back ({ "Alt/right-drag", "back to the singer's own" });

            entries.push_back ({ "Shift", "select tool" });
            entries.push_back ({ "D / E", "draw / select tool" });
            entries.push_back ({ "Cmd+scroll", "zoom" });
            shortcutBar.setEntries (std::move (entries));
            return;
        }

        if (mods.isAltDown())
        {
            // alt beats the tool: whichever one is active, the drag erases
            entries.push_back ({ "drag", "erase notes" });
        }
        else if (selectTool)
        {
            // Cmd is the only key that makes a band add: Shift asked for the
            // select tool, and a Shift-band starts a fresh selection.
            // Click to select and drag to move go without saying.
            if (bandExtending)
                entries.push_back ({ "drag", "add to selection" });

            if (extending)
                entries.push_back ({ "click note", "add / remove" });

            entries.push_back ({ "Cmd+drag note", "duplicate" });
        }
        else
        {
            entries.push_back ({ "click", "add note" });

            if (extending)
                entries.push_back ({ "drag note", "extend selection" });

            entries.push_back ({ "Cmd+drag note", "duplicate" });
            entries.push_back ({ "Shift", "select tool" });
        }

        // Only while the toolbar has snap on: with it off there is nothing for
        // the key to override, and listing it would suggest otherwise.
        if (pianoRoll.isSnapEnabled() && ! mods.isAltDown())
            entries.push_back ({ "Ctrl", pianoRoll.isSnapActive (mods) ? "ignore snap" : "ignoring snap" });

        const bool hasSelection = pianoRoll.getNumSelectedNotes() > 0;


        if (! lanes::isPerNote (velocityLane.getKind()))
            entries.push_back ({ "right-drag lane", "erase" });

        if (hasSelection)
        {
            entries.push_back ({ "right-click", "delete selected" });
        }

        entries.push_back ({ "Q", "quantise pattern" });

        // Listed whether or not there is anything to paste: this bar is
        // rebuilt on every selection change, so a rubber-band drag would be
        // reading the system clipboard once per mouse event to find out.
        entries.push_back ({ "Cmd+V", "paste at pointer" });

        entries.push_back ({ selectTool ? "D" : "E", selectTool ? "draw tool" : "select tool" });

        if (! mods.isAltDown())
            entries.push_back ({ "Alt+drag", "erase" });

        entries.push_back ({ "Cmd+scroll", "zoom" });

        shortcutBar.setEntries (std::move (entries));
    }

    // Under the selection while there is one, from its left edge -- where it
    // stays put while a stretch drags the right edge -- or above it where
    // there is no room below. Always inside the roll's visible area, so a
    // selection scrolled out of view still has its bar at the nearest edge.
    void updateNoteBar()
    {
        if (noteBar == nullptr)
            return;

        if (pianoRoll.getNumSelectedNotes() == 0)
        {
            noteBar->setVisible (false);
            return;
        }

        const auto width = NoteActionBar::preferredWidth;
        const auto height = NoteActionBar::preferredHeight;
        const auto view = viewport.getBounds().reduced (4);
        const auto selection = getLocalArea (&pianoRoll, pianoRoll.getSelectionBounds()).toNearestInt();
        constexpr int gap = 6;

        auto x = selection.getX();
        auto y = selection.getBottom() + gap;

        if (y + height > view.getBottom())
            y = selection.getY() - gap - height;

        x = juce::jlimit (view.getX(), juce::jmax (view.getX(), view.getRight() - width), x);
        y = juce::jlimit (view.getY(), juce::jmax (view.getY(), view.getBottom() - height), y);

        noteBar->setBounds (x, y, width, height);
        noteBar->setVisible (true);
        noteBar->toFront (false);
    }

    void refreshPlayModeBar()
    {
        if (techniqueBar.isVisible())
            techniqueBar.show (pianoRoll.getShownTechnique(), pianoRoll.getShownSlideLength(),
                               pianoRoll.getShownSlideOut(), pianoRoll.getNumSelectedNotes());

        if (playModeBar.isVisible())
            playModeBar.show (pianoRoll.getShownPlayMode(), pianoRoll.getShownRetrigger(),
                              pianoRoll.getShownBuzzPitch(), pianoRoll.getShownBuzzRamped(),
                              pianoRoll.getShownTune(), pianoRoll.getShownRollDynamics(),
                              pianoRoll.getShownRollStep(), pianoRoll.getNumSelectedNotes());

        if (singBar.isVisible())
            refreshSingBar();
    }

    // The selection's timing, and for a single note the sound it sings and
    // whether UTAU had to squeeze it against the note before -- read from the
    // band's own layout, so the bar says what the band shows.
    void refreshSingBar()
    {
        using P = model::Note::SingParam;
        SingBar::Shown shown;
        shown.timing = pianoRoll.getShownSingParam (P::preutter);
        shown.consonant = pianoRoll.getShownSingParam (P::consonant);
        shown.overlap = pianoRoll.getShownSingParam (P::overlap);
        shown.numSelected = pianoRoll.getNumSelectedNotes();

        if (const auto sole = pianoRoll.getSoleSelectedNote())
        {
            for (const auto& s : phonemeBand.layOut())
            {
                if (! s.editable || s.note.state != sole->state)
                    continue;

                shown.sings = s.label;
                const voice::utau::Timing timing { sole->getSingParam (P::consonant), sole->getSingParam (P::preutter),
                                                   sole->getSingParam (P::overlap) };
                const auto asked = voice::utau::askedEdges (s.part.entry, s.part.anchorMs, timing);
                shown.squeezed = std::abs (asked.startMs - s.part.startMs()) > 0.5
                              || std::abs (asked.overlapEndMs - (s.part.startMs() + juce::jmax (0.0, s.part.overlapMs))) > 0.5;
                break;
            }
        }

        singBar.show (shown);
    }

    juce::UndoManager& undoManager;
    std::unique_ptr<juce::PropertiesFile> settings;   // flushes itself on destruction
    std::optional<model::Pattern> pattern;
    std::optional<model::Song> song;
    TimeSigWatcher timeSigWatcher;

    juce::Label gridHeader;
    juce::ComboBox gridBox;
    IconButton snapButton { "", Icon::magnet };
    IconButton drawToolButton { "", Icon::pencil }, selectToolButton { "", Icon::select };
    IconButton pitchToolButton { "", Icon::pitchCurve };
    IconButton zoomOutButton { "", Icon::zoomOut }, zoomInButton { "", Icon::zoomIn };
    IconButton rowsShorterButton { "", Icon::rowsShorter }, rowsTallerButton { "", Icon::rowsTaller };
    juce::TextButton quantiseButton { "Quantise" };
    LyricsBar lyricsBar;
    RollViewport viewport;
    PianoRollComponent pianoRoll;
    PianoRollRuler ruler { pianoRoll };
    PianoRollVelocityLane velocityLane { pianoRoll };
    PhonemeBand phonemeBand { pianoRoll };
    ShortcutHelpBar shortcutBar;
    PlayModeBar playModeBar;
    TechniqueBar techniqueBar;
    SingBar singBar;
    std::unique_ptr<NoteActionBar> noteBar;   // the touch build only
    bool autoScrollPending = true;            // see scrollToContent
    std::optional<juce::Point<int>> autoScrolledTo;
};

} // namespace carve::app

#include "PatternLengthPanel.h"
#include "PianoRollWindow.h"
#include "KeyNames.h"
#include "Shortcuts.h"
#include "TimelineView.h"
#include "AppSettings.h"
#include "TextFit.h"
#include "PhoneLayout.h"

namespace carve::app
{

// "1 note" or "<n> notes", as the table has them (SingBar says it the same way).
static juce::String notesText (int n)
{
    return n == 1 ? TRANS ("1 note") : TRANS ("<n> notes").replace ("<n>", juce::String (n));
}

// Headers and buttons whose translation is longer than the English widen
// rather than squeeze: see TextFit.h.
using textFit::widthFor;

QuantisePanel::QuantisePanel (double strength, double swing, const juce::String& gridName)
{
    strengthHeader.setText (TRANS ("Strength"), juce::dontSendNotification);
    swingHeader.setText (TRANS ("Swing"), juce::dontSendNotification);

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

void QuantisePanel::resized()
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

LyricsPanel::LyricsPanel (const juce::String& text, voice::lyrics::Reading readingToUse, int numNotesToFill,
             const juce::String& whichNotes, int hostWidth)
    : reading (readingToUse), numNotes (numNotesToFill)
{
    header.setText (TRANS ("Lyrics for <notes>").replace ("<notes>", whichNotes), juce::dontSendNotification);
    header.setFont (uiFont (fonts::normal, juce::Font::bold));

    // The kana go in through markers: the source stays ASCII, and the
    // table's keys stay what scripts/check-translations.py can read.
    auto withKana = [] (const juce::String& marked)
    {
        return marked.replace ("<tsu>", juce::String (juce::CharPointer_UTF8 ("\xe3\x81\xa3")))
            .replace ("<nn>", juce::String (juce::CharPointer_UTF8 ("\xe3\x82\x93")))
            .replace ("<bar>", juce::String (juce::CharPointer_UTF8 ("\xe3\x83\xbc")));
    };

    hint.setText (reading == voice::lyrics::Reading::english
                      ? TRANS ("A note a syllable: a word, then + for each syllable after its first. "
                               "Hyphens count them by hand (twin-kle); [ ] puts anything on one note.")
                      : reading == voice::lyrics::Reading::korean
                          ? TRANS ("A note a syllable, in Hangul as it is written: sound changes between syllables are sung. "
                                   "- holds the syllable before it; [ ] puts anything on one note.")
                      : reading == voice::lyrics::Reading::modelled
                          ? withKana (TRANS ("A note a mora; <tsu>, <nn> and <bar> stay on the note before "
                                             "unless a space parts them. [ ] puts anything on one note."))
                          : withKana (TRANS ("A note a mora, <tsu>, <nn> and <bar> each their own. "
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

    applyButton.setTooltip (keynames::forPlatform (TRANS ("Write the lyrics to the notes (Cmd+Return)")));
    applyButton.onClick = [this] { apply(); };
    cancelButton.onClick = [this] { dismiss(); };

    for (auto* c : std::initializer_list<juce::Component*> { &header, &editor, &hint, &count, &applyButton, &cancelButton })
        addAndMakeVisible (c);

    // A phone is narrower than the panel would like to be; the call-out adds
    // its border either side.
    constexpr int callOutBorder = 20;
    setSize (juce::jlimit (240, 460, hostWidth - 2 * callOutBorder), forTouch (260, 280));
}

LyricsPanel::~LyricsPanel()
{
    if (onClosed)
        onClosed();
}

void LyricsPanel::visibilityChanged()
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

void LyricsPanel::resized()
{
    auto area = getLocalBounds().reduced (10);

    if (isTouchUi)
    {
        // The keyboard on the screen comes up over the panel's lower half, so
        // the buttons are at the top and what can be done without at the foot.
        constexpr int buttonWidth = 84;
        auto top = area.removeFromTop (touchTarget::button);
        applyButton.setBounds (top.removeFromRight (buttonWidth));
        top.removeFromRight (6);
        cancelButton.setBounds (top.removeFromRight (buttonWidth));
        top.removeFromRight (6);
        header.setBounds (top);
        area.removeFromTop (6);

        hint.setBounds (area.removeFromBottom (54));   // three lines, where it is narrow
        count.setBounds (area.removeFromBottom (24));
        editor.setBounds (area);
        return;
    }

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

bool LyricsPanel::Editor::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress (juce::KeyPress::returnKey, juce::ModifierKeys::commandModifier, 0))
    {
        if (onCommandReturn)
            onCommandReturn();

        return true;
    }

    return juce::TextEditor::keyPressed (key);
}

void LyricsPanel::textChanged()
{
    lyrics = voice::lyrics::split (editor.getText(), reading);
    const auto n = (int) lyrics.size();

    juce::String text = TRANS ("<lyrics> for <notes>")
                            .replace ("<lyrics>", (n == 1 ? TRANS ("1 lyric") : TRANS ("<n> lyrics")).replace ("<n>", juce::String (n)))
                            .replace ("<notes>", notesText (numNotes));
    auto colour = juce::Colour (0xff8a8a94);

    if (n > numNotes)
    {
        text << TRANS (": <n> left over").replace ("<n>", juce::String (n - numNotes));
        colour = juce::Colour (0xffe0a24f);
    }
    else if (n < numNotes && n > 0)
    {
        text << (numNotes - n == 1 ? TRANS (": 1 note keeps its own")
                                   : TRANS (": <n> notes keep their own").replace ("<n>", juce::String (numNotes - n)));
    }

    count.setText (text, juce::dontSendNotification);
    count.setColour (juce::Label::textColourId, colour);
    applyButton.setEnabled (n > 0);

    if (onPreview)
        onPreview (lyrics);
}

void LyricsPanel::apply()
{
    if (lyrics.empty())
        return;

    if (onApply)
        onApply (lyrics);

    dismiss();
}

void LyricsPanel::dismiss()
{
    if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
        box->dismiss();
}

LyricsBar::LyricsBar()
{
    field.onClick = [this] { if (onEdit) onEdit(); };
    field.setTooltip (shortcuts::fill (TRANS ("Lyrics (<lyrics>): type or paste a line of lyrics over the notes -- "
                                                    "the selected ones, or from the selected one on, or all of them")));
    field.setWantsKeyboardFocus (false);
    addAndMakeVisible (field);

    status.setFont (uiFont (fonts::small));
    status.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (status);
}

void LyricsBar::show (const juce::String& text, int numNotes, int numWithout)
{
    field.text = text.replace ("\n", "  /  ").trim();
    field.repaint();

    if (numNotes == 0)
    {
        status.setText (TRANS ("No notes yet"), juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    }
    else if (numWithout > 0)
    {
        status.setText ((numWithout == 1 ? TRANS ("1 note without lyrics")
                                         : TRANS ("<n> notes without lyrics")).replace ("<n>", juce::String (numWithout)), juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, juce::Colour (0xfff0b070));
    }
    else
    {
        status.setText (notesText (numNotes), juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    }

    resized();   // on a phone it is as wide as it says
}

void LyricsBar::setCompact (bool shouldBeCompact)
{
    compact = shouldBeCompact;
    field.showsKey = ! compact;
    status.setBorderSize (juce::BorderSize<int> (1, compact ? 0 : 5, 1, compact ? 0 : 5));   // to the margin
    field.repaint();
    resized();
}

void LyricsBar::paint (juce::Graphics& g)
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
    g.drawText (TRANS ("LYRICS"), badge.toNearestInt(), juce::Justification::centred, false);
}

void LyricsBar::resized()
{
    auto area = getLocalBounds().reduced (8, 4);
    area.removeFromLeft (badgeBounds().getWidth() + 8);
    status.setBounds (area.removeFromRight (compact ? widthFor (status, 0) : 170));
    area.removeFromRight (8);
    field.setBounds (area);
}

juce::Rectangle<int> LyricsBar::badgeBounds() const
{
    return { 8, 7, 58, getHeight() - 14 };
}

void LyricsBar::Field::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto area = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (juce::Colour (0xff1b1b1f));
    g.fillRoundedRectangle (area, 4.0f);
    g.setColour (juce::Colour (highlighted || down ? 0xff8a8a94 : 0xff4a4a54));
    g.drawRoundedRectangle (area, 4.0f, 1.0f);

    auto inner = getLocalBounds().reduced (8, 0);
    g.setFont (uiFont (fonts::small));
    g.setColour (juce::Colour (0xff6a6a74));

    if (showsKey)
        g.drawText (keynames::forPlatform ("Cmd+L"), inner.removeFromRight (44), juce::Justification::centredRight, false);

    const bool empty = text.isEmpty();
    g.setFont (uiFont (fonts::normal));
    g.setColour (juce::Colour (empty ? 0xff6a6a74 : 0xffe6e6ea).withMultipliedAlpha (isEnabled() ? 1.0f : 0.5f));
    g.drawText (empty ? (isTouchUi ? TRANS ("Tap to type the lyrics...") : TRANS ("Click to type the lyrics...")) : text,
                inner, juce::Justification::centredLeft, true);
}

PlayModeBar::PlayModeBar()
{
    for (auto* header : { &playHeader, &rollHeader, &tuneHeader })
    {
        header->setFont (uiFont (fonts::small));
        header->setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
        header->setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (header);
    }

    playHeader.setText (TRANS ("Play"), juce::dontSendNotification);
    rollHeader.setText (TRANS ("Roll"), juce::dontSendNotification);
    tuneHeader.setText (TRANS ("Tune"), juce::dontSendNotification);

    // Play: the modes, as the marks they leave on a note.
    const char* modeTips[] = {
        NEEDS_TRANS ("Forward: the slice as recorded"),
        NEEDS_TRANS ("Reverse: the slice backwards, from the next cut to its own"),
        NEEDS_TRANS ("Tape Stop: slowing to a halt over the note, like a tape machine losing power"),
        NEEDS_TRANS ("Fade In: rising from silence to full over the note"),
        NEEDS_TRANS ("Fade Out: falling from full to silence over the note"),
        NEEDS_TRANS ("Buzz: the slice's head restarted so fast it sounds as a note"),
    };

    for (size_t i = 0; i < modes.size(); ++i)
    {
        const auto mode = modes[i];
        auto button = std::make_unique<playmode::GlyphButton> (TRANS (modeTips[i]),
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

    buzzPitchBox.setTooltip (TRANS ("The note the buzz sounds, the same at any tempo"));
    buzzPitchBox.setWantsKeyboardFocus (false);
    buzzPitchBox.onChange = [this]
    {
        if (onBuzzPitchChosen && buzzPitchBox.getSelectedId() > 0)
            onBuzzPitchChosen (buzzPitchBox.getSelectedId());
    };
    addChildComponent (buzzPitchBox);

    buzzRampToggle.setTooltip (TRANS ("Start as a sixteenth-note roll and speed up into the note over its length"));
    buzzRampToggle.setWantsKeyboardFocus (false);
    buzzRampToggle.onClick = [this] { if (onBuzzRampChosen) onBuzzRampChosen (buzzRampToggle.getToggleState()); };
    addChildComponent (buzzRampToggle);

    // Roll: the rate, then the hairpin.
    rollBox.addItem (TRANS ("Off"), rollIdFor (0));
    const char* rollNames[] = { "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T", "1/64" };

    for (size_t i = 0; i < std::size (model::Note::retriggerDivisions); ++i)
        rollBox.addItem (rollNames[i], rollIdFor (model::Note::retriggerDivisions[i]));

    rollBox.setTooltip (TRANS ("Restart the slice at this rate for as long as the note lasts"));
    rollBox.setWantsKeyboardFocus (false);
    rollBox.onChange = [this]
    {
        if (onRetriggerChosen && rollBox.getSelectedId() > 0)
            onRetriggerChosen (rollBox.getSelectedId() - 1);
    };
    addAndMakeVisible (rollBox);

    const char* dynamicsTips[] = { NEEDS_TRANS ("Every restart as loud"), NEEDS_TRANS ("Crescendo: rising out of near silence"),
                                   NEEDS_TRANS ("Decrescendo: dying away") };

    for (size_t i = 0; i < dynamics.size(); ++i)
    {
        const auto shape = dynamics[i];
        auto button = std::make_unique<playmode::GlyphButton> (TRANS (dynamicsTips[i]),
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
    rollStepSlider.setTooltip (TRANS ("Each restart this many semitones higher (or lower) than the one before, "
                                      "so the roll climbs as it goes. Double-click for none"));
    rollStepSlider.onValueChange = [this]
    {
        if (! updating && onRollStepChosen)
            onRollStepChosen (juce::roundToInt (rollStepSlider.getValue()));
    };
    addChildComponent (rollStepSlider);

    // Tune: a stepper, double-click for none.
    styleSemitoneStepper (tuneSlider, model::Note::maxTune);
    tuneSlider.setTooltip (TRANS ("This note's slice higher or lower, in semitones -- faster or slower, as a sampler "
                                  "would. Double-click for none"));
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

    resetButton.setTooltip (TRANS ("Back to a plain note: forward, no roll, no tune"));
    resetButton.setWantsKeyboardFocus (false);
    resetButton.onClick = [this] { if (onReset) onReset(); };
    addAndMakeVisible (resetButton);
}

void PlayModeBar::show (std::optional<Mode> mode, std::optional<int> retrigger, std::optional<int> buzzPitch,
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

    target.setText (numSelected == 0 ? TRANS ("next note") : notesText (numSelected), juce::dontSendNotification);

    // Only what the choice above it makes meaningful.
    showsBuzzOptions = mode && *mode == Mode::buzz;
    showsDynamics = ! retrigger || *retrigger != 0;

    for (auto& button : modeButtons)
        button->repaint();   // the buzz mark follows the ramp

    resized();
}

void PlayModeBar::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff26262b));

    // A rule between the groups.
    g.setColour (juce::Colour (0xff3a3a40));

    for (auto x : dividers)
        g.drawVerticalLine (x, 6.0f, (float) getHeight() - 6.0f);
}

void PlayModeBar::resized()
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
    target.setBounds (area.removeFromRight (widthFor (target, 64)));

    playHeader.setBounds (area.removeFromLeft (widthFor (playHeader, 30)));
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
    rollHeader.setBounds (area.removeFromLeft (widthFor (rollHeader, 28)));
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
    tuneHeader.setBounds (area.removeFromLeft (widthFor (tuneHeader, 30)));
    area.removeFromLeft (6);
    tuneSlider.setBounds (area.removeFromLeft (84));

    repaint();
}

void PlayModeBar::styleSemitoneStepper (juce::Slider& slider, int range)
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
}

void PlayModeBar::styleSegment (juce::Button& button, size_t index, size_t count)
{
    setAccentColour (button, juce::TextButton::buttonOnColourId, palette::strongAccent);
    setAccentColour (button, juce::TextButton::textColourOnId, palette::onStrongAccent);
    button.setConnectedEdges ((index > 0 ? juce::Button::ConnectedOnLeft : 0)
                              | (index + 1 < count ? juce::Button::ConnectedOnRight : 0));
}

// model::Note::getTechniqueName's words, which the technique buttons show
// through TRANS: marked here so scripts/check-translations.py counts their
// table entries as used.
[[maybe_unused]] static constexpr const char* techniqueNames[] {
    NEEDS_TRANS ("Auto"), NEEDS_TRANS ("Pluck"), NEEDS_TRANS ("Hammer"), NEEDS_TRANS ("Slide")
};

TechniqueBar::TechniqueBar()
{
    header.setFont (uiFont (fonts::small));
    header.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
    header.setText (TRANS ("Into the note"), juce::dontSendNotification);
    addAndMakeVisible (header);

    const char* tips[] = {
        NEEDS_TRANS ("Auto: plucked, unless it starts over a held note -- then as the bass's Left Hand setting says"),
        NEEDS_TRANS ("Pluck: plucked afresh, even over a held note"),
        NEEDS_TRANS ("Hammer: from the note before without plucking -- a hammer-on going up, a pull-off going down"),
        NEEDS_TRANS ("Slide: slid to from the note before, through the frets in between, landing on this note's beat"),
    };

    for (size_t i = 0; i < techniques.size(); ++i)
    {
        auto& b = buttons[i];
        b.setButtonText (TRANS (model::Note::getTechniqueName (techniques[i])));
        b.setTooltip (TRANS (tips[i]));
        b.setClickingTogglesState (false);
        b.setWantsKeyboardFocus (false);
        setAccentColour (b, juce::TextButton::buttonOnColourId, palette::accent);
        setAccentColour (b, juce::TextButton::textColourOnId, palette::onAccent);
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
        lengthBox.addItem (TRANS ("<length> slide").replace ("<length>", names[i]), lengthIdFor (model::Note::slideLengths[i]));

    lengthBox.setTooltip (TRANS ("How long before this note's beat the slide leaves the note before"));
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
    outHeader.setText (TRANS ("Out"), juce::dontSendNotification);
    addAndMakeVisible (outHeader);

    outBox.addItem (TRANS ("Stay"), outIdFor (0.0));
    outBox.addSeparator();

    for (const auto sign : { -1.0, 1.0 })
        for (size_t i = 0; i < std::size (model::Note::slideLengths); ++i)
            outBox.addItem ((sign < 0.0 ? TRANS ("Slide down <length>") : TRANS ("Slide up <length>")).replace ("<length>", names[i]),
                            outIdFor (sign * model::Note::slideLengths[i]));

    outBox.setTooltip (TRANS ("Slide off the end of the note into nothing, over its last this-much. "
                              "How far is the bass's Out Frets"));
    outBox.setWantsKeyboardFocus (false);
    outBox.onChange = [this]
    {
        if (! updating && onSlideOutChosen && outBox.getSelectedId() > 0)
            onSlideOutChosen ((outBox.getSelectedId() - outIdFor (0.0)) / 1000.0);
    };
    addAndMakeVisible (outBox);
}

void TechniqueBar::show (std::optional<Technique> technique, std::optional<double> slideLength,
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

    target.setText (numSelected == 0 ? TRANS ("next note") : notesText (numSelected), juce::dontSendNotification);
}

void TechniqueBar::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff26262b));
}

void TechniqueBar::resized()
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

NoteActionBar::NoteActionBar (PianoRollComponent& rollToEdit)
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

    // Dragged instead of tapped, the copy follows the finger and the
    // originals stay where they were, as a ⌘-drag does with a mouse.
    duplicateButton.onDragStart = [this]
    {
        roll.beginHandleGesture();
        roll.duplicateSelectionForHandle();
    };
    duplicateButton.onDrag = moveHandle.onDrag;
    duplicateButton.onEnd = [this] { roll.endHandleGesture(); };
    copyButton.onTap = [this]
    {
        if (roll.copySelection() && onCopied)
            onCopied();
    };

    // Copied first and deleted only once it is on the clipboard; the bar
    // goes with the notes.
    cutButton.onTap = [this]
    {
        const auto copied = onCopied;
        const bool hadNotes = roll.getNumSelectedNotes() > 0;
        roll.cutSelection();

        if (hadNotes && copied)
            copied();
    };

    deleteButton.onTap = [this] { roll.deleteSelectedNotes(); };
    doneButton.onTap = [this] { roll.deselectAll(); };

    moveHandle.setTitle (TRANS ("Move"));
    stretchHandle.setTitle (TRANS ("Length"));
    duplicateButton.setTitle (TRANS ("Duplicate"));
    copyButton.setTitle (TRANS ("Copy"));
    cutButton.setTitle (TRANS ("Cut"));
    deleteButton.setTitle (TRANS ("Delete"));
    doneButton.setTitle (TRANS ("Deselect"));

    for (auto* c : { &moveHandle, &stretchHandle, &duplicateButton, &copyButton, &cutButton, &deleteButton, &doneButton })
        addAndMakeVisible (*c);
}

void NoteActionBar::resized()
{
    actionbar::layOut (getLocalBounds(), { &moveHandle, &stretchHandle, &duplicateButton, &copyButton, &cutButton,
                                           &deleteButton, &doneButton });
}

void NoteActionBar::paint (juce::Graphics& g)
{
    actionbar::paintBackground (g, getLocalBounds(), doneButton);
}

PianoRollContent::PianoRollContent (juce::UndoManager& um)
    : undoManager (um), settings (createSettingsFile()), pianoRoll (um)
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

    ruler.onLengthTapped = [this] (juce::Rectangle<int> handle) { showLengthPanel (getLocalArea (&ruler, handle)); };

    gridHeader.setFont (uiFont (fonts::small));
    gridHeader.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
    gridHeader.setText (TRANS ("Grid"), juce::dontSendNotification);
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
    snapButton.setTooltip (TRANS ("Snap to the grid (hold <snapKey> to ignore it)"));
    snapButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    setAccentColour (snapButton, juce::TextButton::buttonOnColourId, palette::strongAccent);
    setAccentColour (snapButton, juce::TextButton::textColourOnId, palette::onStrongAccent);
    snapButton.setWantsKeyboardFocus (false);
    snapButton.setToggleState (pianoRoll.isSnapEnabled(), juce::dontSendNotification);
    snapButton.onClick = [this]
    {
        pianoRoll.setSnapEnabled (snapButton.getToggleState());
        settings->setValue (snapKey, snapButton.getToggleState());
        updateShortcutBar();   // the override key only means something while snap is on
    };

    drawToolButton.setTooltip (isTouchUi ? TRANS ("Pen: tap to add a note")
                                         : TRANS ("Draw (<drawTool>): click empty grid to add a note"));
    selectToolButton.setTooltip (isTouchUi ? TRANS ("Select: drag across what to select")
                                           : TRANS ("Select (<selectTool>): rubber-band notes, then move or delete them"));
    pitchToolButton.setTooltip (TRANS ("Pitch (<pitchTool>): draw the line the singer sings over the notes; "
                                       "right-drag puts it back to the singer's own"));
    zoomOutButton.setTooltip (keynames::forPlatform (TRANS ("Zoom out (<zoomOut> key, or cmd-scroll)")));
    zoomInButton.setTooltip (keynames::forPlatform (TRANS ("Zoom in (<zoomIn> key, or cmd-scroll)")));
    rowsShorterButton.setTooltip (TRANS ("Shorter rows (<rowsShorter>)"));
    rowsTallerButton.setTooltip (TRANS ("Taller rows (<rowsTaller>)"));
    quantiseButton.setTooltip (TRANS ("Quantise (<quantise>): pull the selected notes' starts onto the grid, or the whole pattern's when nothing is selected, with swing"));

    quantiseButton.setWantsKeyboardFocus (false);
    quantiseButton.onClick = [this] { showQuantisePanel(); };

    lyricsBar.onEdit = [this] { showLyricsPanel(); };
    pianoRoll.onLyricsRequested = [this] { showLyricsPanel(); };

    for (auto* b : { &drawToolButton, &selectToolButton, &pitchToolButton, &laneButton, &zoomOutButton, &zoomInButton,
                     &rowsShorterButton, &rowsTallerButton })
    {
        setAccentColour (*b, juce::TextButton::buttonOnColourId, palette::strongAccent);
        setAccentColour (*b, juce::TextButton::textColourOnId, palette::onStrongAccent);
        // Buttons never take focus themselves: the roll owns the tool keys
        // and Backspace, and clicking one must not steal the keyboard.
        b->setWantsKeyboardFocus (false);
    }

    drawToolButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    selectToolButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    // The touch build's eraser, beside the tools.
    latchedKeys.addTo (*this);
    latchedKeys.onChanged = [this] (juce::ModifierKeys mods)
    {
        pianoRoll.setTouchModifiers (mods);
        pianoRoll.grabKeyboardFocus();
    };

    zoomOutButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    zoomInButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    rowsShorterButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    rowsTallerButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    drawToolButton.onClick = [this] { pickTool (PianoRollComponent::Tool::draw); };
    selectToolButton.onClick = [this] { pickTool (PianoRollComponent::Tool::select); };
    pitchToolButton.onClick = [this] { pickTool (PianoRollComponent::Tool::pitch); };
    pitchToolButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    pianoRoll.onFingerNews = [this] (const juce::String& news) { showHint (news); };
    addChildComponent (pitchToolButton);

    laneButton.setClickingTogglesState (true);
    laneButton.setTooltip (TRANS ("Velocity and the notes' other values"));
    laneButton.onClick = [this] { setLaneShown (laneButton.getToggleState()); };
    addChildComponent (laneButton);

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

    pianoRoll.onRowZoomChanged = [this] { settings->setValue (rowZoomKey, pianoRoll.getRowZoom()); };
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
    singBar.onColourChosen = [this] (const std::optional<juce::String>& name)
    {
        pianoRoll.setSingColour (name);
        refreshSingBar();
        phonemeBand.repaint();
        pianoRoll.repaint();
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

    addChildComponent (phonemeBand);   // a UTAU singer's and the modelled English one's: setPhonemeBank, setModelledPhonemes

    // Zoom is a corner of the roll rather than a place in the toolbar:
    // it is reached for now and then, and Cmd-scroll does it anyway.
    for (auto* b : { &zoomOutButton, &zoomInButton, &rowsShorterButton, &rowsTallerButton })
        zoomCorner.addAndMakeVisible (b);

    addAndMakeVisible (zoomCorner);
    addChildComponent (lyricsBar);

    if (isTouchUi)
    {
        noteBar = std::make_unique<NoteActionBar> (pianoRoll);
        noteBar->onCopied = [this]
        {
            showHint (TRANS ("Copied. The paste button pastes at the playhead"));
        };
        addChildComponent (*noteBar);

        // The paste half of the bar's copy: the notes go on the playhead,
        // which a tap on the ruler puts anywhere. (The menu of a finger
        // held on empty grid pastes where that is.)
        pasteButton.setTooltip (TRANS ("Paste at the playhead"));
        pasteButton.setTitle (TRANS ("Paste"));
        pasteButton.setWantsKeyboardFocus (false);
        pasteButton.onClick = [this]
        {
            if (! pianoRoll.pasteAtPlayhead())
                showHint (TRANS ("No copied notes"));
            else
                hideHint();
        };
        addAndMakeVisible (pasteButton);
    }

    addChildComponent (hint);

    updateToolStrip();
    refreshFromPattern();
}

PianoRollContent::~PianoRollContent()
{
    if (pattern)
        pattern->state.removeListener (this);
}

void PianoRollContent::setToolbarLead (juce::Component* lead, int width)
{
    toolbarLead = lead;
    toolbarLeadWidth = width;

    if (lead != nullptr)
        addAndMakeVisible (lead);

    resized();
}

void PianoRollContent::setPlayheadBeat (std::optional<double> beat, bool follow)
{
    pianoRoll.setPlayheadBeat (beat);

    // The key column scrolls away with the notes, so nothing is pinned.
    followPlayheadIn (viewport, playheadFollower, follow,
                      beat ? std::optional<int> (pianoRoll.beatToViewX (*beat)) : std::nullopt, 0);
}

void PianoRollContent::setHistoryCallbacks (std::function<void()> undo, std::function<void()> redo)
{
    pianoRoll.onUndo = std::move (undo);
    pianoRoll.onRedo = std::move (redo);
}

void PianoRollContent::setPreviewNoteCallback (std::function<void (int, int)> callback)
{
    pianoRoll.onPreviewNote = std::move (callback);
}

void PianoRollContent::setSong (model::Song newSong)
{
    song = newSong;
    timeSigWatcher.setSong (song->state);
    pianoRoll.setSong (std::move (newSong));
    refreshFromPattern();
}

void PianoRollContent::setSingingVoice (std::function<std::optional<PianoRollComponent::SingingVoice>()> getter)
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

void PianoRollContent::setShowsLyrics (bool shouldShow)
{
    pianoRoll.setShowsLyrics (shouldShow);

    if (lyricsBar.isVisible() != shouldShow)
    {
        lyricsBar.setVisible (shouldShow);
        refreshLyricsBar();
        resized();
    }
}

void PianoRollContent::setLyricReading (voice::lyrics::Reading reading)
{
    pianoRoll.setLyricReading (reading);
}

void PianoRollContent::setLyricCheck (PianoRollComponent::LyricCheck check)
{
    pianoRoll.setLyricCheck (std::move (check));
}

void PianoRollContent::setPhonemeBank (std::function<std::shared_ptr<const voice::Voicebank>()> source,
                                       std::function<juce::String()> voiceColour)
{
    phonemeBand.setBankSource (std::move (source), std::move (voiceColour));
    updatePhonemeStrips();

    // The voice colours to choose from are the bank's, and the one shown for a
    // note with none of its own the generator's.
    if (singBar.isVisible())
        refreshSingBar();
}

void PianoRollContent::setModelledPhonemes (std::function<std::optional<PhonemeBand::ModelledVoice>()> source)
{
    phonemeBand.setModelledSource (std::move (source));
    updatePhonemeStrips();
}

void PianoRollContent::updatePhonemeStrips()
{
    const auto band = ! compact && (phonemeBand.hasBankSource() || phonemeBand.hasModelledSource());
    const auto bar = ! compact && phonemeBand.hasBankSource();

    if (phonemeBand.isVisible() != band || singBar.isVisible() != bar)
    {
        phonemeBand.setVisible (band);
        singBar.setVisible (bar);
        refreshPlayModeBar();
        resized();
    }
}

void PianoRollContent::setCompact (bool shouldBeCompact)
{
    if (compact == shouldBeCompact)
        return;

    compact = shouldBeCompact;
    laneButton.setVisible (compact);
    velocityLane.setVisible (! compact || laneButton.getToggleState());
    zoomCorner.setVisible (! compact);   // two fingers do it
    lyricsBar.setCompact (compact);
    gridHeader.setVisible (! compact);
    quantiseButton.setVisible (! compact);
    updatePhonemeStrips();
    updateLengthUnit();
    resized();
}

void PianoRollContent::setLaneShown (bool shouldShow)
{
    laneButton.setToggleState (shouldShow, juce::dontSendNotification);
    velocityLane.setVisible (! compact || shouldShow);
    resized();
}

void PianoRollContent::setLaneKinds (std::vector<lanes::Kind> kinds)
{
    velocityLane.setKinds (std::move (kinds));
    velocityLane.setKind ((lanes::Kind) settings->getIntValue (laneKey, (int) lanes::Kind::velocity));
}

void PianoRollContent::setShowsTechniques (bool shouldShow)
{
    if (pianoRoll.showsTechniques() == shouldShow)
        return;

    pianoRoll.setShowsTechniques (shouldShow);
    techniqueBar.setVisible (shouldShow);
    refreshPlayModeBar();
    resized();
}

void PianoRollContent::setShowsPlayModes (bool shouldShow)
{
    if (pianoRoll.showsPlayModes() == shouldShow)
        return;

    pianoRoll.setShowsPlayModes (shouldShow);
    playModeBar.setVisible (shouldShow);
    refreshPlayModeBar();
    resized();
}

void PianoRollContent::setDrumMap (std::map<int, PianoRollComponent::DrumRow> map)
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

void PianoRollContent::setPattern (std::optional<model::Pattern> newPattern)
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

void PianoRollContent::scrollToContent()
{
    autoScrollPending = true;
    scrollToContentIfReady();
}

void PianoRollContent::scrollToContentIfReady()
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

void PianoRollContent::focusRoll()
{
    pianoRoll.grabKeyboardFocus();
}

void PianoRollContent::paint (juce::Graphics& g)
{
    g.setColour (juce::Colour (0xff2a2a2f));
    g.fillRect (getLocalBounds().removeFromTop (toolbarHeight()));
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine (toolbarHeight() - 1, 0.0f, (float) getWidth());

    g.setColour (juce::Colour (0xff44444c));
    for (const auto& line : toolbarSeparators)
        g.fillRect (line);
}

void PianoRollContent::resized()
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
    area.removeFromBottom (laneHeight());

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
    layOutHint();
}

void PianoRollContent::Hint::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (juce::Colour (0xf0222226));
    g.fillRoundedRectangle (area, 8.0f);
    g.setColour (palette::strongAccent());
    g.drawRoundedRectangle (area, 8.0f, 1.0f);
    g.setColour (juce::Colour (0xffe8e8ee));
    g.setFont (uiFont (fonts::normal));
    g.drawFittedText (text, getLocalBounds().reduced (12, 2), juce::Justification::centred, 2);
}

void PianoRollContent::showHint (const juce::String& text)
{
    hint.text = text;
    hint.repaint();
    layOutHint();
    hint.setVisible (true);
    hint.toFront (false);

    const auto token = ++hintToken;

    juce::Timer::callAfterDelay (4000, [safe = juce::Component::SafePointer<PianoRollContent> (this), token]
    {
        // Not a later hint's showing.
        if (safe != nullptr && safe->hintToken == token)
            safe->hideHint();
    });
}

void PianoRollContent::hideHint()
{
    ++hintToken;
    hint.setVisible (false);
}

void PianoRollContent::layOutHint()
{
    // Across the top of the grid, clear of the keyboard down its left edge,
    // where a finger looking for the place to tap is not.
    const auto view = viewport.getBounds().reduced (8);
    const auto keyboard = juce::jmin (view.getWidth() / 3, 60);
    const auto width = juce::jmin (view.getWidth() - keyboard, 520);
    hint.setBounds (view.getX() + keyboard + (view.getWidth() - keyboard - width) / 2, view.getY(),
                         juce::jmax (0, width), touchTarget::button);
}

void PianoRollContent::ZoomCorner::paint (juce::Graphics& g)
{
    // A dark backing alone, so the buttons read over the notes under them.
    // No outline of its own: the buttons have theirs, and a frame round
    // framed buttons was one border too many.
    const auto area = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (juce::Colour (0xeb1e1e22));
    g.fillRoundedRectangle (area, 6.0f);
}

void PianoRollContent::ZoomCorner::resized()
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

void PianoRollContent::layOutZoomCorner()
{
    const auto scrollbar = viewport.getScrollBarThickness();
    const auto view = viewport.getBounds();
    zoomCorner.setBounds (view.getRight() - scrollbar - 8 - ZoomCorner::width,
                          view.getBottom() - scrollbar - 8 - ZoomCorner::height,
                          ZoomCorner::width, ZoomCorner::height);
    zoomCorner.toFront (false);
}

// Two rows from one margin to the other, with one gap between any two things
// that are not joined: the pattern takes what the grid leaves it, and the lane's
// button closes the second row under the grid's.
void PianoRollContent::layOutToolbarForPhone()
{
    toolbarSeparators.clear();
    toolbarRows = toolbarLead != nullptr ? 2 : 1;

    auto rowArea = [this] (int row)
    {
        return juce::Rectangle<int> (0, row * toolStrip::height + toolStrip::verticalPadding, getWidth(), toolStrip::buttonHeight)
                   .reduced (PhoneLayout::margin, 0);
    };

    auto first = rowArea (0);

    if (toolbarLead != nullptr)
    {
        snapButton.setBounds (first.removeFromRight (iconToolWidth));
        gridBox.setBounds (first.removeFromRight (74));
        first.removeFromRight (PhoneLayout::gap);
        toolbarLead->setBounds (first);
    }

    auto tools = rowArea (toolbarRows - 1);
    laneButton.setBounds (tools.removeFromRight (iconToolWidth));

    for (auto* button : std::initializer_list<juce::Component*> { &drawToolButton, &selectToolButton, &pitchToolButton })
        if (button->isVisible())
            button->setBounds (tools.removeFromLeft (iconToolWidth));

    for (auto* button : std::initializer_list<juce::Component*> { &latchedKeys.erase, &pasteButton })
        if (button->isVisible())
        {
            tools.removeFromLeft (PhoneLayout::gap);
            button->setBounds (tools.removeFromLeft (iconToolWidth));
        }
}

void PianoRollContent::layOutToolbar()
{
    if (compact)
    {
        layOutToolbarForPhone();
        return;
    }

    struct Item { juce::Component* component; int width; int gap; };
    std::vector<std::vector<Item>> groups;

    if (toolbarLead != nullptr)
        groups.push_back ({ { toolbarLead, toolbarLeadWidth, separatorGap } });

    if (pitchToolButton.isVisible())
        groups.push_back ({ { &drawToolButton, iconToolWidth, 0 }, { &selectToolButton, iconToolWidth, 0 },
                            { &pitchToolButton, iconToolWidth, separatorGap } });
    else
        groups.push_back ({ { &drawToolButton, iconToolWidth, 0 }, { &selectToolButton, iconToolWidth, separatorGap } });
    groups.push_back ({ { &latchedKeys.erase, iconToolWidth, 6 }, { &pasteButton, iconToolWidth, separatorGap } });
    groups.push_back ({ { &gridHeader, widthFor (gridHeader, 32), 2 }, { &gridBox, 74, 0 }, { &snapButton, iconToolWidth, 12 } });
    groups.push_back ({ { &quantiseButton, widthFor (quantiseButton, 78, toolStrip::buttonHeight), 6 } });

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

std::unique_ptr<juce::PropertiesFile> PianoRollContent::createSettingsFile()
{
    juce::PropertiesFile::Options options;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    options.millisecondsBeforeSaving = 500;

    return std::make_unique<juce::PropertiesFile> (
        AppSettings::getFolder().getChildFile ("pianoroll.settings"),
        options);
}

void PianoRollContent::updateStrips()
{
    const auto visibleWidth = viewport.getMaximumVisibleWidth();

    ruler.setBounds (viewport.getX(), viewport.getY() - PianoRollRuler::preferredHeight,
                     visibleWidth, PianoRollRuler::preferredHeight);
    const auto bandHeight = phonemeBand.isVisible() ? PhonemeBand::preferredHeight : 0;
    phonemeBand.setBounds (viewport.getX(), viewport.getBottom(), visibleWidth, bandHeight);
    velocityLane.setBounds (viewport.getX(), viewport.getBottom() + bandHeight,
                            visibleWidth, laneHeight());

    const auto offsetX = viewport.getViewPositionX();
    ruler.setScrollOffset (offsetX);
    velocityLane.setScrollOffset (offsetX);
    phonemeBand.setScrollOffset (offsetX);
}

void PianoRollContent::showQuantisePanel()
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

void PianoRollContent::showLyricsPanel()
{
    if (! pattern || ! lyricsBar.isVisible())
        return;

    const auto targets = pianoRoll.getLyricTargets();

    if (targets.empty())
        return;

    const auto numTargets = (int) targets.size();
    const auto selected = pianoRoll.getNumSelectedNotes();
    const bool isAll = targets.size() == pianoRoll.getAllNotesInSingingOrder().size();
    const auto whichNotes = (selected >= 2 ? TRANS ("the <notes> selected")
                             : isAll       ? TRANS ("all <notes>")
                                           : TRANS ("<notes> from the selected one")).replace ("<notes>", notesText (numTargets));

    auto panel = std::make_unique<LyricsPanel> (pianoRoll.getLyricText (targets), pianoRoll.getLyricReading(),
                                                numTargets, whichNotes, getWidth());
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

void PianoRollContent::RollViewport::visibleAreaChanged (const juce::Rectangle<int>&)
{
    if (onVisibleAreaChanged)
        onVisibleAreaChanged();
}

void PianoRollContent::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    if (pattern && tree == pattern->state
         && (property == model::ids::name || property == model::ids::lengthBeats))
    {
        refreshFromPattern();

        if (property == model::ids::name && onPatternRenamed)
            onPatternRenamed (pattern->getName());
    }
}

void PianoRollContent::refreshFromPattern()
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

void PianoRollContent::refreshLyricsBar()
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

void PianoRollContent::updateLengthUnit()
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
        label << (barCount == 1 ? TRANS ("<n> bar") : TRANS ("<n> bars")).replace ("<n>", juce::String (barCount))
              << " (" << timeSigText (pianoRoll.getGridTimeSig()) << ")  ";

    label << TRANS ("<n> beats").replace ("<n>", trimmedNumber (beats));

    if (varies)
        label << TRANS (", bars vary");

    // A phone has room for the bars alone.
    if (compact && wholeBars)
        label = (barCount == 1 ? TRANS ("<n> bar") : TRANS ("<n> bars")).replace ("<n>", juce::String (barCount));

    ruler.setLengthLabel (label);

    if (isTouchUi)
        pianoRoll.setEndRoom ((int) std::ceil (ruler.getLengthHandleWidth()) + 8);
}

void PianoRollContent::pickTool (PianoRollComponent::Tool tool)
{
    // Picking a tool puts the eraser away: it is what the next drag is to do.
    latchedKeys.release();
    pianoRoll.setTouchModifiers ({});
    pianoRoll.setTool (tool);
}

void PianoRollContent::pencilTapped (PencilTapTarget::Does does)
{
    using Tool = PianoRollComponent::Tool;
    using TapDoes = PencilTapTarget::Does;

    if (does == TapDoes::undo && pianoRoll.onUndo)
        pianoRoll.onUndo();
    else if (does == TapDoes::swapEraser)
        latchedKeys.toggleEraser();
    else if (does == TapDoes::swapTools)
        pickTool (pianoRoll.getTool() == Tool::select ? Tool::draw : Tool::select);   // from the pitch tool too
}

void PianoRollContent::showLengthPanel (std::optional<juce::Rectangle<int>> pointAt)
{
    if (! pattern)
        return;

    const juce::Component::SafePointer<PianoRollContent> safe (this);

    auto panel = std::make_unique<PatternLengthPanel> (
        [safe] { return safe != nullptr && safe->pattern ? safe->pattern->getLengthBeats() / safe->getBeatsPerBar() : 0.0; },
        [safe] (double bars)
        {
            if (safe == nullptr || ! safe->pattern)
                return;

            // As the handle does it: notes past a shorter end stay in the pattern.
            safe->undoManager.beginNewTransaction();
            safe->pattern->setLengthBeats (bars * safe->getBeatsPerBar(), &safe->undoManager);
        });

    juce::CallOutBox::launchAsynchronously (std::move (panel), pointAt.value_or (getLocalBounds().withHeight (toolbarHeight())), this);
}

void PianoRollContent::updateToolStrip()
{
    const auto tool = pianoRoll.getTool();
    drawToolButton.setToggleState (tool == PianoRollComponent::Tool::draw, juce::dontSendNotification);
    selectToolButton.setToggleState (tool == PianoRollComponent::Tool::select, juce::dontSendNotification);
    pitchToolButton.setToggleState (tool == PianoRollComponent::Tool::pitch, juce::dontSendNotification);
}

void PianoRollContent::updateShortcutBar()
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

    // The pitch tool has gestures of its own: the erase gesture resets the
    // line rather than erasing notes, and nothing here selects, snaps or
    // pastes.
    if (pianoRoll.singsPitch() && pianoRoll.getEffectiveTool (mods) == PianoRollComponent::Tool::pitch)
    {
        entries.push_back ({ "drag", "draw the sung pitch" });
        entries.push_back ({ "right-drag", "back to the singer's own" });

        entries.push_back ({ "<selectKey>", "select tool" });
        entries.push_back ({ "<drawTool> / <selectTool>", "draw / select tool" });
        entries.push_back ({ "Cmd+scroll", "zoom" });
        entries.push_back ({ "<zoomOut> / <zoomIn>", "zoom" });
        entries.push_back ({ "<scrollLeft> / <scrollRight>", "scroll" });
        shortcutBar.setEntries (std::move (entries));
        return;
    }

    if (isTouchUi)
    {
        entries = ShortcutHelpBar::fingerEntries (pianoRoll.getTool() == PianoRollComponent::Tool::select);

        if (pianoRoll.takesLyrics())
            entries.push_back ({ "double click", "type a lyric" });

        shortcutBar.setEntries (std::move (entries));
        return;
    }

    if (selectTool)
    {
        // Cmd is the only key that makes a band add: Shift asked for the
        // select tool, and a Shift-band starts a fresh selection.
        // Click to select and drag to move go without saying.
        if (bandExtending)
            entries.push_back ({ "drag", "add to selection" });

        if (extending)
            entries.push_back ({ "click note", "add / remove" });

        entries.push_back ({ "<copyKey>+drag note", "duplicate" });
    }
    else
    {
        entries.push_back ({ "click", "add note" });

        if (extending)
            entries.push_back ({ "drag note", "extend selection" });

        entries.push_back ({ "<copyKey>+drag note", "duplicate" });
        entries.push_back ({ "<selectKey>", "select tool" });
    }

    const bool hasSelection = pianoRoll.getNumSelectedNotes() > 0;

    // Copy and paste straight after what the tool does: what they do across
    // patterns -- a phrase copied here pastes into any other generator's
    // piano roll -- is not something the toolbar shows, so this line is
    // where it is found, and the bar drops what no longer fits from the right.
    if (hasSelection)
        entries.push_back ({ "Cmd+C / Cmd+X", "copy / cut to any Pattern" });

    // Listed whether or not there is anything to paste: this bar is
    // rebuilt on every selection change, so a rubber-band drag would be
    // reading the system clipboard once per mouse event to find out.
    entries.push_back ({ "Cmd+V", "paste at pointer" });

    // Only while the toolbar has snap on: with it off there is nothing for
    // the key to override, and listing it would suggest otherwise.
    if (pianoRoll.isSnapEnabled())
        entries.push_back ({ "<snapKey>", pianoRoll.isSnapActive (mods) ? "ignore snap" : "ignoring snap" });

    if (! lanes::isPerNote (velocityLane.getKind()))
        entries.push_back ({ "right-drag lane", "erase" });

    if (hasSelection)
    {
        entries.push_back ({ "right-click", "delete selected" });
        entries.push_back ({ "arrow keys", "transpose / nudge" });
    }

    entries.push_back ({ "<quantise>", hasSelection ? "quantise selection" : "quantise pattern" });

    entries.push_back ({ selectTool ? "<drawTool>" : "<selectTool>", selectTool ? "draw tool" : "select tool" });

    entries.push_back ({ "right-drag", "erase" });

    entries.push_back ({ "Cmd+scroll", "zoom" });
    entries.push_back ({ "<zoomOut> / <zoomIn>", "zoom" });
    entries.push_back ({ "<scrollLeft> / <scrollRight>", "scroll" });

    shortcutBar.setEntries (std::move (entries));
}

void PianoRollContent::updateNoteBar()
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

void PianoRollContent::refreshPlayModeBar()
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

void PianoRollContent::refreshSingBar()
{
    using P = model::Note::SingParam;
    SingBar::Shown shown;
    shown.timing = pianoRoll.getShownSingParam (P::preutter);
    shown.consonant = pianoRoll.getShownSingParam (P::consonant);
    shown.overlap = pianoRoll.getShownSingParam (P::overlap);
    shown.numSelected = pianoRoll.getNumSelectedNotes();
    shown.colour = pianoRoll.getShownSingColour();
    shown.voiceColour = phonemeBand.voiceColourNow();

    if (const auto bank = phonemeBand.bankNow())
        shown.colours = bank->getColours();

    if (const auto sole = pianoRoll.getSoleSelectedNote())
    {
        for (const auto& s : phonemeBand.layOut())
        {
            if (! s.editable || ! s.part || s.note.state != sole->state)
                continue;

            shown.sings = s.label;
            const voice::utau::Timing timing { sole->getSingParam (P::consonant), sole->getSingParam (P::preutter),
                                               sole->getSingParam (P::overlap) };
            const auto& part = *s.part;
            const auto asked = voice::utau::askedEdges (part.entry, part.anchorMs, timing);
            shown.squeezed = std::abs (asked.startMs - part.startMs()) > 0.5
                          || std::abs (asked.overlapEndMs - (part.startMs() + juce::jmax (0.0, part.overlapMs))) > 0.5;
            break;
        }
    }

    singBar.show (shown);
}

} // namespace carve::app

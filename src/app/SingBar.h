#pragma once

#include <array>
#include <cmath>
#include <functional>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "Knobs.h"
#include "NoteLanes.h"
#include "TextFit.h"
#include "TouchUi.h"
#include "VoiceColourMenu.h"
#include "model/SongModel.h"

namespace carve::app
{

// A UTAU singer's strip under the piano roll's toolbar, beside the lyrics:
// how the selected notes' sounds are timed, a knob each, the way a slicer's
// play modes and a bass's techniques have a strip of their own. Left to
// right:
//
//   the sound the note sings (its oto.ini alias), with one note selected
//   Timing     how early the note's sound comes in (its Preutterance)
//   Consonant  how long its consonant lasts before the vowel
//   Overlap    how far it fades in over the sound before
//
//   Voice      the voice colour it is sung in, on a voicebank with a choice
//
// and at the right what that applies to, and a reset back to the
// voicebank's own timing. A knob's double-click puts that one back.
//
// It used to be a call-out from the phoneme band, a waveform with handles to
// drag; on the iPad that opened behind the roll's own window, and on any
// screen it covered the notes it was about. A knob sits where the other
// note settings are and is as big for a finger as for a mouse. The band
// under the roll still shows where the edges fall, and moves as a knob
// turns.
//
// Reports choices; the roll applies them. A knob turn is one undo step: the
// bar asks for it to begin (onGestureStart) and every value after belongs
// to it.
class SingBar : public juce::Component
{
public:
    static constexpr int preferredHeight = isTouchUi ? 44 : 34;

    using Param = model::Note::SingParam;

    std::function<void()> onGestureStart;
    std::function<void (Param, int)> onValueChosen;
    std::function<void()> onReset;
    std::function<void (const std::optional<juce::String>&)> onColourChosen;   // nothing: as the singer is set

    struct Shown
    {
        std::optional<int> timing, consonant, overlap;   // nothing where the selection differs
        int numSelected = 0;
        juce::String sings;     // the alias sung, for a single note the bank can sing
        bool squeezed = false;  // UTAU shortened its preutterance against a short note before

        juce::StringArray colours;       // the voicebank's; the choice shows with more than one
        juce::String voiceColour;        // the singer's own setting
        std::optional<std::optional<juce::String>> colour;   // the notes'; nothing where the selection differs
    };

    SingBar()
    {
        for (size_t i = 0; i < knobs.size(); ++i)
        {
            auto& k = knobs[i];
            k.param = params[i];

            k.name.setText (TRANS (nameOf (k.param)), juce::dontSendNotification);
            k.name.setFont (uiFont (fonts::small));
            k.name.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
            k.name.setJustificationType (juce::Justification::centredRight);
            k.name.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (k.name);

            k.value.setFont (uiFont (fonts::small));
            k.value.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8de));
            k.value.setJustificationType (juce::Justification::centredLeft);
            k.value.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (k.value);

            k.dial.setRange (model::Note::minSingParam (k.param), model::Note::maxSingParam (k.param), 1.0);
            k.dial.setBipolar (true);
            k.dial.setDoubleClickReturnValue (true, 0.0);
            k.dial.setMouseDragSensitivity (isTouchUi ? 300 : 200);
            k.dial.setTooltip (TRANS (tipOf (k.param)));
            k.dial.onDragStart = [this] { if (onGestureStart) onGestureStart(); };
            k.dial.onValueChange = [this, &k]
            {
                const auto v = juce::roundToInt (k.dial.getValue());
                k.value.setText (describe (k.param, v), juce::dontSendNotification);

                if (! updating && onValueChosen)
                    onValueChosen (k.param, v);
            };
            addAndMakeVisible (k.dial);
        }

        for (auto* label : { &sings, &squeezed, &target })
        {
            label->setFont (uiFont (fonts::small));
            label->setInterceptsMouseClicks (label == &squeezed, false);
            addAndMakeVisible (label);
        }

        sings.setColour (juce::Label::textColourId, juce::Colour (0xff8fd6ff));   // the band's colour
        sings.setJustificationType (juce::Justification::centredLeft);
        sings.setTooltip (TRANS ("The recording this note sings"));

        squeezed.setText (TRANS ("squeezed"), juce::dontSendNotification);
        squeezed.setColour (juce::Label::textColourId, juce::Colour (0xffe0a24f));
        squeezed.setJustificationType (juce::Justification::centredLeft);
        squeezed.setTooltip (TRANS ("The note before is short, so UTAU brings this sound in later and with less overlap "
                                    "than Timing and Overlap ask for (at most half the note before)"));

        target.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
        target.setJustificationType (juce::Justification::centredRight);

        resetButton.setTooltip (TRANS ("Put the selected notes' timing back as the voicebank has it"));
        resetButton.setWantsKeyboardFocus (false);
        resetButton.onClick = [this] { if (onReset) onReset(); };
        addAndMakeVisible (resetButton);

        colourButton.setTooltip (TRANS ("Voice colour: which of the voicebank's voices sings the selected notes"));
        colourButton.setWantsKeyboardFocus (false);
        colourButton.onClick = [this] { showColourMenu(); };
        addChildComponent (colourButton);

        show ({});
    }

    void show (const Shown& shown)
    {
        const juce::ScopedValueSetter<bool> guard (updating, true);
        const auto any = shown.numSelected > 0;

        for (auto& k : knobs)
        {
            const auto value = k.param == Param::preutter ? shown.timing
                             : k.param == Param::consonant ? shown.consonant : shown.overlap;

            // Not while it is being turned: the value that comes back is the
            // one it is turning to, and setting it would fight the drag.
            if (! k.dial.isMouseButtonDown())
                k.dial.setValue (value.value_or (0), juce::dontSendNotification);

            k.dial.setEnabled (any);
            k.dial.setAlpha (any && ! value ? 0.5f : 1.0f);   // differs across the selection
            k.value.setText (! any ? juce::String ("--") : value ? describe (k.param, *value) : TRANS ("mixed"),
                             juce::dontSendNotification);
            k.value.setColour (juce::Label::textColourId,
                               juce::Colour (0xffd8d8de).withAlpha (any && value && *value != 0 ? 1.0f : 0.5f));
        }

        resetButton.setEnabled (any);

        colours = shown.colours;
        voiceColour = shown.voiceColour;
        colour = shown.colour;
        colourButton.setVisible (colours.size() > 1);
        colourButton.setEnabled (any);
        colourButton.setButtonText (any && ! colour ? TRANS ("mixed")
                                                    : voiceColourMenu::describeIn (colours, any && *colour ? **colour : voiceColour));
        // Dim while it is only the singer's own, as an untouched knob's value is.
        colourButton.setColour (juce::TextButton::textColourOffId,
                                juce::Colour (0xffd8d8de).withAlpha (any && colour && *colour ? 1.0f : 0.6f));
        sings.setText (shown.sings, juce::dontSendNotification);
        squeezed.setVisible (shown.squeezed);
        target.setText (shown.numSelected == 0 ? TRANS ("select a note")
                                               : shown.numSelected == 1 ? TRANS ("1 note")
                                                                        : TRANS ("<n> notes").replace ("<n>", juce::String (shown.numSelected)),
                        juce::dontSendNotification);

        resized();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff26262b));
        g.setColour (juce::Colour (0xff3a3a40));

        for (auto x : dividers)
            g.drawVerticalLine (x, 6.0f, (float) getHeight() - 6.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (8, 2);
        dividers.clear();

        const auto dial = area.getHeight();
        resetButton.setBounds (area.removeFromRight (52).withSizeKeepingCentre (52, juce::jmin (area.getHeight(), isTouchUi ? 34 : 24)));
        area.removeFromRight (6);
        target.setBounds (area.removeFromRight (textFit::widthFor (target, 80)));

        if (colourButton.isVisible())
        {
            const auto height = juce::jmin (area.getHeight(), isTouchUi ? 34 : 24);
            const auto width = juce::jmin (130, textFit::widthFor (colourButton, 64, height));
            area.removeFromRight (6);
            colourButton.setBounds (area.removeFromRight (width).withSizeKeepingCentre (width, height));
        }

        // The sound sung, when there is one to name.
        const auto singsWidth = sings.getText().isEmpty() ? 0
                              : juce::jmin (120, juce::GlyphArrangement::getStringWidthInt (sings.getFont(), sings.getText()) + 10);
        sings.setBounds (area.removeFromLeft (singsWidth));

        if (squeezed.isVisible())
            squeezed.setBounds (area.removeFromLeft (textFit::widthFor (squeezed, 64)));

        // The knobs share what is left, the values giving way first: a
        // narrow window keeps every knob and its name, and the value is still
        // in the band under the roll.
        // One width for every name, so the knobs line up: the widest the
        // names need (a translation's, as a rule), or the usual one.
        // A long name ("オーバーラップ") widens them only as far as a knob's
        // share allows, so a narrow bar does not push the knobs off its end.
        const auto usualName = isTouchUi ? 74 : 64;
        const auto perKnob = juce::jmax (0, area.getWidth()) / (int) knobs.size();
        auto nameWidth = usualName;

        for (auto& k : knobs)
            nameWidth = juce::jmax (nameWidth, textFit::widthFor (k.name, nameWidth));

        nameWidth = juce::jmax (usualName, juce::jmin (nameWidth, perKnob - dial - 16));
        const auto valueWidth = juce::jlimit (0, isTouchUi ? 104 : 96, perKnob - nameWidth - dial - 16);

        const auto left = area.getX();

        for (auto& k : knobs)
        {
            area.removeFromLeft (4);

            if (area.getX() > left + 4)   // a rule only between things
                dividers.push_back (area.getX());

            area.removeFromLeft (4);
            k.name.setBounds (area.removeFromLeft (nameWidth));
            area.removeFromLeft (4);
            k.dial.setBounds (area.removeFromLeft (dial));
            area.removeFromLeft (4);
            k.value.setBounds (area.removeFromLeft (valueWidth));
            k.value.setVisible (valueWidth >= 40);
        }

        repaint();
    }

    static const char* nameOf (Param param)
    {
        switch (param)
        {
            case Param::preutter:    return NEEDS_TRANS ("Timing");
            case Param::consonant:   return NEEDS_TRANS ("Consonant");
            case Param::overlap:     return NEEDS_TRANS ("Overlap");
            case Param::vibrato:     return "Vibrato";
            case Param::portamento:  return "Portamento";
        }

        return "";
    }

    // A value as the knob's readout says it.
    static juce::String describe (Param param, int value)
    {
        switch (param)
        {
            case Param::preutter:
                return value == 0 ? TRANS ("as recorded")
                                  : (value > 0 ? TRANS ("<n> ms earlier") : TRANS ("<n> ms later")).replace ("<n>", juce::String (std::abs (value)));

            case Param::overlap:
                return value == 0 ? TRANS ("as recorded")
                                  : (value > 0 ? TRANS ("<n> ms more") : TRANS ("<n> ms less")).replace ("<n>", juce::String (std::abs (value)));

            case Param::consonant:
                return lanes::describe (lanes::Kind::singConsonant, value);

            case Param::vibrato:
            case Param::portamento:
                break;
        }

        return juce::String (value);
    }

private:
    static const char* tipOf (Param param)
    {
        switch (param)
        {
            case Param::preutter:
                return NEEDS_TRANS ("Timing (Preutterance): how early the note's sound comes in ahead of its start. "
                                    "Double-click for the voicebank's own");
            case Param::consonant:
                return NEEDS_TRANS ("Consonant: how long the consonant lasts before the vowel, 0.5x to 2x. "
                                    "Double-click for as recorded");
            case Param::overlap:
                return NEEDS_TRANS ("Overlap: how far the sound fades in over the one before. Double-click for the voicebank's own");
            case Param::vibrato:
            case Param::portamento:
                break;
        }

        return "";
    }

    void showColourMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (TRANS ("As the singer is set (<voice>)").replace ("<voice>", voiceColourMenu::describeIn (colours, voiceColour)),
                      true, colour && ! *colour, [safe = juce::Component::SafePointer (this)]
                      {
                          if (safe != nullptr && safe->onColourChosen)
                              safe->onColourChosen (std::nullopt);
                      });
        menu.addSeparator();
        voiceColourMenu::show (colourButton, colours, colour.value_or (std::nullopt), std::move (menu),
                               [this] (const juce::String& name) { if (onColourChosen) onColourChosen (name); });
    }

    struct KnobRow
    {
        Param param = Param::preutter;
        juce::Label name, value;
        RotaryDial dial;
    };

    static constexpr std::array<Param, 3> params { Param::preutter, Param::consonant, Param::overlap };
    std::array<KnobRow, 3> knobs;
    juce::Label sings, squeezed, target;
    juce::TextButton resetButton { TRANS ("Reset") };
    juce::TextButton colourButton;
    juce::StringArray colours;
    juce::String voiceColour;
    std::optional<std::optional<juce::String>> colour;
    std::vector<int> dividers;
    bool updating = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SingBar)
};

} // namespace carve::app

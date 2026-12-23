#pragma once

#include <juce_audio_utils/juce_audio_utils.h>

#include "IconButton.h"
#include "LongPress.h"
#include "TouchUi.h"

namespace carve::app
{

// A piano along the bottom of the screen, for an iPad with no MIDI keyboard
// beside it: what the typing keyboard (TypingKeyboard.h) is to a laptop. It
// plays into that keyboard's MidiKeyboardState, so the generator that is
// selected sounds it, recording takes it down and Capture keeps it, exactly
// as for a key typed or a hardware key pressed.
//
// Every finger is a note of its own -- JUCE's keyboard follows each touch
// separately -- so chords are played as chords. A press lower on a key is
// louder, as on JUCE's keyboard everywhere. Two buttons move it an octave at
// a time, and "Fold" puts it away (the top bar's keyboard button brings it
// back). It folds by itself to nothing on the desktop, which has the typing
// keyboard and never shows it.
class OnScreenKeyboard : public juce::Component
{
public:
    explicit OnScreenKeyboard (juce::MidiKeyboardState& stateToPlay)
        : keys (stateToPlay, juce::KeyboardComponentBase::horizontalKeyboard)
    {
        keys.setVelocity (0.8f, true);
        keys.setScrollButtonsVisible (false);
        keys.setWantsKeyboardFocus (false);
        keys.setKeyWidth (keyWidth);
        setAccentColour (keys, juce::MidiKeyboardComponent::keyDownOverlayColourId, palette::strongAccent);
        keys.setColour (juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, juce::Colours::transparentBlack);

        // A key held is a note held: the app-wide long press must not end it
        // and send a right click in its place.
        optOutOfLongPress (*this);

        downButton.setTooltip (TRANS ("An octave lower"));
        upButton.setTooltip (TRANS ("An octave higher"));
        foldButton.setTooltip (TRANS ("Put the keyboard away"));
        downButton.onClick = [this] { shiftOctave (-1); };
        upButton.onClick = [this] { shiftOctave (1); };
        foldButton.onClick = [this] { if (onFold) onFold(); };

        for (auto* b : std::initializer_list<juce::Button*> { &downButton, &upButton, &foldButton })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }

        addAndMakeVisible (octaveLabel);
        octaveLabel.setJustificationType (juce::Justification::centred);
        octaveLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        octaveLabel.setFont (juce::FontOptions (14.0f, juce::Font::bold));

        addAndMakeVisible (keys);
        setLowestNote (48);
    }

    std::function<void()> onFold;

    static constexpr int preferredHeight = 150;

    // The C at or below a note, so the keyboard opens where the selected
    // generator's home note (middle C, or a kit's kick) is in reach.
    void showAround (int midiNote)
    {
        setLowestNote (midiNote - (midiNote % 12) - 12);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (6, 6);
        auto side = area.removeFromLeft (sideWidth);
        area.removeFromLeft (6);

        const auto rowHeight = (side.getHeight() - 2 * 4) / 3;
        auto octaveRow = side.removeFromTop (rowHeight);
        downButton.setBounds (octaveRow.removeFromLeft (octaveRow.getWidth() / 2).reduced (1, 0));
        upButton.setBounds (octaveRow.reduced (1, 0));
        side.removeFromTop (4);
        octaveLabel.setBounds (side.removeFromTop (rowHeight));
        side.removeFromTop (4);
        foldButton.setBounds (side);

        keys.setBounds (area);

        // A new width moves the top of the range the octave buttons can reach.
        setLowestNote (lowestNote);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1b1b1f));
        g.setColour (juce::Colour (0xff36363d));
        g.fillRect (0, 0, getWidth(), 1);
    }

private:
    static constexpr float keyWidth = 44.0f;   // a white key a finger can find
    static constexpr int sideWidth = 2 * touchTarget::minimum + 4;

    // Up an octave stops at the top of the range, which need not be a C;
    // down from there goes back to the C below, so the octaves line up again.
    void shiftOctave (int direction)
    {
        if (direction < 0 && lowestNote % 12 != 0)
            setLowestNote (lowestNote - lowestNote % 12);
        else
            setLowestNote (lowestNote + direction * 12);
    }

    // The highest key the keyboard can start at and still be keys all the
    // way across, note 127 at the right edge: past it, the range would end
    // short of the edge and leave an empty strip there. Before it has a
    // width, the C an octave and a bit below the top, as before.
    int highestLowestNote() const
    {
        const auto whiteKeysShown = (int) std::ceil ((float) keys.getWidth() / keyWidth);

        if (whiteKeysShown <= 0)
            return 108;

        int whiteKeys = 0;

        for (int n = 127; n > 0; --n)
            if (! juce::MidiMessage::isMidiNoteBlack (n) && ++whiteKeys >= whiteKeysShown)
                return n;

        return 0;
    }

    // The range starts at the lowest key shown: without its scroll buttons
    // (a finger has the octave buttons instead) JUCE's keyboard always shows
    // the bottom of its range, so the range is what moves.
    void setLowestNote (int note)
    {
        const auto highest = highestLowestNote();
        lowestNote = juce::jlimit (0, highest, note);
        downButton.setEnabled (lowestNote > 0);
        upButton.setEnabled (lowestNote < highest);
        keys.setAvailableRange (lowestNote, 127);
        octaveLabel.setText (rangeText(), juce::dontSendNotification);
    }

    // The keys shown, lowest to highest ("C2-C4"), rather than the lowest
    // alone: that was the "C2" already printed on the first key beside it.
    // The highest is the last white key mostly on screen. Before the keys
    // have a width, the lowest alone.
    juce::String rangeText() const
    {
        const auto name = [] (int note) { return juce::MidiMessage::getMidiNoteName (note, true, true, 3); };
        const auto whole = juce::roundToInt ((float) keys.getWidth() / keyWidth);

        if (whole <= 1)
            return name (lowestNote);

        int highest = lowestNote, whiteKeys = juce::MidiMessage::isMidiNoteBlack (lowestNote) ? 0 : 1;

        for (int n = lowestNote + 1; n <= 127 && whiteKeys < whole; ++n)
            if (! juce::MidiMessage::isMidiNoteBlack (n))
            {
                highest = n;
                ++whiteKeys;
            }

        return name (lowestNote) + juce::String::fromUTF8 ("\u2013") + name (highest);
    }

    juce::MidiKeyboardComponent keys;
    juce::TextButton downButton { TRANS ("Oct -") }, upButton { TRANS ("Oct +") };
    IconButton foldButton { TRANS ("Fold"), Icon::keyboard };
    juce::Label octaveLabel;
    int lowestNote = 48;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OnScreenKeyboard)
};

} // namespace carve::app

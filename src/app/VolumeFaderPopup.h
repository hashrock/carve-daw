#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "FaderLookAndFeel.h"
#include "FaderTaper.h"
#include "Fonts.h"
#include "LevelMeterView.h"
#include "LongPress.h"
#include "model/SongModel.h"

namespace carve::app
{

// A track's fader, brought up by a finger on the small knob beside its name,
// where the finger hides the knob and its reading: the mixer's fader at a
// size to take hold of, its level in large figures, and the track's meter.
//
// It covers the whole window it is put in, clear but for the fader, so that a
// touch anywhere else puts it away and does nothing more. `letsThrough` says
// where a touch is still for what is underneath: the knobs themselves.
class VolumeFaderPopup : public juce::Component
{
public:
    VolumeFaderPopup (juce::String trackId, float volumeDb) : generatorId (std::move (trackId)), firstDb (volumeDb)
    {
        setWantsKeyboardFocus (false);
        optOutOfLongPress (*this);   // nothing in it has a menu to hold for
        addAndMakeVisible (box);
        box.fader.onValueChange = [this]
        {
            box.repaint();

            if (onChange)
                onChange (faderPositionToDb ((float) box.fader.getValue()));
        };
    }

    std::function<void (float db)> onChange;
    std::function<bool (juce::Point<int> onScreen)> letsThrough;

    // Touched outside the fader; true when it was a second finger, whose
    // first is still down. It may delete this.
    std::function<void (bool secondFinger)> onDismiss;

    const juce::String& getGeneratorId() const   { return generatorId; }
    float getFirstDb() const                     { return firstDb; }   // as it came up
    juce::Slider& getFader()                     { return box.fader; }
    juce::Rectangle<int> getBoxBounds() const    { return box.getBounds(); }

    void setVolumeDb (float db)
    {
        box.fader.setValue (dbToFaderPosition (db), juce::dontSendNotification);
        box.repaint();
    }

    void setLevelDb (float db)
    {
        const auto before = meter::lookOf (std::exchange (box.levelDb, db), box.meterBounds().getHeight());

        if (meter::lookOf (db, box.meterBounds().getHeight()) != before)
            box.repaint (box.meterBounds());
    }

    // Over `window`, the fader to the right of `cell` (the track's name, in
    // the window's coordinates) and up from its bottom edge: clear of the
    // finger, and of the hand under it. Inside the window whatever happens.
    void showIn (juce::Component& window, juce::Rectangle<int> cell)
    {
        window.addAndMakeVisible (*this);
        setBounds (window.getLocalBounds());
        box.setBounds (placeBox (getLocalBounds(), cell));
        shown = true;
    }

    static juce::Rectangle<int> placeBox (juce::Rectangle<int> window, juce::Rectangle<int> cell)
    {
        constexpr int gap = 12, margin = 8;
        const auto inside = window.reduced (margin);
        return juce::Rectangle<int> (cell.getRight() + gap, cell.getBottom() - Box::height, Box::width, Box::height)
                   .constrainedWithin (inside);
    }

    bool hitTest (int x, int y) override
    {
        return box.getBounds().contains (x, y) || ! letsThrough || ! letsThrough (localPointToGlobal (juce::Point<int> (x, y)));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (const auto dismiss = onDismiss)   // a copy: it may delete this
            dismiss (e.source.getIndex() > 0);
    }

    // The window turned or resized: what it was beside has moved.
    void parentSizeChanged() override
    {
        // JUCE also says so of a size that is the same.
        if (shown && getParentComponent() != nullptr && getParentComponent()->getLocalBounds() != getBounds())
            if (const auto dismiss = onDismiss)
                dismiss (false);
    }

private:
    struct Box : juce::Component
    {
        static constexpr int width = 108, height = 236;

        Box()
        {
            fader.setLookAndFeel (&faderLookAndFeel);
            fader.setSliderStyle (juce::Slider::LinearVertical);
            fader.setSliderSnapsToMousePosition (false);   // as the mixer's: taken hold of anywhere
            fader.setRange (0.0, 1.0);
            fader.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            fader.setDoubleClickReturnValue (true, dbToFaderPosition (model::Generator::defaultVolumeDb));
            fader.setTitle (TRANS ("Volume"));
            addAndMakeVisible (fader);
        }

        ~Box() override  { fader.setLookAndFeel (nullptr); }

        void resized() override  { fader.setBounds (8, 38, 72, getHeight() - 46); }

        juce::Rectangle<int> meterBounds() const  { return { getWidth() - 20, 46, 8, getHeight() - 62 }; }

        // The panel around the fader is not outside it.
        void mouseDown (const juce::MouseEvent&) override {}

        void paint (juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat();
            g.setColour (juce::Colour (0xfa1c1c21));
            g.fillRoundedRectangle (area, 8.0f);
            g.setColour (juce::Colour (0xff5a5a66));
            g.drawRoundedRectangle (area.reduced (0.5f), 8.0f, 1.0f);

            g.setColour (juce::Colours::white);
            g.setFont (juce::Font (uiFont (19.0f, juce::Font::bold)));
            g.drawText (formatDb (faderPositionToDb ((float) fader.getValue())) + " dB",
                        getLocalBounds().withHeight (36).reduced (6, 4), juce::Justification::centred);

            const auto bar = meterBounds().toFloat();
            g.setColour (juce::Colour (0xff101013));
            g.fillRect (bar);
            meter::paintUpright (g, bar, levelDb, {});
        }

        FaderLookAndFeel faderLookAndFeel;
        juce::Slider fader;
        float levelDb = meter::silentDb;
    };

    const juce::String generatorId;
    const float firstDb;
    Box box;
    bool shown = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VolumeFaderPopup)
};

} // namespace carve::app

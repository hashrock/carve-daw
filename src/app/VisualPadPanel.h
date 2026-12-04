#pragma once

#include <functional>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "KnobPanel.h"
#include "model/VisualSampler.h"
#include "visual/VisualRenderer.h"

namespace carve::app
{

// The right-hand panel of a visual sampler's Inst tab, in the place a drum
// sampler has its Volume / Pitch / Length: the selected pad's picture
// playing its effect, then the pad's settings. It edits nothing itself --
// every change goes out through onEdit as a function to run on the pad,
// which the owner runs against the live song, starting a new undo
// transaction when asked to: once per pick from a list, once per knob drag.
class VisualPadPanel final : public juce::Component,
                             private juce::Timer
{
public:
    using Edit = std::function<void (model::VisualPad&, juce::UndoManager*)>;
    std::function<void (Edit, bool newTransaction)> onEdit;

    static constexpr int preferredWidth = 240;

    explicit VisualPadPanel (visual::MediaCache& cacheToUse) : cache (cacheToUse)
    {
        title.setFont (uiFont (fonts::normal, juce::Font::bold));
        title.setColour (juce::Label::textColourId, juce::Colour (0xffe8e8ec));
        addAndMakeVisible (title);

        setUpCombo (effect, "Effect", model::VisualPad::getEffectNames(), [] (model::VisualPad& target, int index, juce::UndoManager* um)
        {
            target.setEffect ((model::VisualPad::Effect) index, um);
        });
        setUpCombo (trigger, "Trigger", { "Gate", "One-shot" }, [] (model::VisualPad& target, int index, juce::UndoManager* um)
        {
            target.setOneShot (index == 1, um);
        });
        setUpCombo (loop, "Loop", model::VisualPad::getPlayModeNames(), [] (model::VisualPad& target, int index, juce::UndoManager* um)
        {
            target.setPlayMode ((model::VisualPad::PlayMode) index, um);
        });
        setUpCombo (speed, "Speed", model::VisualPad::getRateNames(), [] (model::VisualPad& target, int index, juce::UndoManager* um)
        {
            target.setRate ((model::VisualPad::Rate) index, um);
        });

        setUpKnob (amount, "Amount", [] (model::VisualPad& target, float value, juce::UndoManager* um) { target.setAmount (value, um); });
        setUpKnob (opacity, "Opacity", [] (model::VisualPad& target, float value, juce::UndoManager* um) { target.setOpacity (value, um); });
        amount.dial.setDoubleClickReturnValue (true, model::VisualPad::defaultAmount * 100.0);
        opacity.dial.setDoubleClickReturnValue (true, 100.0);

        setPad (std::nullopt, {});
        startTimerHz (visual::videoFps);
    }

    // The pad on show, or nothing for an empty pad (the controls grey out).
    void setPad (const std::optional<model::VisualPad>& newPad, const juce::String& heading)
    {
        pad = newPad;
        title.setText (heading, juce::dontSendNotification);

        const bool has = pad.has_value();

        for (auto* c : { &effect, &trigger, &loop, &speed })
            c->box.setEnabled (has);

        for (auto* k : { &amount, &opacity })
        {
            k->dial.setEnabled (has);
            k->value.setVisible (has);
        }

        if (! has)
            return;

        effect.box.setSelectedItemIndex ((int) pad->getEffect(), juce::dontSendNotification);
        trigger.box.setSelectedItemIndex (pad->isOneShot() ? 1 : 0, juce::dontSendNotification);
        loop.box.setSelectedItemIndex ((int) pad->getPlayMode(), juce::dontSendNotification);
        speed.box.setSelectedItemIndex ((int) pad->getRate(), juce::dontSendNotification);
        amount.setValue (pad->getAmount() * 100.0);
        opacity.setValue (pad->getOpacity() * 100.0);

        // Loop and Speed only mean something to an animation.
        const auto media = cache.get (pad->getFile());
        const bool animated = media != nullptr && media->isAnimated();
        loop.box.setEnabled (animated);
        speed.box.setEnabled (animated);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (juce::Colour (0xff2b2b30));
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);

        // The pad, hit over and over: its effect restarts every two seconds
        // (four beats at 120), long enough to see a zoom settle or a spin
        // go round, short enough to judge a shake without waiting.
        if (pad)
        {
            visual::VisualScene scene;
            scene.songCopy = previewSong.state;
            scene.layers.push_back ({ {}, { *pad }, { { pad->getNote(), 0.0, 1.0e9, 100 } }, true });

            const auto seconds = std::fmod (juce::Time::getMillisecondCounterHiRes() / 1000.0, 2.0);
            visual::renderFrame (g, previewBounds.toFloat(), scene, seconds, cache);
        }
        else
        {
            g.setColour (juce::Colours::black);
            g.fillRect (previewBounds);
            g.setColour (juce::Colour (0xff5e5e68));
            g.setFont (uiFont (fonts::small));
            g.drawText ("Empty", previewBounds, juce::Justification::centred);
        }

        g.setColour (juce::Colour (0xff3a3a42));
        g.drawRect (previewBounds);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (10);
        previewBounds = area.removeFromTop (area.getWidth() * 9 / 16);
        area.removeFromTop (8);
        title.setBounds (area.removeFromTop (22));
        area.removeFromTop (4);

        auto comboRow = [&] (Combo& c)
        {
            auto row = area.removeFromTop (26);
            c.label.setBounds (row.removeFromLeft (60));
            c.box.setBounds (row);
            area.removeFromTop (6);
        };

        comboRow (effect);

        auto knobs = area.removeFromTop (84);
        auto placeKnob = [] (Knob& k, juce::Rectangle<int> column)
        {
            k.label.setBounds (column.removeFromTop (16));
            k.value.setBounds (column.removeFromBottom (18));
            k.dial.setBounds (column.withSizeKeepingCentre (48, 48));
        };
        placeKnob (amount, knobs.removeFromLeft (knobs.getWidth() / 2));
        placeKnob (opacity, knobs);
        area.removeFromTop (6);

        comboRow (trigger);
        comboRow (loop);
        comboRow (speed);
    }

    // Tall enough for the preview at `width` and every control under it.
    static int getPreferredHeight (int width = preferredWidth)
    {
        return 20 + (width - 20) * 9 / 16 + 8 + 22 + 4 + 4 * (26 + 6) + 84 + 6;
    }

private:
    struct Combo
    {
        juce::Label label;
        juce::ComboBox box;
    };

    struct Knob
    {
        juce::Label label, value;
        RotaryDial dial;
        bool gestureStarted = false;

        void setValue (double percent)
        {
            dial.setValue (percent, juce::dontSendNotification);
            value.setText (juce::String (juce::roundToInt (percent)) + " %", juce::dontSendNotification);
        }
    };

    void timerCallback() override
    {
        if (pad)
            repaint (previewBounds);
    }

    void styleLabel (juce::Label& label, const juce::String& text, juce::Justification justification)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (uiFont (fonts::small));
        label.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
        label.setJustificationType (justification);
        addAndMakeVisible (label);
    }

    void setUpCombo (Combo& c, const juce::String& name, const juce::StringArray& items,
                     std::function<void (model::VisualPad&, int, juce::UndoManager*)> apply)
    {
        styleLabel (c.label, name, juce::Justification::centredLeft);
        c.box.addItemList (items, 1);
        c.box.setTitle (name);
        c.box.onChange = [this, &c, applyIndex = std::move (apply)]
        {
            const int index = c.box.getSelectedItemIndex();

            if (onEdit && pad && index >= 0)
                onEdit ([applyIndex, index] (model::VisualPad& target, juce::UndoManager* um) { applyIndex (target, index, um); },
                        true);
        };
        addAndMakeVisible (c.box);
    }

    void setUpKnob (Knob& k, const juce::String& name, std::function<void (model::VisualPad&, float, juce::UndoManager*)> apply)
    {
        styleLabel (k.label, name, juce::Justification::centred);
        styleLabel (k.value, {}, juce::Justification::centred);
        k.value.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8de));
        k.dial.setRange (0.0, 100.0, 1.0);
        k.dial.setTitle (name);
        k.dial.onDragStart = [&k] { k.gestureStarted = false; };
        k.dial.onValueChange = [this, &k, applyValue = std::move (apply)]
        {
            const auto percent = k.dial.getValue();
            k.setValue (percent);

            // One undo step per drag: the first change of a drag starts it,
            // the rest join it. A double-click reset is a step of its own.
            const bool dragging = k.dial.isMouseButtonDown();
            const bool newTransaction = ! dragging || ! k.gestureStarted;
            k.gestureStarted = dragging;

            const auto fraction = (float) (percent / 100.0);

            if (onEdit && pad)
                onEdit ([applyValue, fraction] (model::VisualPad& target, juce::UndoManager* um) { applyValue (target, fraction, um); },
                        newTransaction);
        };
        addAndMakeVisible (k.dial);
    }

    visual::MediaCache& cache;
    model::Song previewSong { model::Song::create ("preview") };
    std::optional<model::VisualPad> pad;

    juce::Label title;
    juce::Rectangle<int> previewBounds;
    Combo effect, trigger, loop, speed;
    Knob amount, opacity;
};

} // namespace carve::app

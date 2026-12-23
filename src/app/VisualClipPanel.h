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

// How the selected picture clips look, in the clip properties panel: the
// first one's picture playing its effect, then its settings. It edits
// nothing itself -- every change goes out through onEdit as a function to
// run on a clip's look, which the owner runs on every selected clip against
// the live song, starting a new undo transaction when asked to: once per
// pick from a list, once per knob drag.
class VisualClipPanel final : public juce::Component,
                             private juce::Timer
{
public:
    using Edit = std::function<void (model::VisualLook&, juce::UndoManager*)>;
    std::function<void (Edit, bool newTransaction)> onEdit;

    explicit VisualClipPanel (visual::MediaCache& cacheToUse) : cache (cacheToUse)
    {
        setUpCombo (effect, TRANS ("Effect"), model::VisualLook::getEffectNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setEffect ((model::VisualLook::Effect) index, um);
        });
        setUpCombo (interval, TRANS ("Interval"), model::VisualLook::getIntervalNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setInterval ((model::VisualLook::Interval) index, um);
        });
        setUpCombo (loop, TRANS ("Loop"), model::VisualLook::getPlayModeNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setPlayMode ((model::VisualLook::PlayMode) index, um);
        });
        setUpCombo (speed, TRANS ("Speed"), model::VisualLook::getRateNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setRate ((model::VisualLook::Rate) index, um);
        });

        setUpKnob (amount, TRANS ("Amount"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setAmount (value, um); });
        setUpKnob (opacity, TRANS ("Opacity"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setOpacity (value, um); });
        amount.dial.setDoubleClickReturnValue (true, model::VisualLook::defaultAmount * 100.0);
        opacity.dial.setDoubleClickReturnValue (true, 100.0);

        setLook (std::nullopt);
        startTimerHz (visual::videoFps);
    }

    // The clip on show, or nothing (the controls grey out).
    void setLook (const std::optional<model::VisualLook>& newLook)
    {
        look = newLook;

        const bool has = look.has_value();

        for (auto* c : { &effect, &interval, &loop, &speed })
            c->box.setEnabled (has);

        for (auto* k : { &amount, &opacity })
        {
            k->dial.setEnabled (has);
            k->value.setVisible (has);
        }

        if (! has)
            return;

        effect.box.setSelectedItemIndex ((int) look->getEffect(), juce::dontSendNotification);
        interval.box.setSelectedItemIndex ((int) look->getInterval(), juce::dontSendNotification);
        interval.box.setEnabled (look->getEffect() != model::VisualLook::Effect::none);
        loop.box.setSelectedItemIndex ((int) look->getPlayMode(), juce::dontSendNotification);
        speed.box.setSelectedItemIndex ((int) look->getRate(), juce::dontSendNotification);
        amount.setValue (look->getAmount() * 100.0);
        opacity.setValue (look->getOpacity() * 100.0);

        // Loop and Speed only mean something to an animation.
        const auto media = cache.get (look->getFile());
        const bool animated = media != nullptr && media->isAnimated();
        loop.box.setEnabled (animated);
        speed.box.setEnabled (animated);

        // A GIF's own timing is only there in a GIF.
        speed.box.setItemEnabled ((int) model::VisualLook::Rate::source + 1, look->getFile().hasFileExtension ("gif"));
    }

    void paint (juce::Graphics& g) override
    {
        // The picture, put up over and over: a bar at 120, so every interval
        // comes round as it does on a song's beat.
        if (look)
        {
            visual::VisualScene scene;
            scene.songCopy = previewSong.state;
            scene.layers.push_back ({ {}, { { *look, 0.0, 1.0e9 } }, true });

            const auto seconds = std::fmod (juce::Time::getMillisecondCounterHiRes() / 1000.0, 2.0);
            visual::renderFrame (g, previewBounds.toFloat(), scene, seconds, cache);
        }
        else
        {
            g.setColour (juce::Colours::black);
            g.fillRect (previewBounds);
            g.setColour (juce::Colour (0xff5e5e68));
            g.setFont (uiFont (fonts::small));
            g.drawText (TRANS ("No picture"), previewBounds, juce::Justification::centred);
        }

        g.setColour (juce::Colour (0xff3a3a42));
        g.drawRect (previewBounds);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        previewBounds = area.removeFromTop (area.getWidth() * 9 / 16);
        area.removeFromTop (10);

        auto comboRow = [&] (Combo& c)
        {
            auto row = area.removeFromTop (26);
            c.label.setBounds (row.removeFromLeft (56));
            c.box.setBounds (row);
            area.removeFromTop (6);
        };

        comboRow (effect);
        comboRow (interval);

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

        comboRow (loop);
        comboRow (speed);
    }

    // Tall enough for the preview at `width` and every control under it.
    static int getPreferredHeight (int width)
    {
        return width * 9 / 16 + 10 + 4 * (26 + 6) + 84 + 6;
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
        if (look)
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
                     std::function<void (model::VisualLook&, int, juce::UndoManager*)> apply)
    {
        styleLabel (c.label, name, juce::Justification::centredLeft);
        // The model's names, translated here (see lookNames).
        for (int i = 0; i < items.size(); ++i)
            c.box.addItem (TRANS (items[i]), i + 1);

        c.box.setTitle (name);
        c.box.onChange = [this, &c, applyIndex = std::move (apply)]
        {
            const int index = c.box.getSelectedItemIndex();

            if (onEdit && look && index >= 0)
                onEdit ([applyIndex, index] (model::VisualLook& target, juce::UndoManager* um) { applyIndex (target, index, um); },
                        true);
        };
        addAndMakeVisible (c.box);
    }

    void setUpKnob (Knob& k, const juce::String& name, std::function<void (model::VisualLook&, float, juce::UndoManager*)> apply)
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

            if (onEdit && look)
                onEdit ([applyValue, fraction] (model::VisualLook& target, juce::UndoManager* um) { applyValue (target, fraction, um); },
                        newTransaction);
        };
        addAndMakeVisible (k.dial);
    }

    // VisualLook's effect, interval and play mode names, which the lists above show
    // through TRANS: marked here so scripts/check-translations.py counts
    // their table entries as used. The rest (1/16, 8 fps, GIF) stay as they are.
    static constexpr const char* lookNames[] {
        NEEDS_TRANS ("None"), NEEDS_TRANS ("Shake"), NEEDS_TRANS ("Bounce"), NEEDS_TRANS ("Zoom"),
        NEEDS_TRANS ("Flash"), NEEDS_TRANS ("Spin"), NEEDS_TRANS ("Strobe"), NEEDS_TRANS ("Wobble"),
        NEEDS_TRANS ("1 bar"), NEEDS_TRANS ("Once"), NEEDS_TRANS ("Ping-pong")
    };

    visual::MediaCache& cache;
    model::Song previewSong { model::Song::create ("preview") };
    std::optional<model::VisualLook> look;

    juce::Rectangle<int> previewBounds;
    Combo effect, interval, loop, speed;
    Knob amount, opacity;
};

} // namespace carve::app

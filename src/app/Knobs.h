#pragma once

#include <functional>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "TouchUi.h"
#include "plugins/Parameter.h"

namespace carve::app
{

// The pieces of a knob-based plugin editor: a rotary knob for one value, a
// titled section holding rows of them, and a page that lays sections out in
// rows. The 4OSC and 808 editors are built out of these.
//
// Knobs rather than the labelled slider rows of ParameterRows.h because a
// synth has sixty-odd continuous values, and a row per value is a wall of
// text that scrolls off the window. A knob is a fifth of the width, and its
// *size* can say how much it matters: the master level and the filter cutoff
// are the big ones, the pulse width is not.
//
// A knob shows its name under itself and swaps that for the value while the
// mouse is over it, so the panel is not a grid of numbers that only matter
// one at a time.
//
// Nothing here knows about the engine: the knob over a plugin's parameter
// (plugins::Parameter) is in KnobPanel.h, which is this plus that one. Kept apart so the UI
// playground (src/playground) can show the knobs without the plugins.

enum class KnobSize { small, medium, large, xlarge };

//==============================================================================
// The rotary control itself: a juce::Slider that paints its own dial. A
// bipolar knob (pan, tune, an amount that goes both ways) fills its arc from
// the top rather than from the left, so the neutral position reads as such.
class RotaryDial : public juce::Slider
{
public:
    RotaryDial()
    {
        setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        setWantsKeyboardFocus (false);
        setRotaryParameters (juce::MathConstants<float>::pi * 1.25f,
                             juce::MathConstants<float>::pi * 2.75f, true);

        // A finger turning a knob goes up and down, as one scrolling does:
        // whatever view the knob is on stays where it is.
        setViewportIgnoreDragFlag (true);
    }

    void setBipolar (bool shouldBeBipolar)
    {
        bipolar = shouldBeBipolar;
        repaint();
    }

    // On a touch screen the knob turns with the finger's travel up and down,
    // as it does under a mouse -- and the further the finger has strayed
    // sideways from where it landed, the finer each pixel of that travel
    // turns it: off to the side, a few pixels a step. A pointer has a
    // modifier key for fine control; a finger has room. The desktop's own
    // drag is left exactly as it was.
    void mouseDown (const juce::MouseEvent& e) override
    {
        juce::Slider::mouseDown (e);

        if (isTouchUi)
        {
            lastDragY = e.position.y;
            dragProportion = valueToProportionOfLength (getValue());
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! isTouchUi || ! isEnabled())
        {
            juce::Slider::mouseDrag (e);
            return;
        }

        const auto sideways = std::abs (e.position.x - e.mouseDownPosition.x);
        const auto fineness = 1.0 + (double) sideways / finePixels;
        const auto travel = (double) (lastDragY - e.position.y);
        lastDragY = e.position.y;

        dragProportion = juce::jlimit (0.0, 1.0, dragProportion
                                                   + travel / ((double) getMouseDragSensitivity() * fineness));
        setValue (proportionOfLengthToValue (dragProportion), juce::sendNotificationSync);
    }

    // A hardware knob: a shaded cap with a pointer line, sitting in a ring of
    // scale marks. The marks are the value display -- the ones the value has
    // swept past light up in the accent colour, like an LED ring round a real
    // synth's encoder -- so the dial still reads at a glance from across the
    // window, which a bare pointer does not.
    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const auto radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
        const auto centre = bounds.getCentre();
        const auto params = getRotaryParameters();
        const auto proportion = (float) valueToProportionOfLength (getValue());
        const auto angle = params.startAngleRadians
                           + proportion * (params.endAngleRadians - params.startAngleRadians);
        const auto alpha = isEnabled() ? 1.0f : 0.4f;

        const auto zeroAngle = bipolar ? (params.startAngleRadians + params.endAngleRadians) * 0.5f
                                       : params.startAngleRadians;
        const auto litFrom = juce::jmin (zeroAngle, angle);
        const auto litTo = juce::jmax (zeroAngle, angle);

        // The scale: fewer marks on a small knob, where eleven would merge.
        const int numTicks = radius < 16.0f ? 9 : (radius < 26.0f ? 11 : 15);
        const auto tickOuter = radius - 0.5f;
        const auto tickInner = radius * 0.80f;
        const auto tickWidth = juce::jmax (1.2f, radius * 0.07f);
        const auto halfStep = 0.5f * (params.endAngleRadians - params.startAngleRadians) / (float) (numTicks - 1);

        for (int i = 0; i < numTicks; ++i)
        {
            const auto tickAngle = params.startAngleRadians
                                   + (float) i / (float) (numTicks - 1) * (params.endAngleRadians - params.startAngleRadians);

            // Lit once the value has reached halfway to it, so the ring grows
            // a mark at a time rather than lagging a whole mark behind.
            const bool lit = std::abs (angle - zeroAngle) > 0.001f
                              && tickAngle >= litFrom - halfStep && tickAngle <= litTo + halfStep;
            const bool isZero = std::abs (tickAngle - zeroAngle) < 0.001f;

            g.setColour ((lit ? palette::accent() : juce::Colour (isZero && bipolar ? 0xff6a6a72 : 0xff45454c))
                             .withMultipliedAlpha (alpha));
            g.drawLine (juce::Line<float> (centre.getPointOnCircumference (tickInner, tickAngle),
                                           centre.getPointOnCircumference (tickOuter, tickAngle)),
                        tickWidth);
        }

        // The cap, lit from above: a soft shadow under it, a body that runs
        // from a light top edge to a dark bottom one, and a slightly dished
        // face inside that bevel.
        const auto capRadius = radius * 0.66f;
        const auto cap = juce::Rectangle<float> (capRadius * 2.0f, capRadius * 2.0f).withCentre (centre);

        g.setColour (juce::Colours::black.withAlpha (0.45f * alpha));
        g.fillEllipse (cap.translated (0.0f, radius * 0.08f).expanded (radius * 0.04f));

        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff6a6a73).withMultipliedAlpha (alpha), cap.getCentreX(), cap.getY(),
                                                 juce::Colour (0xff1e1e22).withMultipliedAlpha (alpha), cap.getCentreX(), cap.getBottom(),
                                                 false));
        g.fillEllipse (cap);

        const auto face = cap.reduced (juce::jmax (1.5f, capRadius * 0.14f));
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2a2a30).withMultipliedAlpha (alpha), face.getCentreX(), face.getY(),
                                                 juce::Colour (0xff3e3e46).withMultipliedAlpha (alpha), face.getCentreX(), face.getBottom(),
                                                 false));
        g.fillEllipse (face);

        g.setColour (juce::Colours::black.withAlpha (0.6f * alpha));
        g.drawEllipse (cap, 1.0f);

        // The pointer: a line from near the middle to the bevel, white, with
        // a dark edge under it so it stays legible over the light top.
        const auto pointerWidth = juce::jmax (1.6f, radius * 0.09f);
        const juce::Line<float> pointer (centre.getPointOnCircumference (capRadius * 0.28f, angle),
                                         centre.getPointOnCircumference (capRadius * 0.92f, angle));
        g.setColour (juce::Colours::black.withAlpha (0.5f * alpha));
        g.drawLine (pointer, pointerWidth + 1.5f);
        g.setColour (juce::Colour (0xfff0f0f4).withMultipliedAlpha (alpha));
        g.drawLine (pointer, pointerWidth);
    }

private:
    bool bipolar = false;

    // Sideways distance that halves the knob's speed, then thirds it, ...
    static constexpr double finePixels = 60.0;
    float lastDragY = 0.0f;
    double dragProportion = 0.0;
};

//==============================================================================
// A knob's value, shown above the finger turning it. Under a mouse the value
// takes the place of the knob's name beneath it, but a finger on a knob covers
// the knob and its label both, so on a touch screen the value also floats
// clear of the hand, over everything else in the window.
class ValueBubble : public juce::Component
{
public:
    ValueBubble()
    {
        setInterceptsMouseClicks (false, false);
    }

    void show (juce::Component& over, const juce::String& text)
    {
        auto* top = over.getTopLevelComponent();

        if (top == nullptr)
            return;

        if (getParentComponent() != top)
            top->addAndMakeVisible (*this);

        valueText = text;

        const auto font = uiFont (fonts::normal, juce::Font::bold);
        const auto width = juce::GlyphArrangement::getStringWidthInt (font, text) + 20;
        const auto knob = top->getLocalArea (&over, over.getLocalBounds());

        // A finger's height above the knob, so the hand turning it is not on
        // top of the number; below it, if the knob is too near the top.
        auto bounds = juce::Rectangle<int> (juce::jmax (width, 48), height)
                          .withCentre ({ knob.getCentreX(), knob.getY() - fingerClearance - height / 2 });

        if (bounds.getY() < 0)
            bounds.setCentre (knob.getCentreX(), knob.getBottom() + fingerClearance + height / 2);

        setBounds (bounds.constrainedWithin (top->getLocalBounds()));
        setVisible (true);
        toFront (false);
        repaint();
    }

    void hide()
    {
        if (auto* parent = getParentComponent())
            parent->removeChildComponent (this);
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xf0101014));
        g.fillRoundedRectangle (area, 6.0f);
        g.setColour (palette::accent());
        g.drawRoundedRectangle (area, 6.0f, 1.5f);
        g.setColour (juce::Colours::white);
        g.setFont (uiFont (fonts::normal, juce::Font::bold));
        g.drawText (valueText, getLocalBounds(), juce::Justification::centred, false);
    }

private:
    static constexpr int height = 30;
    static constexpr int fingerClearance = 40;
    juce::String valueText;
};

//==============================================================================
// A dial with its name under it. Which value it edits is the subclass's
// business; this handles the size, the label and the value-on-hover.
class Knob : public juce::Component
{
public:
    Knob (const juce::String& knobName, KnobSize knobSize)
        : name (knobName), size (knobSize)
    {
        label.setText (name, juce::dontSendNotification);
        label.setFont (uiFont (labelFontHeight));
        label.setJustificationType (juce::Justification::centred);
        label.setColour (juce::Label::textColourId, juce::Colour (nameColour));
        label.setInterceptsMouseClicks (false, false);

        // Hover on the dial counts as hover on the knob: that is where the
        // value is shown.
        dial.addMouseListener (this, false);

        addAndMakeVisible (dial);
        addAndMakeVisible (label);
    }

    ~Knob() override
    {
        dial.removeMouseListener (this);
    }

    // Pulls the dial back into line with whatever it edits.
    virtual void refresh() = 0;

    static int getDiameter (KnobSize s)
    {
        switch (s)
        {
            case KnobSize::small:  return 26;
            case KnobSize::medium: return 36;
            case KnobSize::large:  return 48;
            case KnobSize::xlarge: return 64;
        }

        return 36;
    }

    // Wide enough for the dial and, if it is longer, the name.
    int getPreferredWidth() const
    {
        const auto textWidth = juce::GlyphArrangement::getStringWidthInt (
                                   juce::Font (uiFont (labelFontHeight)), name) + 6;
        return juce::jmax (getDiameter (size) + 14, textWidth);
    }

    int getPreferredHeight() const
    {
        return getDiameter (size) + labelHeight + 2;
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto labelArea = area.removeFromBottom (labelHeight);

        // A value string can be longer than the name the cell was sized for;
        // let it spill over the gaps either side rather than clip.
        label.setBounds (labelArea.expanded (8, 0));

        const int diameter = getDiameter (size);
        dial.setBounds (juce::Rectangle<int> (diameter, diameter).withCentre (area.getCentre()));
    }

    void mouseEnter (const juce::MouseEvent&) override  { hovering = true;  updateLabel(); }
    void mouseExit (const juce::MouseEvent&) override   { hovering = false; updateLabel(); }

    // From the dial, which this listens to: a press shows the value at once,
    // before it has changed, and letting go puts the bubble away.
    void mouseDown (const juce::MouseEvent&) override  { updateLabel(); }
    void mouseUp (const juce::MouseEvent&) override
    {
        bubble.hide();
        updateLabel();
    }

protected:
    static constexpr float labelFontHeight = fonts::small;
    static constexpr int labelHeight = 15;

    // What to show in place of the name while the mouse is over the knob.
    virtual juce::String getValueText() = 0;

    void updateLabel()
    {
        const bool held = dial.isMouseButtonDown();
        const bool showValue = hovering || held;
        const auto text = showValue ? getValueText() : name;
        label.setText (text, juce::dontSendNotification);
        label.setColour (juce::Label::textColourId, juce::Colour (showValue ? valueColour : nameColour));

        if (isTouchUi && held)
            bubble.show (dial, text);
        else
            bubble.hide();
    }

    RotaryDial dial;

private:
    static constexpr juce::uint32 nameColour = 0xffb8b8c0;
    static constexpr juce::uint32 valueColour = 0xfff0f0f4;

    juce::String name;
    KnobSize size;
    juce::Label label;
    bool hovering = false;
    ValueBubble bubble;   // on a touch screen only

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Knob)
};


//==============================================================================
// A value a knob edits through 0..1, owning its own taper and value text:
// what a plugin parameter looks like to its editor, with the engine left
// out. KnobPanel.h has the one over a plugins::Parameter; a host
// without the engine (src/playground) brings its own.
//
// Every call is from the message thread. Once isAvailable() says false (the
// plugin was deleted under an open editor) the knob calls nothing else.
class KnobParameter
{
public:
    virtual ~KnobParameter() = default;

    virtual bool isAvailable() const                    { return true; }

    virtual float getNormalisedValue() const = 0;
    virtual void setNormalisedValue (float) = 0;
    virtual std::optional<float> getNormalisedDefault() const = 0;

    // Its range crosses zero: the knob fills from the top.
    virtual bool isBipolar() const = 0;

    // The value as text, with its unit.
    virtual juce::String getValueText() const = 0;

    // A drag, so it can be one undo step and one automation write.
    virtual void beginGesture()                         {}
    virtual void endGesture()                           {}
};

// A KnobParameter as a knob.
class NormalisedKnob : public Knob
{
public:
    NormalisedKnob (std::shared_ptr<KnobParameter> parameterToEdit, const juce::String& displayName, KnobSize knobSize)
        : Knob (displayName, knobSize),
          parameter (std::move (parameterToEdit))
    {
        dial.setRange (0.0, 1.0);

        if (parameter->isAvailable())
        {
            dial.setBipolar (parameter->isBipolar());

            if (const auto defaultValue = parameter->getNormalisedDefault())
                dial.setDoubleClickReturnValue (true, *defaultValue);
        }

        dial.onDragStart = [this]
        {
            if (parameter->isAvailable())
                parameter->beginGesture();
        };
        dial.onDragEnd = [this]
        {
            if (parameter->isAvailable())
                parameter->endGesture();

            updateLabel();
        };
        dial.onValueChange = [this]
        {
            if (isRefreshing || ! parameter->isAvailable())
                return;

            parameter->setNormalisedValue ((float) dial.getValue());
            updateLabel();
        };

        refresh();
    }

    void refresh() override
    {
        if (! parameter->isAvailable() || dial.isMouseButtonDown())
            return;

        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
        dial.setValue (parameter->getNormalisedValue(), juce::dontSendNotification);

        if (dial.isMouseOver())
            updateLabel();
    }

protected:
    juce::String getValueText() override
    {
        return parameter->isAvailable() ? parameter->getValueText() : juce::String();
    }

private:
    std::shared_ptr<KnobParameter> parameter;
    bool isRefreshing = false;
};


//==============================================================================
// A numeric plugin-state property as a knob. Unlike a parameter this carries
// no range of its own, so the caller supplies one.
class PropertyKnob : public Knob
{
public:
    // `undo`: the song's UndoManager, for a property of a plugin's tree in
    // the song (ModelBound::getEditState): a drag, or a run of wheel or key
    // nudges, is one undo step.
    PropertyKnob (juce::ValueTree stateToEdit, const juce::Identifier& propertyToEdit,
                  const juce::String& displayName, KnobSize knobSize,
                  double minimum, double maximum, double interval, const juce::String& valueSuffix,
                  std::function<bool()> isAliveCheck, double defaultValueToUse,
                  juce::UndoManager* undo = nullptr)
        : Knob (displayName, knobSize),
          state (std::move (stateToEdit)),
          property (propertyToEdit),
          defaultValue (defaultValueToUse),
          isAlive (std::move (isAliveCheck)),
          undoManager (undo),
          undoName (displayName)
    {
        dial.setRange (minimum, maximum, interval);
        dial.setTextValueSuffix (valueSuffix);
        dial.setDoubleClickReturnValue (true, defaultValue);
        dial.onDragStart = [this]
        {
            dragging = true;
            if (undoManager != nullptr)
                undoManager->beginNewTransaction (undoName);
        };
        dial.onDragEnd = [this] { dragging = false; updateLabel(); };
        dial.onValueChange = [this]
        {
            if (isRefreshing || ! isAlive())
                return;

            if (undoManager != nullptr && ! dragging)
                plugins::beginEditStep (*undoManager, this, undoName);
            state.setProperty (property, dial.getValue(), undoManager);
            updateLabel();
        };

        refresh();
    }

    void refresh() override
    {
        if (! isAlive() || dial.isMouseButtonDown())
            return;

        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
        dial.setValue ((double) state.getProperty (property, defaultValue), juce::dontSendNotification);

        if (dial.isMouseOver())
            updateLabel();
    }

protected:
    juce::String getValueText() override
    {
        return dial.getTextFromValue (dial.getValue());
    }

private:
    juce::ValueTree state;
    juce::Identifier property;
    double defaultValue = 0.0;
    std::function<bool()> isAlive;
    juce::UndoManager* undoManager = nullptr;
    juce::String undoName;
    bool isRefreshing = false, dragging = false;
};

//==============================================================================
// A knob over a plain value that something else owns -- a model property the
// caller writes itself. Reports only when a gesture is over: on release, on
// a double-click back to the default, never during a drag. For the values
// whose every change is expensive (the singer re-synthesises its whole part),
// where a drag should be one change, not fifty.
class ValueKnob : public Knob
{
public:
    std::function<void (double)> onCommit;

    // Every value the dial passes through, drag included: for what can follow
    // a drag cheaply (a level, a preview) while the edit waits for onCommit.
    std::function<void (double)> onLiveChange;

    ValueKnob (const juce::String& displayName, KnobSize knobSize,
               double minimum, double maximum, double interval, double defaultValue, bool isBipolar)
        : Knob (displayName, knobSize)
    {
        dial.setRange (minimum, maximum, interval);
        dial.setDoubleClickReturnValue (true, defaultValue);
        dial.setValue (defaultValue, juce::dontSendNotification);
        dial.setBipolar (isBipolar);

        dial.onDragStart = [this] { dragging = true; };
        dial.onDragEnd = [this]
        {
            dragging = false;
            commit();
            updateLabel();
        };
        dial.onValueChange = [this]
        {
            updateLabel();

            if (onLiveChange && ! isRefreshing)
                onLiveChange (dial.getValue());

            // A drag commits once, at its end; anything else -- the
            // double-click reset -- is a whole gesture already.
            if (! dragging && ! isRefreshing)
                commit();
        };
    }

    // Shows the owner's value, unless the dial is being turned.
    void setValue (double value)
    {
        if (dragging || dial.isMouseButtonDown())
            return;

        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
        dial.setValue (value, juce::dontSendNotification);
        lastCommitted = value;
    }

    double getValue() const  { return dial.getValue(); }

    void setDialTooltip (const juce::String& tip)  { dial.setTooltip (tip); }

    // " Hz", " ms": shown after the value while it is on show.
    void setValueSuffix (const juce::String& suffix)  { dial.setTextValueSuffix (suffix); }

    void refresh() override {}

protected:
    juce::String getValueText() override
    {
        return dial.getTextFromValue (dial.getValue());
    }

private:
    void commit()
    {
        const auto value = dial.getValue();

        if (std::abs (value - lastCommitted) < 1.0e-9)
            return;   // a click with no movement is not an edit

        lastCommitted = value;

        if (onCommit)
            onCommit (value);
    }

    bool dragging = false, isRefreshing = false;
    double lastCommitted = std::numeric_limits<double>::quiet_NaN();
};

//==============================================================================
// The controls a section's title band can hold, for the settings that are
// not continuous: a plain-property menu and a plain-property switch. No name
// label -- "Sine", "Low Pass", "Poly" say what they are, and the band is
// narrow.
class HeaderControl
{
public:
    virtual ~HeaderControl() = default;

    virtual juce::Component& getComponent() = 0;
    virtual void refresh() = 0;
    virtual int getPreferredWidth() const = 0;
};

// `values` are the property values behind the menu entries, so a setting
// stored as 12/24 rather than 0/1 still reads naturally. `defaultValue` is what
// the *plugin* falls back to while the property is absent from the tree -- a
// freshly made synth has none of them yet, and reading the raw property in
// that state showed 0 ("Off") for settings the engine defaults to something
// else, like osc 1's sine.
class PropertyChoiceBox : public juce::ComboBox,
                          public HeaderControl
{
public:
    PropertyChoiceBox (juce::ValueTree stateToEdit, const juce::Identifier& propertyToEdit,
                       const juce::StringArray& choiceNames, juce::Array<int> choiceValues,
                       std::function<bool()> isAliveCheck, int defaultValueToUse,
                       juce::UndoManager* undo = nullptr)
        : state (std::move (stateToEdit)),
          property (propertyToEdit),
          values (std::move (choiceValues)),
          defaultValue (defaultValueToUse),
          isAlive (std::move (isAliveCheck)),
          undoManager (undo)
    {
        addItemList (choiceNames, 1);
        setWantsKeyboardFocus (false);

        // Wide enough for the longest entry beside the arrow.
        for (const auto& name : choiceNames)
            width = juce::jmax (width, juce::GlyphArrangement::getStringWidthInt (
                                           juce::Font (uiFont (fonts::row)), name) + 46);

        onChange = [this]
        {
            if (isRefreshing || ! isAlive())
                return;

            const int index = getSelectedItemIndex();

            if (juce::isPositiveAndBelow (index, values.size()))
            {
                if (undoManager != nullptr)
                    undoManager->beginNewTransaction (getText());
                state.setProperty (property, values[index], undoManager);
            }
        };

        refresh();
    }

    PropertyChoiceBox (juce::ValueTree stateToEdit, const juce::Identifier& propertyToEdit,
                       const juce::StringArray& choiceNames,
                       std::function<bool()> isAliveCheck, int defaultValueToUse = 0,
                       juce::UndoManager* undo = nullptr)
        : PropertyChoiceBox (std::move (stateToEdit), propertyToEdit, choiceNames,
                             makeIndexValues (choiceNames.size()), std::move (isAliveCheck),
                             defaultValueToUse, undo)
    {
    }

    juce::Component& getComponent() override  { return *this; }
    int getPreferredWidth() const override    { return width; }

    void refresh() override
    {
        if (! isAlive())
            return;

        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
        setSelectedItemIndex (juce::jmax (0, values.indexOf ((int) state.getProperty (property, defaultValue))),
                              juce::dontSendNotification);
    }

private:
    static juce::Array<int> makeIndexValues (int count)
    {
        juce::Array<int> result;

        for (int i = 0; i < count; ++i)
            result.add (i);

        return result;
    }

    juce::ValueTree state;
    juce::Identifier property;
    juce::Array<int> values;
    int defaultValue = 0;
    std::function<bool()> isAlive;
    juce::UndoManager* undoManager = nullptr;
    int width = 60;
    bool isRefreshing = false;
};

class PropertyToggleButton : public juce::ToggleButton,
                             public HeaderControl
{
public:
    PropertyToggleButton (juce::ValueTree stateToEdit, const juce::Identifier& propertyToEdit,
                          const juce::String& buttonText, std::function<bool()> isAliveCheck,
                          bool defaultValueToUse = false, juce::UndoManager* undo = nullptr)
        : juce::ToggleButton (buttonText),
          state (std::move (stateToEdit)),
          property (propertyToEdit),
          defaultValue (defaultValueToUse),
          isAlive (std::move (isAliveCheck)),
          undoManager (undo)
    {
        setWantsKeyboardFocus (false);
        width = juce::GlyphArrangement::getStringWidthInt (
                    juce::Font (uiFont (fonts::row)), buttonText) + 30;

        onClick = [this]
        {
            if (isRefreshing || ! isAlive())
                return;

            if (undoManager != nullptr)
                undoManager->beginNewTransaction (getButtonText());
            state.setProperty (property, getToggleState(), undoManager);
        };

        refresh();
    }

    juce::Component& getComponent() override  { return *this; }
    int getPreferredWidth() const override    { return width; }

    void refresh() override
    {
        if (! isAlive())
            return;

        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
        setToggleState ((bool) state.getProperty (property, defaultValue), juce::dontSendNotification);
    }

private:
    juce::ValueTree state;
    juce::Identifier property;
    bool defaultValue = false;
    std::function<bool()> isAlive;
    juce::UndoManager* undoManager = nullptr;
    int width = 40;
    bool isRefreshing = false;
};

//==============================================================================
// How boxes of these widths, `gap` apart, break into lines no wider than
// `available`: how many go on each. One line where they all fit, which is how
// every panel is drawn that has the width it asks for; the rest is for a
// phone, whose screen is narrower than most of them. Broken, the lines are as
// even as they can be, so that no box is left on its own under a full line.
inline std::vector<int> breakIntoLines (const std::vector<int>& widths, int gap, int available)
{
    const auto fill = [&] (int most)
    {
        std::vector<int> lines;
        int used = 0;

        for (const auto width : widths)
        {
            if (lines.empty() || lines.back() == most || used + gap + width > available)
            {
                lines.push_back (1);
                used = width;
            }
            else
            {
                ++lines.back();
                used += gap + width;
            }
        }

        return lines;
    };

    const auto count = (int) widths.size();
    auto lines = fill (count);

    for (int most = count - 1; most > 0; --most)
    {
        const auto evener = fill (most);

        if (evener.size() > lines.size())
            break;

        lines = evener;
    }

    return lines;
}

//==============================================================================
// A titled box of knobs, in rows, with room in the title band for the few
// settings that are not knobs. Rows are left-aligned by default; a drum's
// column of knobs reads better centred. Narrower than getPreferredWidth, the
// title band and the rows break into more lines (getHeightFor).
class KnobSection : public juce::Component
{
public:
    explicit KnobSection (const juce::String& sectionTitle)
        : title (sectionTitle)
    {
    }

    // A control for the title band, after the title.
    void addHeaderControl (std::unique_ptr<HeaderControl> control)
    {
        addAndMakeVisible (control->getComponent());
        headerControls.push_back (std::move (control));
    }

    Knob& addKnob (std::unique_ptr<Knob> knob)
    {
        if (rows.empty())
            rows.emplace_back();

        auto& added = *knob;
        addAndMakeVisible (added);
        rows.back().push_back (std::move (knob));
        return added;
    }

    void newRow()
    {
        rows.emplace_back();
    }

    void setCentred (bool shouldCentreRows)  { centred = shouldCentreRows; }
    void setDrawsBackground (bool should)     { drawsBackground = should; }

    void refresh()
    {
        for (auto& control : headerControls)
            control->refresh();

        for (auto& row : rows)
            for (auto& knob : row)
                knob->refresh();
    }

    int getPreferredWidth() const
    {
        int width = 0;

        if (hasHeader())
        {
            int header = title.isEmpty() ? 0 : getTitleWidth() + headerGap;

            for (auto& control : headerControls)
                header += control->getPreferredWidth() + headerGap;

            width = header - headerGap;
        }

        for (auto& row : rows)
        {
            int rowWidth = 0;

            for (auto& knob : row)
                rowWidth += knob->getPreferredWidth() + knobGap;

            width = juce::jmax (width, rowWidth - knobGap);
        }

        return width + padding * 2;
    }

    int getPreferredHeight() const  { return getHeightFor (getPreferredWidth()); }

    int getHeightFor (int width) const
    {
        return arrange (width, [] (juce::Component&, juce::Rectangle<int>) {});
    }

    void paint (juce::Graphics& g) override
    {
        if (drawsBackground)
        {
            g.setColour (juce::Colour (0xff2a2a31));
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 3.0f);
        }

        if (title.isNotEmpty())
        {
            g.setColour (palette::accent());
            g.setFont (getTitleFont());
            g.drawText (title, getLocalBounds().removeFromTop (headerHeight).reduced (padding + 2, 0),
                        juce::Justification::centredLeft);
        }
    }

    void resized() override
    {
        arrange (getWidth(), [] (juce::Component& child, juce::Rectangle<int> bounds) { child.setBounds (bounds); });
    }

private:
    static constexpr int headerHeight = 26;
    static constexpr int headerControlHeight = 22;
    static constexpr int headerGap = 6;
    static constexpr int padding = 6;
    static constexpr int rowGap = 4;
    static constexpr int knobGap = 2;

    // Gives each child its place in a box this wide, and returns the height
    // that takes: one walk for both, so the two cannot disagree.
    template <typename Place>
    int arrange (int width, Place&& place) const
    {
        const int inner = juce::jmax (0, width - padding * 2);
        int y = padding;

        if (hasHeader())
        {
            int x = title.isEmpty() ? 0 : getTitleWidth() + headerGap;

            for (auto& control : headerControls)
            {
                const int w = juce::jmin (inner, control->getPreferredWidth());

                if (x > 0 && x + w > inner)
                {
                    x = 0;
                    y += headerHeight;
                }

                place (control->getComponent(),
                       juce::Rectangle<int> (padding + x, y + (headerHeight - headerControlHeight) / 2, w, headerControlHeight));
                x += w + headerGap;
            }

            y += headerHeight;
        }

        for (auto& row : rows)
        {
            std::vector<int> widths;

            for (auto& knob : row)
                widths.push_back (knob->getPreferredWidth());

            // A row that only takes some of the padding stays whole, as the
            // Drum Synth's Kick does in the columns it is given.
            const int whole = std::accumulate (widths.begin(), widths.end(), knobGap * ((int) widths.size() - 1));
            const int available = whole <= width - (centred ? 0 : padding) ? whole : inner;
            size_t next = 0;

            for (const auto count : breakIntoLines (widths, knobGap, available))
            {
                int lineWidth = -knobGap, lineHeight = 0;

                for (size_t i = next; i < next + (size_t) count; ++i)
                {
                    lineWidth += widths[i] + knobGap;
                    lineHeight = juce::jmax (lineHeight, row[i]->getPreferredHeight());
                }

                int x = padding + (centred ? (inner - lineWidth) / 2 : 0);

                // Bottom-aligned, so a row of mixed sizes keeps its labels on one line.
                for (const auto end = next + (size_t) count; next < end; ++next)
                {
                    const int h = row[next]->getPreferredHeight();
                    place (*row[next], juce::Rectangle<int> (x, y + lineHeight - h, widths[next], h));
                    x += widths[next] + knobGap;
                }

                y += lineHeight + rowGap;
            }

            if (row.empty())
                y += rowGap;
        }

        return y - rowGap + padding;
    }

    bool hasHeader() const  { return title.isNotEmpty() || ! headerControls.empty(); }

    static juce::Font getTitleFont()
    {
        return juce::Font (uiFont (fonts::row, juce::Font::bold));
    }

    int getTitleWidth() const
    {
        return juce::GlyphArrangement::getStringWidthInt (getTitleFont(), title) + 4;
    }

    juce::String title;
    std::vector<std::unique_ptr<HeaderControl>> headerControls;
    std::vector<std::vector<std::unique_ptr<Knob>>> rows;
    bool centred = false;
    bool drawsBackground = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KnobSection)
};

//==============================================================================
// Sections laid out in rows. Each section gets its preferred width plus an
// equal share of whatever the row has left over, and the height of the
// tallest section in its row, so a row's boxes line up along both edges.
// Narrower than getPreferredWidth, a row breaks into more (getHeightFor).
class KnobPage : public juce::Component
{
public:
    KnobPage() = default;

    KnobSection& add (std::unique_ptr<KnobSection> section)
    {
        if (rows.empty())
            rows.emplace_back();

        auto& added = *section;
        addAndMakeVisible (added);
        rows.back().push_back (std::move (section));
        return added;
    }

    void newRow()
    {
        rows.emplace_back();
    }

    void refresh()
    {
        for (auto& row : rows)
            for (auto& section : row)
                section->refresh();
    }

    int getPreferredWidth() const
    {
        int width = 0;

        for (auto& row : rows)
        {
            int rowWidth = 0;

            for (auto& section : row)
                rowWidth += section->getPreferredWidth() + gap;

            width = juce::jmax (width, rowWidth - gap);
        }

        return width + margin * 2;
    }

    int getPreferredHeight() const  { return getHeightFor (getPreferredWidth()); }

    int getHeightFor (int width) const
    {
        return arrange (width, [] (juce::Component&, juce::Rectangle<int>) {});
    }

    void resized() override
    {
        arrange (getWidth(), [] (juce::Component& child, juce::Rectangle<int> bounds) { child.setBounds (bounds); });
    }

private:
    static constexpr int margin = 6;
    static constexpr int gap = 6;

    // As KnobSection's.
    template <typename Place>
    int arrange (int width, Place&& place) const
    {
        const int inner = juce::jmax (0, width - margin * 2);
        int y = margin;

        for (auto& row : rows)
        {
            std::vector<int> widths;

            for (auto& section : row)
                widths.push_back (juce::jmin (inner, section->getPreferredWidth()));

            size_t next = 0;

            for (const auto count : breakIntoLines (widths, gap, inner))
            {
                const auto end = next + (size_t) count;
                int used = -gap, height = 0;

                for (size_t i = next; i < end; ++i)
                    used += widths[i] + gap;

                const int extra = juce::jmax (0, inner - used) / count;

                for (size_t i = next; i < end; ++i)
                    height = juce::jmax (height, row[i]->getHeightFor (widths[i] + extra));

                for (int x = margin; next < end; ++next)
                {
                    place (*row[next], juce::Rectangle<int> (x, y, widths[next] + extra, height));
                    x += widths[next] + extra + gap;
                }

                y += height + gap;
            }
        }

        return y - gap + margin;
    }

    std::vector<std::vector<std::unique_ptr<KnobSection>>> rows;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KnobPage)
};

} // namespace carve::app

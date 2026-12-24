#pragma once

#include <cmath>
#include <limits>

#include <juce_gui_basics/juce_gui_basics.h>

#include "FaderTaper.h"

#include "Fonts.h"

namespace carve::app
{

//==============================================================================
// The mixer's sliders, drawn as the hardware the knobs (RotaryDial) already
// look like: a cap riding in a slot cut into the panel, lit from above.
//
// A vertical slider is a channel fader -- the mixer has no other kind -- in
// tracktion's fader-position space, so its scale is marked in decibels at the
// positions tracktion puts them. A horizontal one is a pan or a send: a small
// cap in a short slot. Either way the stretch of slot between the zero point
// and the cap glows in the app's orange, like the swept marks round a knob,
// from the middle for a bipolar range (pan), from the bottom or left for the
// rest.
//
// Two faders are marked out from the rest (see setKind): the master's cap is
// a muted red, the one fader on the panel that is not like the others, as on
// a desk; a track's is a size smaller than a bus's, since there are many of
// them and they are the ones the eye skims past to find the buses.
//
// The strips' buttons (see setKeyKind) are keys of the same panel, all of
// them, so a strip reads as one piece of hardware rather than a fader with
// some app buttons under it: raised and dark, pressing in under the finger.
// The mute and solo switches light when on -- amber for mute, green for
// solo, the colours a desk uses for them -- so a strip's state reads from
// across the window rather than from a slightly lighter shade of grey. A
// key that deletes something warms to red under the pointer, a last word
// before it is pressed.
//
// Everything else is drawn as CarveLookAndFeel draws it, so labels, menus
// and anything unmarked are unchanged.
class FaderLookAndFeel : public CarveLookAndFeel
{
public:
    enum class FaderKind { bus, track, master };

    // Stamped on the slider, so the one look-and-feel the whole mixer shares
    // can tell its faders apart. Unmarked is a bus: groups and returns.
    static void setKind (juce::Slider& slider, FaderKind kind)
    {
        slider.getProperties().set (kindProperty, (int) kind);
    }

    // plain: a key that does something; mute, solo: a switch that lights;
    // remove: a key that deletes the strip it is on.
    enum class KeyKind { none, plain, mute, solo, remove };

    static void setKeyKind (juce::Button& button, KeyKind kind)
    {
        button.getProperties().set (keyProperty, (int) kind);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                               bool isHighlighted, bool isDown) override
    {
        const auto kind = keyKindOf (button);

        if (kind == KeyKind::none)
        {
            CarveLookAndFeel::drawButtonBackground (g, button, backgroundColour, isHighlighted, isDown);
            return;
        }

        const auto alpha = button.isEnabled() ? 1.0f : 0.4f;
        const bool on = isLitSwitch (kind) && button.getToggleState();
        const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f, 0.5f);
        const auto key = on || isDown ? bounds.withTrimmedTop (1.0f) : bounds.withTrimmedBottom (1.0f);
        const auto corner = 3.0f;

        // The shadow a raised key casts; a pressed one sits flush.
        if (! on && ! isDown)
        {
            g.setColour (juce::Colours::black.withAlpha (0.5f * alpha));
            g.fillRoundedRectangle (bounds.withTrimmedTop (1.0f), corner);
        }

        if (on)
        {
            const auto lit = juce::Colour (kind == KeyKind::mute ? muteColour : soloColour);
            g.setGradientFill (juce::ColourGradient (lit.brighter (isHighlighted ? 0.25f : 0.1f).withMultipliedAlpha (alpha),
                                                     0.0f, key.getY(),
                                                     lit.darker (0.35f).withMultipliedAlpha (alpha),
                                                     0.0f, key.getBottom(), false));
            g.fillRoundedRectangle (key, corner);

            // The glow round a lit key, and a hot spot along its top.
            g.setColour (lit.withAlpha (0.35f * alpha));
            g.drawRoundedRectangle (key.expanded (1.0f), corner + 1.0f, 1.5f);
            g.setColour (juce::Colours::white.withAlpha (0.25f * alpha));
            g.drawHorizontalLine ((int) key.getY() + 1, key.getX() + corner, key.getRight() - corner);
        }
        else
        {
            const auto top = juce::Colour (! isHighlighted ? 0xff44444c
                                           : kind == KeyKind::remove ? 0xff6a3a37
                                                                     : 0xff4e4e57);
            g.setGradientFill (juce::ColourGradient (top.withMultipliedAlpha (alpha), 0.0f, key.getY(),
                                                     juce::Colour (0xff26262b).withMultipliedAlpha (alpha),
                                                     0.0f, key.getBottom(), false));
            g.fillRoundedRectangle (key, corner);
            g.setColour (juce::Colours::white.withAlpha (0.1f * alpha));
            g.drawHorizontalLine ((int) key.getY() + 1, key.getX() + corner, key.getRight() - corner);
        }

        g.setColour (juce::Colours::black.withAlpha (0.65f * alpha));
        g.drawRoundedRectangle (key, corner, 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& button, bool isHighlighted, bool isDown) override
    {
        const auto kind = keyKindOf (button);

        if (kind == KeyKind::none)
        {
            CarveLookAndFeel::drawButtonText (g, button, isHighlighted, isDown);
            return;
        }

        const auto alpha = button.isEnabled() ? 1.0f : 0.4f;
        const bool on = isLitSwitch (kind) && button.getToggleState();
        auto area = button.getLocalBounds();

        if (on || isDown)
            area = area.withTrimmedTop (1);
        else
            area = area.withTrimmedBottom (1);

        if (isLitSwitch (kind))
        {
            // A single letter, bold, so M and S are told apart at a glance.
            g.setFont (juce::Font (uiFont (fonts::normal, juce::Font::bold)));
            g.setColour ((on ? juce::Colour (0xff1a1a1e) : juce::Colour (isHighlighted ? 0xffb8b8c0 : 0xff8a8a94))
                             .withMultipliedAlpha (alpha));
            g.drawText (button.getButtonText(), area, juce::Justification::centred, false);
            return;
        }

        // A word -- a group's name -- in the colour the button was given,
        // which is how the group button tells "none" from a named group.
        const auto colour = button.findColour (juce::TextButton::textColourOffId);
        g.setFont (getTextButtonFont (button, button.getHeight()));
        g.setColour ((isHighlighted ? colour.brighter (0.3f) : colour).withMultipliedAlpha (alpha));
        g.drawFittedText (button.getButtonText(), area.reduced (4, 0), juce::Justification::centred, 1, 0.8f);
    }

    // A fader that is moved from where it is goes its whole travel in 250
    // pixels unless told otherwise, however long it is. Under a finger, which
    // is on the cap, it has to go exactly as far as the finger does.
    juce::Slider::SliderLayout getSliderLayout (juce::Slider& slider) override
    {
        const auto layout = CarveLookAndFeel::getSliderLayout (slider);

        if (isTouchUi && slider.getSliderStyle() == juce::Slider::LinearVertical && layout.sliderBounds.getHeight() > 0)
            slider.setMouseDragSensitivity (layout.sliderBounds.getHeight());

        return layout;
    }

    int getSliderThumbRadius (juce::Slider& slider) override
    {
        // How far the travel stops short of the ends: half a cap, so the cap
        // never hangs out of its slot at either extreme.
        return slider.isVertical() ? capSizeFor (slider).y / 2 : panCapWidth / 2;
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           juce::Slider::SliderStyle style, juce::Slider& slider) override
    {
        if (style != juce::Slider::LinearVertical && style != juce::Slider::LinearHorizontal)
        {
            CarveLookAndFeel::drawLinearSlider (g, x, y, width, height, sliderPos,
                                                minSliderPos, maxSliderPos, style, slider);
            return;
        }

        const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat();
        const auto alpha = slider.isEnabled() ? 1.0f : 0.4f;

        if (style == juce::Slider::LinearVertical)
            drawFader (g, bounds, sliderPos, slider, alpha);
        else
            drawSmallSlider (g, bounds, sliderPos, slider, alpha);
    }

private:
    static inline const juce::Identifier kindProperty { "carveFaderKind" };
    static inline const juce::Identifier keyProperty { "carveKeyKind" };

    static constexpr juce::uint32 muteColour = 0xffd9a53a;   // amber
    static constexpr juce::uint32 soloColour = 0xff62b866;   // green

    static bool isLitSwitch (KeyKind kind)  { return kind == KeyKind::mute || kind == KeyKind::solo; }

    static KeyKind keyKindOf (juce::Button& button)
    {
        return (KeyKind) (int) button.getProperties().getWithDefault (keyProperty, (int) KeyKind::none);
    }

    static FaderKind kindOf (juce::Slider& slider)
    {
        return (FaderKind) (int) slider.getProperties().getWithDefault (kindProperty, (int) FaderKind::bus);
    }

    // A fader cap's width and height.
    static juce::Point<int> capSizeFor (juce::Slider& slider)
    {
        return kindOf (slider) == FaderKind::track ? juce::Point<int> (24, 24)
                                                   : juce::Point<int> (30, 30);
    }

    // The shades a cap is made of, light top edge to dark bottom one, and the
    // two halves of its dished face.
    struct CapColours
    {
        juce::uint32 bodyTop, bodyBottom, upperTop, upperBottom, lowerTop, lowerBottom;
    };

    static constexpr CapColours greyCap { 0xff74747d, 0xff1e1e22, 0xff4c4c55, 0xff2a2a30, 0xff26262b, 0xff3c3c44 };

    // Red, but a dull, oxblood one: the master should be found at a glance,
    // not shout over the orange the values glow in.
    static constexpr CapColours masterCap { 0xff9a5a56, 0xff2a1514, 0xff6e3632, 0xff421f1d, 0xff3a1b1a, 0xff5a2c29 };
    static constexpr int panCapWidth = 12;
    static constexpr float scaleLabelWidth = 20.0f;   // room for "-48" at the smallest font

    // The proportion of the travel the range's zero sits at: the middle of a
    // bipolar range, otherwise the bottom (or left) end.
    static double zeroProportion (juce::Slider& slider)
    {
        const auto min = slider.getMinimum(), max = slider.getMaximum();

        if (min < 0.0 && max > 0.0 && std::abs (min + max) < 1.0e-9)
            return slider.valueToProportionOfLength (0.0);

        return 0.0;
    }

    // A slot cut into the panel: dark inside, a shadow along the top (or
    // left) edge where the panel overhangs it, a catch of light along the
    // bottom (or right) one.
    static void drawSlot (juce::Graphics& g, juce::Rectangle<float> slot, bool vertical, float alpha)
    {
        const auto corner = juce::jmin (slot.getWidth(), slot.getHeight()) * 0.5f;

        g.setColour (juce::Colour (0xff111114).withMultipliedAlpha (alpha));
        g.fillRoundedRectangle (slot, corner);

        g.setColour (juce::Colours::black.withAlpha (0.55f * alpha));
        g.drawRoundedRectangle (slot, corner, 1.0f);

        g.setColour (juce::Colours::white.withAlpha (0.07f * alpha));
        if (vertical)
            g.drawVerticalLine ((int) slot.getRight(), slot.getY() + corner, slot.getBottom() - corner);
        else
            g.drawHorizontalLine ((int) slot.getBottom(), slot.getX() + corner, slot.getRight() - corner);
    }

    // A cap, lit from above like the knob caps: a soft shadow under it, a body
    // from a light top edge to a dark bottom one, and a face dished either side
    // of the line that marks the value -- top half darkening downwards, bottom
    // half lightening, the way a concave cap catches a light overhead.
    static void drawCap (juce::Graphics& g, juce::Rectangle<float> cap, bool vertical, float alpha,
                         const CapColours& colours = greyCap)
    {
        const auto corner = juce::jmin (3.0f, juce::jmin (cap.getWidth(), cap.getHeight()) * 0.25f);

        g.setColour (juce::Colours::black.withAlpha (0.45f * alpha));
        g.fillRoundedRectangle (cap.translated (0.0f, 2.0f).expanded (1.0f), corner + 1.0f);

        g.setGradientFill (juce::ColourGradient (juce::Colour (colours.bodyTop).withMultipliedAlpha (alpha), 0.0f, cap.getY(),
                                                 juce::Colour (colours.bodyBottom).withMultipliedAlpha (alpha), 0.0f, cap.getBottom(),
                                                 false));
        g.fillRoundedRectangle (cap, corner);

        const auto face = cap.reduced (juce::jmax (1.5f, juce::jmin (cap.getWidth(), cap.getHeight()) * 0.1f));

        if (vertical)
        {
            auto upper = face, lower = face;
            upper = upper.removeFromTop (face.getHeight() * 0.5f);
            lower = lower.removeFromBottom (face.getHeight() * 0.5f);

            g.setGradientFill (juce::ColourGradient (juce::Colour (colours.upperTop).withMultipliedAlpha (alpha), 0.0f, upper.getY(),
                                                     juce::Colour (colours.upperBottom).withMultipliedAlpha (alpha), 0.0f, upper.getBottom(),
                                                     false));
            g.fillRect (upper);
            g.setGradientFill (juce::ColourGradient (juce::Colour (colours.lowerTop).withMultipliedAlpha (alpha), 0.0f, lower.getY(),
                                                     juce::Colour (colours.lowerBottom).withMultipliedAlpha (alpha), 0.0f, lower.getBottom(),
                                                     false));
            g.fillRect (lower);

            // Grip ridges across the face, a dark groove with light under it.
            const auto ridgeStep = face.getHeight() / 7.0f;

            for (int i : { -2, -1, 1, 2 })
            {
                const auto ry = face.getCentreY() + (float) i * ridgeStep;
                g.setColour (juce::Colours::black.withAlpha (0.45f * alpha));
                g.drawHorizontalLine ((int) ry, face.getX() + 1.0f, face.getRight() - 1.0f);
                g.setColour (juce::Colours::white.withAlpha (0.08f * alpha));
                g.drawHorizontalLine ((int) ry + 1, face.getX() + 1.0f, face.getRight() - 1.0f);
            }
        }
        else
        {
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3e3e46).withMultipliedAlpha (alpha), 0.0f, face.getY(),
                                                     juce::Colour (0xff2a2a30).withMultipliedAlpha (alpha), 0.0f, face.getBottom(),
                                                     false));
            g.fillRect (face);
        }

        g.setColour (juce::Colours::black.withAlpha (0.6f * alpha));
        g.drawRoundedRectangle (cap, corner, 1.0f);

        // The line that is the reading: white with a dark edge under it, as
        // on the knob's pointer.
        const auto lineColour = juce::Colour (0xfff0f0f4).withMultipliedAlpha (alpha);

        if (vertical)
        {
            const auto cy = cap.getCentreY();
            g.setColour (juce::Colours::black.withAlpha (0.5f * alpha));
            g.fillRect (juce::Rectangle<float> (face.getX(), cy - 1.5f, face.getWidth(), 3.0f));
            g.setColour (lineColour);
            g.fillRect (juce::Rectangle<float> (face.getX(), cy - 1.0f, face.getWidth(), 2.0f));
        }
        else
        {
            const auto cx = cap.getCentreX();
            g.setColour (juce::Colours::black.withAlpha (0.5f * alpha));
            g.fillRect (juce::Rectangle<float> (cx - 1.5f, face.getY(), 3.0f, face.getHeight()));
            g.setColour (lineColour);
            g.fillRect (juce::Rectangle<float> (cx - 1.0f, face.getY(), 2.0f, face.getHeight()));
        }
    }

    void drawFader (juce::Graphics& g, juce::Rectangle<float> bounds, float sliderPos,
                    juce::Slider& slider, float alpha)
    {
        const auto capSize = capSizeFor (slider).toFloat();
        const auto travelTop = bounds.getY() + capSize.y * 0.5f;
        const auto travelBottom = bounds.getBottom() - capSize.y * 0.5f;
        const auto travel = juce::jmax (1.0f, travelBottom - travelTop);
        const auto yFor = [&] (double proportion) { return travelBottom - (float) proportion * travel; };

        // The scale, printed on the panel either side of the slot: a mark
        // at each of these, the 0 dB one brighter and longer. Only a fader in
        // tracktion's position space has decibels to mark.
        const bool isVolumeFader = std::abs (slider.getMinimum()) < 1.0e-9
                                   && std::abs (slider.getMaximum() - 1.0) < 1.0e-9;

        // A fader with a scale keeps a column on its left for the numbers and
        // centres itself in what is left, so a narrow strip loses empty panel
        // to the right of the cap rather than the numbers.
        const auto labelColumn = isVolumeFader ? juce::jmin (scaleLabelWidth, bounds.getWidth() * 0.3f) : 0.0f;
        const auto cx = bounds.getX() + labelColumn + (bounds.getWidth() - labelColumn) * 0.5f;
        const auto capWidth = juce::jmin (bounds.getWidth() - labelColumn - 4.0f, capSize.x);

        if (isVolumeFader)
        {
            const auto tickReach = capWidth * 0.5f + 2.0f;
            const auto labelFont = juce::Font (uiFont (fonts::small));
            g.setFont (labelFont);
            auto lastLabelY = std::numeric_limits<float>::lowest();

            for (const auto db : { 6.0f, 0.0f, -6.0f, -12.0f, -24.0f, -48.0f })
            {
                const auto ty = yFor ((double) dbToFaderPosition (db));
                const bool isUnity = std::abs (db) < 0.01f;
                const auto len = isUnity ? 6.0f : 4.0f;

                g.setColour (juce::Colour (isUnity ? 0xff8a8a94 : 0xff55555d).withMultipliedAlpha (alpha));
                g.drawLine (cx - tickReach - len, ty, cx - tickReach, ty, 1.0f);
                g.drawLine (cx + tickReach, ty, cx + tickReach + len, ty, 1.0f);

                // Numbers to the left, where there is room for them, and only
                // where they do not run into the one above.
                const auto labelRight = cx - tickReach - len - 2.0f;
                const auto labelHeight = labelFont.getHeight();

                if (labelRight - bounds.getX() >= scaleLabelWidth - 4.0f && ty - lastLabelY >= labelHeight)
                {
                    g.setColour (juce::Colour (isUnity ? 0xff9a9aa4 : 0xff6a6a72).withMultipliedAlpha (alpha));
                    g.drawText (db > 0.0f ? "+" + juce::String ((int) db) : juce::String ((int) db),
                                juce::Rectangle<float> (bounds.getX(), ty - labelHeight * 0.5f,
                                                        labelRight - bounds.getX(), labelHeight),
                                juce::Justification::centredRight, false);
                    lastLabelY = ty;
                }
            }
        }

        // The slot, running the length of the travel and a little past it.
        const auto slot = juce::Rectangle<float> (cx - 2.5f, travelTop - 4.0f, 5.0f, travel + 8.0f);
        drawSlot (g, slot, true, alpha);

        // The glow from the zero point to the cap.
        const auto zeroY = yFor (zeroProportion (slider));

        if (std::abs (sliderPos - zeroY) > 0.5f)
        {
            g.setColour (palette::accent().withMultipliedAlpha (0.85f * alpha));
            g.fillRect (juce::Rectangle<float> (cx - 1.0f, juce::jmin (zeroY, sliderPos),
                                                2.0f, std::abs (sliderPos - zeroY)));
        }

        drawCap (g, juce::Rectangle<float> (capWidth, capSize.y).withCentre ({ cx, sliderPos }),
                 true, alpha, kindOf (slider) == FaderKind::master ? masterCap : greyCap);
    }

    void drawSmallSlider (juce::Graphics& g, juce::Rectangle<float> bounds, float sliderPos,
                          juce::Slider& slider, float alpha)
    {
        const auto travelLeft = bounds.getX() + (float) panCapWidth * 0.5f;
        const auto travelRight = bounds.getRight() - (float) panCapWidth * 0.5f;
        const auto cy = bounds.getCentreY();

        const auto zeroProp = zeroProportion (slider);
        const auto zeroX = travelLeft + (float) zeroProp * (travelRight - travelLeft);

        // A bipolar slider has its centre printed above and below the slot.
        if (zeroProp > 0.0)
        {
            g.setColour (juce::Colour (0xff6a6a72).withMultipliedAlpha (alpha));
            g.drawVerticalLine ((int) zeroX, bounds.getY(), cy - 3.0f);
            g.drawVerticalLine ((int) zeroX, cy + 3.0f, bounds.getBottom());
        }

        drawSlot (g, juce::Rectangle<float> (travelLeft - 3.0f, cy - 2.0f, travelRight - travelLeft + 6.0f, 4.0f),
                  false, alpha);

        if (std::abs (sliderPos - zeroX) > 0.5f)
        {
            g.setColour (palette::accent().withMultipliedAlpha (0.85f * alpha));
            g.fillRect (juce::Rectangle<float> (juce::jmin (zeroX, sliderPos), cy - 1.0f,
                                                std::abs (sliderPos - zeroX), 2.0f));
        }

        const auto capHeight = juce::jmax (8.0f, bounds.getHeight() - 3.0f);
        drawCap (g, juce::Rectangle<float> ((float) panCapWidth, capHeight).withCentre ({ sliderPos, cy - 0.5f }),
                 false, alpha);
    }
};

} // namespace carve::app

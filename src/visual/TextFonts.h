#pragma once

#include <vector>

#include <juce_graphics/juce_graphics.h>

// The fonts a text clip can be drawn in: those of the device. A song keeps
// only a font's name, as the fonts themselves are not ours to hand on, so one
// opened elsewhere may ask for a font that is not there. It is drawn in the
// usual one then, in the preview and in an export alike.
namespace carve::visual
{

// Their family names, in order. Looked up once, as a scene is built on every
// edit; refreshTextFonts() finds those installed since.
juce::StringArray getTextFonts();
void refreshTextFonts();

bool hasTextFont (const juce::String& name);

// The weight of a text nobody chose one for: bold.
constexpr int usualTextWeight = 700;

// The usual font for an empty name, and for one the device does not have.
juce::Font makeTextFont (const juce::String& name, int weight, float height);

// A style of a family that differs from its others by weight alone, which is
// counted as CSS does.
struct TextStyle
{
    juce::String name;
    int weight = 0;

    bool operator== (const TextStyle&) const = default;
};

// Those among `styles`, lightest first and one for each weight. Slanted and
// narrow ones are none of them, nor is a style whose name says no weight.
std::vector<TextStyle> weighTextStyles (const juce::StringArray& styles);

// Those a font can be drawn in: of the usual font for an empty name, and for
// one the device does not have.
std::vector<TextStyle> getTextStyles (const juce::String& name);

// Which of a family's styles a text is drawn in: the nearest to `weight`, but
// for the default any bold one, as words over a picture want it. A family with
// none is drawn as it is, not thickened by machine.
juce::String chooseTextStyle (const juce::StringArray& styles, int weight = usualTextWeight);

// The style of getTextStyles() that makeTextFont() takes; -1 if it is none of them.
int findTextStyle (const juce::String& name, int weight);

} // namespace carve::visual

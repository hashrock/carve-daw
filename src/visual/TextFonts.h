#pragma once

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

// The usual font for an empty name, and for one the device does not have.
juce::Font makeTextFont (const juce::String& name, float height);

// Which of a family's styles a text is drawn in: words over a picture want a
// bold one, as the usual font is. A family with none is drawn as it is, not
// thickened by machine.
juce::String chooseTextStyle (const juce::StringArray& styles);

} // namespace carve::visual

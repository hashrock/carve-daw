#pragma once

#include <array>
#include <memory>
#include <vector>

#include <juce_graphics/juce_graphics.h>

#include "base/ZipReader.h"
#include "MouthShape.h"
#include "PortraitGuess.h"

namespace carve::visual
{

// A singer's portrait that sings along: a character drawn in parts, as
// artists hand them out for talking-character videos, with a mouth for each
// vowel and eyes that shut. Two kinds of them:
//
//   layers    a Photoshop file whose layers are named the way PSDTool reads
//             them (carve-core/src/psd)
//   pictures  a folder for each part (体, 口, 目...) with a .png for each way
//             it can look, as YMM4 (YukkuriMovieMaker) has it
//
// Either comes in a zip with its readme and its terms, and a zip may hold
// several. Nothing is unpacked to disk.

// One of the characters in a file.
struct PortraitSource
{
    enum class Kind { layers, pictures };

    Kind kind = Kind::layers;
    juce::String path;       // in the zip: the drawing, or the folder ending in '/'; empty when the file is the drawing itself
    juce::String name;       // to show
};

// Those in a .zip, a .psd or a .psb. None: nothing in it is one.
std::vector<PortraitSource> findPortraits (const juce::File&);

// The readmes and terms that came with them, for reading.
std::vector<zip::Entry> findPortraitNotes (const juce::File& zipFile);

// An opened one, read and put together off the audio thread, by one thread at
// a time.
class PortraitDrawing
{
public:
    virtual ~PortraitDrawing() = default;

    // Why there is none.
    enum class Problem { none, cannotRead, tooLarge, notRgb8, noLayers };

    static std::unique_ptr<PortraitDrawing> open (const juce::File&, const PortraitSource&, Problem&);

    juce::Rectangle<int> getSize() const                  { return size; }
    const std::vector<PortraitPart>& getParts() const     { return parts; }

    // Which parts are the mouths and the eyes, by their names, and the groups
    // they are in (-1 for none).
    const guess::Result& getGuess() const                 { return guessed; }

    // Whether what it shows has something that is not drawn as its artist
    // sees it: a layer effect, an adjustment, a blend mode of its own.
    virtual bool isApproximate (const PortraitLook&) const = 0;

    // The stretch of the drawing in which any two moments differ.
    virtual juce::Rectangle<int> getMovingArea (const PortraitLook&) const = 0;

    // `area` of the drawing at a moment, ARGB. As it was saved but for the
    // mouth and the eyes.
    virtual juce::Image paint (const PortraitLook&, MouthShape, bool eyesClosed, juce::Rectangle<int> area) const = 0;

protected:
    juce::Rectangle<int> size;
    std::vector<PortraitPart> parts;
    guess::Result guessed;
};

// What a video is drawn from: the whole figure once, and what moves of it for
// each mouth with the eyes open and shut. Never changed once made, so any
// thread draws from it.
class PortraitPicture
{
public:
    PortraitPicture() = default;
    PortraitPicture (const PortraitDrawing&, const PortraitLook&);

    bool isValid() const    { return body.isValid(); }
    int getWidth() const    { return body.getWidth(); }
    int getHeight() const   { return body.getHeight(); }

    // The stretch of it with the mouth and the eyes in; empty when nothing moves.
    juce::Rectangle<int> getMovingArea() const   { return moving; }

    // The figure alone, with no room left around it.
    juce::Image at (MouthShape, bool eyesClosed) const;

    // The same, `height` pixels tall; no larger than it is.
    PortraitPicture shrunkTo (int height) const;

private:
    juce::Image body;
    juce::Rectangle<int> moving;
    std::array<std::array<juce::Image, numMouthShapes>, 2> faces;    // [shut eyes][mouth]
};

// Whether the eyes are shut at a moment of a video: a blink every four
// seconds or so, worked out from the time alone, so a preview, an export and a
// second export of a song all blink alike.
bool isBlinkingAt (double seconds);

} // namespace carve::visual

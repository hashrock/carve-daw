#pragma once

#include <array>
#include <vector>

#include <juce_core/juce_core.h>

namespace carve::plugins::gabber
{

// The Kick Designer's patch: what it holds, its factory presets, how it is
// stored in a song, and the curves its editor draws. The kick itself is
// rendered by carve-core (instruments/gabber_kick/dsp.rs) from this:
//
//   sine + click + noise -> (dynamic EQ -> free-curve shaper) x N
//                        -> DC blocker -> FIR decimation -> normalise -> gain
//
// Free of the engine, so the tests can run it.

struct Point
{
    double x = 0.0, y = 0.0;
    JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wfloat-equal")   // exactly: whether anything was edited
    bool operator== (const Point&) const = default;
    JUCE_END_IGNORE_WARNINGS_GCC_LIKE
};

enum class Shape { linear, softClip, hardClip, asymmetric, wavefold, rectifier };
inline constexpr int numShapes = 6;

const char* getShapeName (Shape);

// The curve a shape starts as: nine points the user can then drag anywhere.
// Which shape a stage was given still matters afterwards -- a Wavefold stage
// reflects input beyond the curve's edges, where every other shape squashes it.
std::vector<Point> getShapePoints (Shape);

struct Stage
{
    bool enabled = true;
    double startFreq = 650.0, endFreq = 1400.0;     // the EQ's sweep over the kick's length
    double startGain = 12.0, endGain = -6.0;        // dB
    double q = 1.0;
    double drive = 12.0;                            // dB, into the shaper
    double mix = 0.85;                              // 0..1, dry/wet around the shaper
    double output = -3.0;                           // dB
    Shape shape = Shape::softClip;
    std::vector<Point> points = getShapePoints (Shape::softClip);

    JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wfloat-equal")   // exactly: whether anything was edited
    bool operator== (const Stage&) const = default;
    JUCE_END_IGNORE_WARNINGS_GCC_LIKE
};

Stage makeStage (Shape = Shape::softClip);

struct Patch
{
    double base = 55.0, sweep = 180.0;   // Hz: where the pitch settles, and how far above it the hit starts
    double pitchDecay = 0.012;           // seconds
    double attack = 0.0015;              // seconds
    double duration = 0.65;              // seconds
    double click = 0.22, noise = 0.12;   // 0..1
    std::vector<Stage> stages;
    double gain = 0.0;                   // dB
    bool normalize = true;

    JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wfloat-equal")   // exactly: whether anything was edited
    bool operator== (const Patch&) const = default;
    JUCE_END_IGNORE_WARNINGS_GCC_LIKE
};

inline constexpr int numFactoryPresets = 8;   // new ones go on the end: a new generator is preset 0
const char* getFactoryPresetName (int index);
Patch getFactoryPreset (int index);

// What the graphs draw.
double evaluateCurve (const std::vector<Point>&, double x);
double getEqResponseDb (double frequency, double centre, double gainDb, double q);

// Stages as one JSON property of the plugin's tree. One property because a
// preset carries a plugin's properties whole, where it could only carry one
// child tree of each type. Anything missing or malformed reads as its default,
// so a file from a later version still opens.
juce::String stagesToJson (const std::vector<Stage>&);
std::vector<Stage> stagesFromJson (const juce::String&);

} // namespace carve::plugins::gabber

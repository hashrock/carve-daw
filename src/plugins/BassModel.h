#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace carve::plugins::bassmodel
{

// A physically modelled electric bass: no recordings, four strings computed a
// sample at a time, then the magnetic pickups and an amp, by carve-core
// (carve-core/src/instruments/bass_model.rs, from the web-bass-model
// prototype's bass-core.js). Here is what the app says of it: the strings, the
// settings and the presets.
//
//   right hand (finger / pick / thumb / pop)
//     -> four strings (digital waveguides, one per polarisation: vertical,
//        towards the frets, and horizontal; stiffness as a cascade of
//        allpasses, frequency-dependent loss as a one-pole lowpass; the
//        vertical one collides with the three frets past the stopped one --
//        the buzz)
//     -> two magnetic pickups, Jazz Bass style (where they sit decides which
//        partials they miss; flux ~ 1/(distance - displacement)^2, so a
//        pickup close to the strings growls), the coil's resonance as a tone
//        control -> DI, or an amp's drive and cabinet
//
// The fretting hand is modelled too: which string and fret a note goes to
// (near where the hand was, avoiding strings still ringing), hammer-ons and
// pull-offs that change the string's length without plucking it, and slides
// that step across the frets on the way (or glide, fretless).
//
// Displacement is in arbitrary units (an ordinary finger pluck is about 1).
constexpr int numStrings = 4;
constexpr int numFrets = 21;
constexpr std::array<int, numStrings> tuning { 28, 33, 38, 43 };   // E1 A1 D2 G2
constexpr int lowestNote = 28, highestNote = 43 + numFrets;          // E1 .. E4
constexpr double scaleLength = 0.864;                                  // 34" [m]
constexpr std::array<double, 2> pickupPositions { 0.235, 0.115 };      // from the bridge, as a fraction of the scale: neck, bridge

enum class Style { finger, pick, thumb, pop, slapAndPop };   // slapAndPop: thumb on E and A, popped on D and G
enum class Legato { retrigger, hammer, slide };              // what a note played while another is held does

struct Options
{
    int style = 0;           // Style
    double pluck = 0.2;      // where the string is plucked, from the bridge as a fraction of the scale
    double pickup = 0.5;     // 0 neck .. 1 bridge pickup
    double height = 0.5;     // pickup closeness 0 far .. 1 close (louder, growls)
    double tone = 0.7;       // the coil's resonance / tone knob
    double action = 0.5;     // string height 0 low (buzzes) .. 1 high
    double sustain = 1.0;    // decay time, as a factor
    double bright = 0.5;     // how new the strings are (how long the upper partials ring)
    double mute = 0.0;       // palm mute at the bridge
    double slide = 0.09;     // seconds a slide takes
    bool fretless = false;   // slides glide rather than stepping across the frets
    int legato = 1;          // Legato
    double drive = 0.2;      // amp drive
    double amp = 0.4;        // 0 DI .. 1 amp and cabinet
    double volume = 0.8;
};

// The prototype's sounds; their volumes level the demo phrases they go with.
constexpr int numFactoryPresets = 12;
const char* getFactoryPresetName (int index);
Options getFactoryPreset (int index);

} // namespace carve::plugins::bassmodel

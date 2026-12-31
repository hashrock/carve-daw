#pragma once

#include <array>
#include <cmath>
#include <cstdint>

// The modelled singing voice, as the app describes it: the articulators, the
// vowels and the places a consonant closes, the voice's settings, the
// characters, and the events a plan (VocalScore.h) is made of. The voice
// itself -- lungs, vocal folds, throat, mouth and nose, computed a step at a
// time -- is carve-core's (carve-core/src/instruments/vocal_model). The
// numbers here are carve-core's too: change the two together (carve_vocal.h).
//
// From the web-voice prototype's voice-core.js.
namespace carve::voice::vocal
{

// Places of articulation, glottis 0 to lips 1 (PLACES in the prototype).
// English adds ide (between the teeth: th), lat (the tongue tip on the ridge,
// air past its sides: l -- no hiss) and veE (English k and g: where vel is,
// with a burst of its own).
enum Place : std::uint8_t { lab, den, alv, apl, pal, vel, uvu, ide, lat, veE, numPlaces };

// The articulators the singer moves, each with a smooth ramp of its own.
// gXxx is how far the narrowing at place Xxx is closed (0..1), cXxx the area
// it closes to.
enum Param : std::uint8_t
{
    pitch, ps, abd, velum, vib, breath,
    gLab, gDen, gAlv, gApl, gPal, gVel, gUvu, gIde, gLat, gVeE,
    cLab, cDen, cAlv, cApl, cPal, cVel, cUvu, cIde, cLat, cVeE,
    air, gain,
    bend,   // the pitch drawn by hand, semitones on top of `pitch`
    numParams
};

constexpr Param gParam (Place p)  { return (Param) ((int) gLab + (int) p); }
constexpr Param cParam (Place p)  { return (Param) ((int) cLab + (int) p); }

// Vowel shapes. x is the relaxed mouth (between phrases). After it, English
// (ARPAbet): a diphthong moves between two of them (EYs is ei's start, OWs
// ou's); AX is the reduced vowel, ER the r-coloured one.
enum Vowel : std::uint8_t { va, vi, vu, ve, vo, vx,
                            vIY, vIH, vEYs, vEH, vAE, vAA, vAO, vOWs, vUH, vUW, vAH, vAX, vER, numVowels };

// The middle of a voice's comfortable range (a midi note), from its folds'
// size: what the breath is planned around (carve_vocal_center).
inline double centerFor (double fold)  { return 55 + 12 * std::log2 (1 / fold); }

constexpr int numVowelPresets = 2;
const char* getVowelPresetName (int index);      // 0 = original (the default), 1 = standard

// The synth's settings. The defaults are DEFAULTS: neutral, the reference for
// tests and measurements. What a new instrument opens with is a Character.
struct Options
{
    double tractLength = 0.120;   // [m]
    double fold = 0.72;           // vocal-fold size (adult male = 1)
    double breath = 1.5;
    double vibrato = 1.0;
    double vibratoRate = 5.8;
    double drift = 1.0;
    double volume = 0.8;
    std::int32_t seed = 22222;
    double brightness = 0.5;
    int vowelPreset = 0;
    double throat = 1.0;
    double nasal = 0.0;
    double press = 0.0;
    double clarity = 1.0;
    double body = 0.0;
    double ring = 0.0;
    double air = 0.0;
    double registerMix = 0.0;     // "register" in the prototype
    double twang = 0.0;
    double resonance = 1.0;
    double pharynx = 1.0;         // the pharynx's length against the mouth's (1 = the male proportion the shapes were made in)
    double jitter = 0.0;          // [%] the difference between neighbouring periods
    double shimmer = 0.0;         // [%] the difference between neighbouring periods' sizes
    // Nasality per vowel (a i u e o), a factor on `nasal` (tuned by ear in the
    // prototype's phoneme lab: a and i ring clearer without the nose).
    std::array<double, 5> vowelNasal { 0, 0, 1.75, 1.85, 0.2 };
};

// A voice character: a set of knob positions (CHARACTERS). tractLength is in
// cm here, as on the prototype's knob.
struct Character
{
    const char* key;
    const char* name;
    double tractLength, pharynx, jitter, shimmer, fold, breath, brightness, throat, nasal, press, clarity,
           body, ring, vibrato, vibratoRate, drift, registerMix, twang, resonance, air;

    Options toOptions (Options base = {}) const;
};

constexpr int numCharacters = 8;
const Character& getCharacter (int index);        // 0 = default (childlike), 1 = woman ... 7 = bell
constexpr int defaultCharacter = 0;

// What the singer tells the body to do, at a time: ramp an articulator, move
// to a vowel, close a place, open it again.
struct Event
{
    enum Kind : std::uint8_t { ramp, vowel, close, open };

    double t = 0.0;
    Kind kind = ramp;
    std::uint8_t target = 0;   // Param for ramp, Vowel for vowel, Place for close/open
    double value = 0.0;        // ramp: the value; close: the area [m^2]; vowel: the midi note (0 = none)
    double duration = 0.0;
};

// The settings that can change on a running voice, in carve_vocal_set_option's
// order.
enum class OptionKey { tractLength, fold, breath, vibrato, vibratoRate, drift, volume, brightness,
                       throat, nasal, press, clarity, body, ring, air, registerMix, twang, resonance,
                       pharynx, jitter, shimmer };

} // namespace carve::voice::vocal

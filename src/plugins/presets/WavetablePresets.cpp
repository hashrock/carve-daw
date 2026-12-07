#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../WavetablePlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Wavetable. Written as recipes: a few helpers below say "osc A on this
    // table, at this position" or "LFO 1 into the cutoff", and a preset is a
    // sum of them. Every one was rendered and listened to through the preset
    // audition (carve-render --audition-presets <folder> Wavetable), which
    // also measures it, and kept only if it held up.
    //
    // Units as the tree holds them: positions, levels and amounts 0..1 (mod
    // amounts -1..1), times seconds, cutoff Hz. Tables by their number in
    // WavetableDsp's list; the choices by their index there (warp, filter
    // type, LFO shape and sync, mod source and destination).
    using List = std::vector<Setting>;

    List operator+ (List a, const List& b)
    {
        a.insert (a.end(), b.begin(), b.end());
        return a;
    }

    // Tables.
    enum
    {
        basicShapes = 0, sineToSaw = 1, pulseWidth = 3, triToSaw = 4, sineOctaves = 5, oddHarmonics = 6,
        drawbars = 8, spectralTilt = 9, resonantLowPass = 10, combSweep = 13,
        fm11 = 17, fm21 = 18, fm12 = 19, fm71 = 21, fmGrowl = 22,
        foldTriangle = 25, dirtySquare = 31,
        vowels = 38, formantSweep = 39, talkBass = 40, growl = 41, choir = 42, throat = 45,
        spectraA = 46, spectraB = 47, partialClimb = 49, bell = 50, glass = 51, digitalHarsh = 53, hiss = 54, ringMod = 55,
        pluckDecay = 56, brass = 57, strings = 58, electricPiano = 61, clav = 62
    };

    // Basic Shapes' positions.
    constexpr double sine = 0.0, saw = 2.0 / 3.0, square = 1.0;

    // Choices.
    enum { warpOff, warpSync, warpBend, warpPwm, warpMirror, warpFm, warpFeedback, warpFold };
    enum { filterOff, lp12, lp24, hp12, hp24, bandPass, notch };
    enum { lfoSine, lfoTriangle, lfoSawUp, lfoSawDown, lfoSquare, lfoSampleHold, lfoSmooth };
    enum { syncOff, bars4, bars2, bar1, half, quarter, eighth, sixteenth };
    enum { env2 = 1, env3, lfo1, lfo2, velocity, note, wheel, random };
    enum { aPos = 1, aWarp, aPitch, aLevel, aDetune, bPos, bWarp, bPitch, bLevel, bDetune,
           subLevel, noiseLevel, cutoff, resonance, drive, lfo1Rate, lfo2Rate, pan, amp };

    List oscA (double table, double position, double level = 0.75)
    {
        return { { "aTable", table }, { "aPos", position }, { "aLevel", level } };
    }

    List oscB (double table, double position, double level = 0.6, double semitones = 0)
    {
        return { { "bOn", 1 }, { "bTable", table }, { "bPos", position }, { "bLevel", level }, { "bSemi", semitones } };
    }

    List offA()  { return { { "aOn", 0 } }; }

    List unison (char osc, double voices, double detune, double width = 1.0, double blend = 0.75)
    {
        const juce::String p = juce::String::charToString (osc);
        return { { p + "Voices", voices }, { p + "Detune", detune }, { p + "Width", width }, { p + "Blend", blend } };
    }

    List tight (char osc)   { return { { juce::String::charToString (osc) + "Rand", 0 } }; }   // every note starts on the same phase

    List warp (char osc, double mode, double amount)
    {
        const juce::String p = juce::String::charToString (osc);
        return { { p + "Warp", mode }, { p + "WarpAmt", amount } };
    }

    List sub (double level, double octave = -1, double shape = 0)
    {
        return { { "subOn", 1 }, { "subLevel", level }, { "subOctave", octave }, { "subShape", shape } };
    }

    List noise (double level, double colour = 0.5)
    {
        return { { "noiseOn", 1 }, { "noiseLevel", level }, { "noiseColour", colour } };
    }

    List filter (double type, double cutoffHz, double res, double envAmount = 0.0, double key = 0.0, double driveAmount = 0.0)
    {
        return { { "filterType", type }, { "cutoff", cutoffHz }, { "resonance", res },
                 { "filterEnv", envAmount }, { "keyTrack", key }, { "drive", driveAmount } };
    }

    List envelope (const char* prefix, double a, double d, double s, double r)
    {
        const juce::String p (prefix);
        return { { p + "A", a }, { p + "D", d }, { p + "S", s }, { p + "R", r } };
    }

    List ampEnv (double a, double d, double s, double r)   { return envelope ("amp", a, d, s, r); }
    List modEnv (double a, double d, double s, double r)   { return envelope ("env2", a, d, s, r); }
    List modEnv3 (double a, double d, double s, double r)  { return envelope ("env3", a, d, s, r); }

    List lfo (int which, double shape, double hz, double sync = 0.0, bool retrigger = true)
    {
        const juce::String p ("lfo" + juce::String (which));
        List list { { p + "Shape", shape }, { p + "Sync", sync }, { p + "Retrig", retrigger ? 1.0 : 0.0 } };

        if (sync <= 0.0)
            list.push_back ({ p + "Rate", hz });

        return list;
    }

    List mod (int slot, double source, double dest, double amount)
    {
        const juce::String p ("m" + juce::String (slot));
        return { { p + "Src", source }, { p + "Dst", dest }, { p + "Amt", amount } };
    }

    List mono (double glideSeconds = 0.0, bool legato = true)
    {
        return { { "polyphony", 1 }, { "legato", legato ? 1.0 : 0.0 }, { "glide", glideSeconds } };
    }

    List volume (double v)  { return { { "volume", v } }; }

    Bank make()
    {
        Bank b { WavetablePlugin::xmlTypeName, {}, {} };
        auto add = [&b] (const char* name, List settings) { b.presets.push_back ({ name, std::move (settings) }); };

        add ("Init: Init Saw", volume (0.436));

        //================================================================== Bass
        add ("Bass: Reese", oscA (basicShapes, saw, 0.7) + unison ('a', 2, 0.32, 0.3) + oscB (basicShapes, saw, 0.6, -12)
             + unison ('b', 2, 0.22, 0.2) + filter (lp24, 900, 0.15, 0.0, 0.3, 0.3) + lfo (1, lfoSine, 0.2)
             + mod (1, lfo1, cutoff, 0.08) + sub (0.45) + ampEnv (0.003, 0.3, 1.0, 0.12) + mono (0.05) + volume (0.55));
        add ("Bass: Sub", oscA (basicShapes, sine, 0.9) + tight ('a') + warp ('a', warpFold, 0.08)
             + ampEnv (0.002, 0.3, 1.0, 0.08) + mono (0.03) + volume (0.721));
        add ("Bass: Wobble", oscA (growl, 0.2) + unison ('a', 3, 0.15, 0.5) + filter (lp24, 300, 0.45, 0.0, 0.0, 0.4)
             + lfo (1, lfoSine, 2.0, eighth) + mod (1, lfo1, cutoff, 0.45) + mod (2, lfo1, aPos, 0.35)
             + sub (0.55) + mono (0.04) + volume (0.58));
        add ("Bass: Growl", oscA (fmGrowl, 0.4) + warp ('a', warpFeedback, 0.2) + oscB (talkBass, 0.3, 0.5)
             + filter (lp24, 1500, 0.3, 0.35, 0.0, 0.5) + modEnv (0.001, 0.25, 0.3, 0.2)
             + lfo (1, lfoTriangle, 2.0, sixteenth) + mod (1, lfo1, aPos, 0.25) + mod (2, lfo1, bPos, 0.4)
             + sub (0.5) + mono (0.03) + volume (0.603));
        add ("Bass: Acid", oscA (basicShapes, saw, 0.75) + tight ('a') + filter (lp24, 280, 0.78, 0.55, 0.0, 0.35)
             + modEnv (0.001, 0.18, 0.0, 0.1) + ampEnv (0.001, 0.2, 0.8, 0.05) + mod (1, velocity, cutoff, 0.2)
             + mono (0.06) + volume (0.697));
        add ("Bass: Pluck", oscA (pluckDecay, 0.0) + tight ('a') + modEnv3 (0.0, 0.35, 0.0, 0.3) + mod (1, env3, aPos, 0.8)
             + filter (lp12, 1200, 0.1, 0.3) + modEnv (0.0, 0.2, 0.0, 0.1) + ampEnv (0.001, 0.45, 0.15, 0.1)
             + sub (0.5) + volume (2.399));
        add ("Bass: FM", oscA (fm11, 0.25) + tight ('a') + modEnv (0.001, 0.15, 0.0, 0.1) + mod (1, env2, aPos, 0.5)
             + oscB (basicShapes, sine, 0.5, -12) + tight ('b') + ampEnv (0.001, 0.4, 0.6, 0.08) + mono() + volume (1.374));
        add ("Bass: Talking", oscA (talkBass, 0.0) + lfo (1, lfoTriangle, 2.0, quarter) + mod (1, lfo1, aPos, 0.9)
             + filter (lp24, 2500, 0.2) + sub (0.5) + mono (0.03) + volume (1.422));
        add ("Bass: Hoover", oscA (basicShapes, saw, 0.7) + unison ('a', 7, 0.45, 0.8) + warp ('a', warpPwm, 0.5)
             + modEnv (0.0, 0.3, 0.0, 0.2) + mod (1, env2, aPitch, -0.08)
             + oscB (basicShapes, saw, 0.55, -12) + unison ('b', 3, 0.3, 0.6) + filter (lp12, 3000, 0.1)
             + mono (0.12) + volume (0.838));
        add ("Bass: Neuro", oscA (dirtySquare, 0.3) + warp ('a', warpFold, 0.25) + oscB (combSweep, 0.5, 0.4)
             + lfo (1, lfoSmooth, 4.0, sixteenth) + mod (1, lfo1, aPos, 0.5) + mod (2, lfo1, aWarp, 0.3) + mod (3, lfo1, bPos, 0.6)
             + filter (lp24, 1800, 0.35, 0.0, 0.0, 0.6) + sub (0.55) + mono (0.02) + volume (0.518));
        add ("Bass: Deep Square", oscA (basicShapes, square, 0.7) + tight ('a') + filter (lp24, 600, 0.2, 0.25)
             + modEnv (0.001, 0.3, 0.2, 0.2) + sub (0.5) + mono() + volume (0.7));
        add ("Bass: Wide Saw", oscA (sineToSaw, 0.8) + unison ('a', 5, 0.2, 0.6) + filter (lp24, 1400, 0.2, 0.2, 0.2)
             + sub (0.6) + mono() + volume (0.828));
        add ("Bass: Sync", oscA (basicShapes, saw, 0.75) + tight ('a') + warp ('a', warpSync, 0.3)
             + modEnv (0.0, 0.25, 0.0, 0.1) + mod (1, env2, aWarp, 0.5) + filter (lp24, 3000, 0.1) + sub (0.5)
             + mono() + volume (1.183));

        //================================================================== Lead
        add ("Lead: Supersaw", oscA (basicShapes, saw, 0.75) + unison ('a', 9, 0.38, 1.0, 0.85)
             + oscB (basicShapes, saw, 0.4, 12) + unison ('b', 5, 0.3) + filter (lp12, 9000, 0.05)
             + ampEnv (0.005, 0.5, 0.9, 0.25) + volume (0.962));
        add ("Lead: Sync", oscA (basicShapes, saw, 0.75) + warp ('a', warpSync, 0.25) + modEnv (0.0, 0.4, 0.2, 0.3)
             + mod (1, env2, aWarp, 0.5) + lfo (1, lfoSine, 5.5) + mod (2, lfo1, aPitch, 0.006)
             + filter (lp12, 7000, 0.1) + ampEnv (0.002, 0.3, 0.85, 0.15) + mono (0.06) + volume (1.821));
        add ("Lead: Square", oscA (pulseWidth, 0.3) + lfo (1, lfoTriangle, 0.4) + mod (1, lfo1, aPos, 0.3)
             + oscB (basicShapes, square, 0.25, 12) + filter (lp24, 4500, 0.15) + mono (0.04) + volume (0.832));
        add ("Lead: FM", oscA (fm21, 0.35) + modEnv3 (0.0, 0.6, 0.3, 0.3) + mod (1, env3, aPos, 0.4)
             + lfo (1, lfoSine, 5.0) + mod (2, lfo1, aPitch, 0.005) + ampEnv (0.003, 0.4, 0.8, 0.2)
             + std::vector<Setting> { { "polyphony", 4 } } + volume (0.919));
        add ("Lead: Vocal", oscA (vowels, 0.1) + unison ('a', 3, 0.12) + lfo (1, lfoTriangle, 1.0, half)
             + mod (1, lfo1, aPos, 0.6) + filter (lp12, 6000, 0.1) + mono (0.08) + volume (2.178));
        add ("Lead: Chip", oscA (basicShapes, square, 0.6) + tight ('a') + oscB (pulseWidth, 0.7, 0.3, 12) + tight ('b')
             + ampEnv (0.0, 0.1, 1.0, 0.02) + mono (0.0, false) + volume (0.689));
        add ("Lead: Screamer", oscA (foldTriangle, 0.4) + unison ('a', 3, 0.2) + modEnv (0.0, 0.5, 0.4, 0.3)
             + mod (1, env2, aPos, 0.4) + filter (lp24, 5000, 0.35, 0.0, 0.0, 0.5) + mono (0.05) + volume (0.535));
        add ("Lead: Glide", oscA (sineToSaw, 0.55) + unison ('a', 3, 0.15) + oscB (oddHarmonics, 0.6, 0.5, -12)
             + filter (lp24, 3500, 0.25, 0.2) + modEnv (0.0, 0.4, 0.5, 0.3) + lfo (1, lfoSine, 5.0)
             + mod (1, lfo1, aPitch, 0.005) + mono (0.15) + volume (0.692));
        add ("Lead: Resonant", oscA (resonantLowPass, 0.3) + unison ('a', 2, 0.1) + lfo (1, lfoSine, 0.3)
             + mod (1, lfo1, aPos, 0.35) + mono (0.05) + volume (1.328));
        add ("Lead: Bell", oscA (bell, 0.7) + oscB (fm71, 0.3, 0.3, 12) + ampEnv (0.001, 1.2, 0.3, 0.6)
             + std::vector<Setting> { { "polyphony", 6 } } + volume (1.13));

        //================================================================== Pluck
        add ("Pluck: Basic", oscA (basicShapes, saw, 0.75) + unison ('a', 3, 0.15, 0.7) + filter (lp24, 900, 0.2, 0.55, 0.5)
             + modEnv (0.0, 0.22, 0.0, 0.2) + ampEnv (0.0, 0.35, 0.0, 0.3) + volume (1.68));
        add ("Pluck: Wavetable", oscA (pluckDecay, 0.0) + modEnv (0.0, 0.5, 0.0, 0.3) + mod (1, env2, aPos, 1.0)
             + oscB (glass, 0.5, 0.3, 12) + ampEnv (0.0, 0.6, 0.0, 0.4) + volume (1.67));
        add ("Pluck: Bell", oscA (bell, 0.9) + modEnv (0.0, 0.8, 0.0, 0.5) + mod (1, env2, aPos, -0.8)
             + ampEnv (0.0, 1.0, 0.0, 0.8) + volume (1.253));
        add ("Pluck: FM", oscA (fm12, 0.7) + modEnv (0.0, 0.25, 0.0, 0.2) + mod (1, env2, aPos, -0.7)
             + ampEnv (0.0, 0.4, 0.0, 0.3) + volume (1.373));
        add ("Pluck: Marimba", oscA (sineOctaves, 0.3) + tight ('a') + modEnv (0.0, 0.08, 0.0, 0.1) + mod (1, env2, aPos, -0.3)
             + ampEnv (0.0, 0.3, 0.0, 0.25) + volume (2.214));
        add ("Pluck: Clav", oscA (clav, 0.3) + mod (1, velocity, aPos, 0.5) + filter (hp12, 200, 0.1)
             + ampEnv (0.0, 0.4, 0.1, 0.15) + volume (3.295));
        add ("Pluck: Stab", oscA (basicShapes, saw, 0.7) + unison ('a', 5, 0.25) + oscB (basicShapes, square, 0.4, -12)
             + filter (lp24, 2200, 0.25, 0.4) + modEnv (0.0, 0.15, 0.0, 0.1) + ampEnv (0.0, 0.25, 0.0, 0.15) + volume (1.929));
        add ("Pluck: Pizzicato", oscA (strings, 0.5) + filter (lp12, 3000, 0.1, 0.3, 0.5) + modEnv (0.0, 0.15, 0.0, 0.1)
             + ampEnv (0.0, 0.25, 0.0, 0.2) + volume (2.755));

        //================================================================== Pad
        add ("Pad: Warm", oscA (basicShapes, saw, 0.7) + unison ('a', 7, 0.25) + oscB (spectralTilt, 0.3, 0.5, -12)
             + unison ('b', 3, 0.2) + filter (lp24, 1800, 0.1, 0.0, 0.3) + lfo (1, lfoSine, 0.2) + mod (1, lfo1, cutoff, 0.08)
             + ampEnv (0.6, 1.0, 1.0, 1.5) + volume (0.493));
        add ("Pad: Evolving", oscA (spectraA, 0.2) + unison ('a', 4, 0.2) + lfo (1, lfoTriangle, 0.07) + mod (1, lfo1, aPos, 0.6)
             + oscB (spectraB, 0.6, 0.5) + unison ('b', 3, 0.2) + lfo (2, lfoSine, 0.11) + mod (2, lfo2, bPos, -0.5)
             + filter (lp12, 5000, 0.1) + ampEnv (1.2, 1.0, 1.0, 2.5) + volume (0.621));
        add ("Pad: Choir", oscA (choir, 0.3) + unison ('a', 5, 0.15) + lfo (1, lfoSine, 0.1) + mod (1, lfo1, aPos, 0.5)
             + oscB (vowels, 0.4, 0.35, 12) + unison ('b', 3, 0.15) + filter (lp12, 6000, 0.1)
             + ampEnv (0.8, 1.0, 1.0, 2.0) + volume (0.435));
        add ("Pad: Glass", oscA (glass, 0.6) + unison ('a', 3, 0.1) + oscB (sineOctaves, 0.5, 0.4, 12) + noise (0.05, 0.8)
             + ampEnv (0.5, 1.0, 1.0, 2.0) + volume (0.677));
        add ("Pad: Dark Drone", oscA (throat, 0.3) + unison ('a', 5, 0.3) + lfo (1, lfoSine, 0.05) + mod (1, lfo1, aPos, 0.5)
             + oscB (hiss, 0.5, 0.15) + sub (0.4) + filter (lp24, 800, 0.3) + ampEnv (2.0, 1.0, 1.0, 3.0) + volume (0.7));
        add ("Pad: Strings", oscA (strings, 0.3) + unison ('a', 7, 0.22) + oscB (brass, 0.4, 0.4) + unison ('b', 3, 0.2)
             + filter (lp24, 4000, 0.1, 0.15) + modEnv (0.8, 1.5, 0.6, 1.5) + lfo (1, lfoSine, 5.0)
             + mod (1, lfo1, aPitch, 0.002) + ampEnv (0.4, 1.0, 1.0, 1.2) + volume (0.472));
        add ("Pad: Sweep", oscA (resonantLowPass, 0.0) + unison ('a', 5, 0.2) + modEnv (4.0, 2.0, 0.6, 3.0)
             + mod (1, env2, aPos, 1.0) + ampEnv (0.8, 1.0, 1.0, 2.5) + volume (0.5));
        add ("Pad: Shimmer", oscA (partialClimb, 0.3) + unison ('a', 4, 0.15) + lfo (1, lfoTriangle, 0.13)
             + mod (1, lfo1, aPos, 0.5) + oscB (basicShapes, sine, 0.2, 24) + noise (0.04, 1.0)
             + ampEnv (0.3, 1.0, 1.0, 2.5) + volume (0.91));

        //================================================================== Keys
        add ("Keys: E-Piano", oscA (electricPiano, 0.0) + tight ('a') + modEnv (0.0, 1.0, 0.0, 0.5) + mod (1, env2, aPos, 1.0)
             + lfo (1, lfoSine, 4.0) + mod (2, lfo1, amp, 0.12) + ampEnv (0.001, 2.5, 0.0, 0.4) + volume (0.628));
        add ("Keys: Organ", oscA (drawbars, 0.6) + tight ('a') + lfo (1, lfoSine, 6.5) + mod (1, lfo1, aPitch, 0.002)
             + ampEnv (0.003, 0.1, 1.0, 0.05) + volume (0.483));
        add ("Keys: Clav", oscA (clav, 0.5) + filter (lp12, 4500, 0.1, 0.2) + modEnv (0.0, 0.2, 0.0, 0.1)
             + ampEnv (0.0, 0.8, 0.2, 0.1) + volume (1.963));
        add ("Keys: Soft", oscA (triToSaw, 0.3) + unison ('a', 2, 0.08) + filter (lp12, 2500, 0.1, 0.15, 0.4)
             + modEnv (0.0, 0.5, 0.2, 0.4) + ampEnv (0.005, 1.2, 0.4, 0.5) + volume (0.665));
        add ("Keys: Digital Piano", oscA (fm11, 0.3) + modEnv (0.0, 0.6, 0.0, 0.4) + mod (1, env2, aPos, -0.3)
             + oscB (sineOctaves, 0.5, 0.3) + ampEnv (0.0, 1.8, 0.0, 0.5) + volume (0.529));
        add ("Keys: Mallet", oscA (bell, 0.4) + oscB (sineOctaves, 0.5, 0.25, 12) + ampEnv (0.0, 0.6, 0.0, 0.4) + volume (1.342));

        //================================================================== FX
        add ("FX: Riser", oscA (hiss, 0.0, 1.0) + unison ('a', 4, 0.5) + noise (0.6, 0.7) + filter (bandPass, 300, 0.4)
             + modEnv (3.5, 0.1, 1.0, 1.0) + mod (1, env2, cutoff, 0.9) + mod (2, env2, aPitch, 0.5)
             + ampEnv (1.5, 1.0, 1.0, 1.0) + volume (2.36));
        add ("FX: Laser", oscA (basicShapes, sine, 0.8) + tight ('a') + modEnv (0.0, 0.15, 0.0, 0.1) + mod (1, env2, aPitch, 1.0)
             + ampEnv (0.0, 0.25, 0.0, 0.1) + volume (1.359));
        add ("FX: Gated Saw", oscA (basicShapes, saw, 0.7) + unison ('a', 5, 0.2) + lfo (1, lfoSquare, 4.0, sixteenth)
             + mod (1, lfo1, amp, -1.0) + filter (lp24, 4000, 0.15) + volume (0.35));
        add ("FX: Formant Wobble", oscA (formantSweep, 0.0) + lfo (1, lfoSine, 2.0, eighth) + mod (1, lfo1, aPos, 0.8)
             + filter (lp24, 2000, 0.3) + mono() + volume (2.806));
        add ("FX: Noise Sweep", offA() + noise (1.0, 0.5) + filter (bandPass, 500, 0.6) + lfo (1, lfoTriangle, 0.25)
             + mod (1, lfo1, cutoff, 0.5) + ampEnv (0.5, 1.0, 1.0, 1.0) + volume (1.672));
        add ("FX: Metallic", oscA (ringMod, 0.5) + oscB (digitalHarsh, 0.5, 0.4) + lfo (1, lfoSampleHold, 8.0, sixteenth)
             + mod (1, lfo1, aPos, 0.4) + filter (hp12, 400, 0.1) + ampEnv (0.0, 0.4, 0.3, 0.3) + volume (1.26));

        return b;
    }
} // namespace

Bank wavetable()  { return make(); }

} // namespace carve::plugins::presets::banks

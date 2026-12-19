#include "FactoryBanks.h"

#include "plugins/SlatePlugin.h"

#include <algorithm>
#include <cmath>


namespace carve::plugins::presets::banks
{

namespace
{
    // Slate (kernels/slate, which kept 4OSC's properties). Every sound names
    // its oscillators, filter and envelopes outright: what a preset leaves out
    // goes back to the synth's default (a sine through no filter with a tenth
    // of a second of attack), not to the brighter start a new Slate is given
    // (sync::newInstrumentState).
    //
    // Units as the tree holds them: waveShape 0 off 1 sine 2 square 3 saw
    // 4 triangle 5 noise; level and masterLevel dB; tune semitones, fineTune
    // cents; filterType 0 off 1 low pass 2 high pass 3 band pass; filterSlope
    // dB/oct; filterFreq a note number (69 = 440 Hz); resonance, sustain,
    // velocity and key tracking 0..100; times seconds; voiceMode 0 mono
    // 1 legato 2 poly; legato (glide) ms.
    //
    // Unison is what makes a 4OSC sound wide, and each unison voice is an
    // oscillator more per note -- the CPU column in the PR measures it.
    Bank make()
    {
        return { SlatePlugin::xmlTypeName, {}, {
            { "Fat Saw Bass", {
                { "waveShape1", 3 }, { "voices1", 2 }, { "detune1", 0.08 }, { "spread1", 30 }, { "level1", -2.6 },
                { "waveShape2", 2 }, { "tune2", -12 }, { "level2", -4 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 62 }, { "filterResonance", 22 },
                { "filterAmount", 0.35 }, { "filterKey", 40 },
                { "filterAttack", 0 }, { "filterDecay", 0.28 }, { "filterSustain", 25 }, { "filterRelease", 0.15 },
                { "ampAttack", 0.001 }, { "ampDecay", 0.3 }, { "ampSustain", 100 }, { "ampRelease", 0.06 },
                { "voiceMode", 1 }, { "masterLevel", -4 } } },
            { "Sub Bass", {
                { "waveShape1", 1 },
                { "waveShape2", 4 }, { "tune2", 12 }, { "level2", -14 },
                { "filterType", 1 }, { "filterFreq", 76 }, { "filterResonance", 0 },
                { "ampAttack", 0.003 }, { "ampDecay", 0.2 }, { "ampSustain", 100 }, { "ampRelease", 0.08 },
                { "voiceMode", 1 }, { "masterLevel", -2 } } },
            { "Reese Bass", {
                { "waveShape1", 3 }, { "voices1", 3 }, { "detune1", 0.22 }, { "spread1", 60 }, { "level1", -3.8 },
                { "waveShape2", 3 }, { "tune2", -12 }, { "voices2", 2 }, { "detune2", 0.12 }, { "level2", -3 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 72 }, { "filterResonance", 15 },
                { "filterKey", 50 },
                { "ampAttack", 0.004 }, { "ampDecay", 0.3 }, { "ampSustain", 100 }, { "ampRelease", 0.12 },
                { "voiceMode", 1 }, { "legato", 30 }, { "masterLevel", 0 } } },
            { "Acid Squelch", {
                { "waveShape1", 3 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 56 }, { "filterResonance", 78 },
                { "filterAmount", 0.7 }, { "filterVelocity", 40 },
                { "filterAttack", 0 }, { "filterDecay", 0.22 }, { "filterSustain", 10 }, { "filterRelease", 0.1 },
                { "ampAttack", 0.001 }, { "ampDecay", 0.25 }, { "ampSustain", 85 }, { "ampRelease", 0.05 },
                { "voiceMode", 1 }, { "legato", 60 }, { "masterLevel", 0 } } },
            { "Supersaw Lead", {
                { "waveShape1", 3 }, { "voices1", 7 }, { "detune1", 0.4 }, { "spread1", 90 },
                { "waveShape2", 3 }, { "tune2", 12 }, { "voices2", 3 }, { "detune2", 0.25 }, { "spread2", 70 }, { "level2", -6 },
                { "filterType", 1 }, { "filterFreq", 118 }, { "filterResonance", 8 },
                { "ampAttack", 0.005 }, { "ampDecay", 0.4 }, { "ampSustain", 90 }, { "ampRelease", 0.25 },
                { "masterLevel", 0 } } },
            { "Square Lead", {
                { "waveShape1", 2 }, { "pulseWidth1", 0.38 },
                { "waveShape2", 2 }, { "tune2", 12 }, { "fineTune2", 6 }, { "level2", -10 },
                { "filterType", 1 }, { "filterFreq", 100 }, { "filterResonance", 12 }, { "filterKey", 60 },
                { "ampAttack", 0.003 }, { "ampDecay", 0.3 }, { "ampSustain", 90 }, { "ampRelease", 0.12 },
                { "voiceMode", 1 }, { "legato", 45 }, { "masterLevel", -2 } } },
            { "Chip Lead", {
                { "waveShape1", 2 }, { "pulseWidth1", 0.25 },
                { "ampAttack", 0.001 }, { "ampDecay", 0.1 }, { "ampSustain", 100 }, { "ampRelease", 0.02 },
                { "voiceMode", 0 }, { "masterLevel", -1 } } },
            { "Soft Pluck", {
                { "waveShape1", 3 }, { "voices1", 2 }, { "detune1", 0.06 }, { "spread1", 40 }, { "level1", -2.4 },
                { "waveShape2", 2 }, { "tune2", 12 }, { "level2", -12 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 58 }, { "filterResonance", 18 },
                { "filterAmount", 0.55 }, { "filterKey", 50 },
                { "filterAttack", 0 }, { "filterDecay", 0.25 }, { "filterSustain", 0 }, { "filterRelease", 0.3 },
                { "ampAttack", 0.001 }, { "ampDecay", 0.7 }, { "ampSustain", 15 }, { "ampRelease", 0.35 },
                { "masterLevel", 0 } } },
            { "Brass Stab", {
                { "waveShape1", 3 }, { "voices1", 2 }, { "detune1", 0.1 }, { "spread1", 50 }, { "level1", -2 },
                { "waveShape2", 3 }, { "tune2", -12 }, { "level2", -8 },
                { "filterType", 1 }, { "filterSlope", 12 }, { "filterFreq", 66 }, { "filterResonance", 10 },
                { "filterAmount", 0.45 }, { "filterKey", 50 }, { "filterVelocity", 40 },
                { "filterAttack", 0.04 }, { "filterDecay", 0.3 }, { "filterSustain", 35 }, { "filterRelease", 0.2 },
                { "ampAttack", 0.02 }, { "ampDecay", 0.3 }, { "ampSustain", 80 }, { "ampRelease", 0.15 },
                { "masterLevel", 0 } } },
            { "Warm Pad", {
                { "waveShape1", 3 }, { "voices1", 4 }, { "detune1", 0.14 }, { "spread1", 80 }, { "level1", -4.4 },
                { "waveShape2", 4 }, { "tune2", -12 }, { "voices2", 2 }, { "detune2", 0.08 }, { "spread2", 60 }, { "level2", -7.7 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 76 }, { "filterResonance", 10 },
                { "filterAmount", 0.2 }, { "filterKey", 30 },
                { "filterAttack", 0.9 }, { "filterDecay", 1.5 }, { "filterSustain", 60 }, { "filterRelease", 1.2 },
                { "ampAttack", 0.5 }, { "ampDecay", 1.0 }, { "ampSustain", 100 }, { "ampRelease", 1.2 },
                { "masterLevel", 0 } } },
            { "Organ", {
                { "waveShape1", 1 },
                { "waveShape2", 1 }, { "tune2", 12 }, { "level2", -5 },
                { "waveShape3", 1 }, { "tune3", 19 }, { "level3", -12 },
                { "waveShape4", 1 }, { "tune4", -12 }, { "level4", -6 },
                { "ampAttack", 0.004 }, { "ampDecay", 0.1 }, { "ampSustain", 100 }, { "ampRelease", 0.05 },
                { "masterLevel", -6 } } },
            { "Glass Keys", {
                { "waveShape1", 4 },
                { "waveShape2", 1 }, { "tune2", 24 }, { "level2", -14 },
                { "filterType", 1 }, { "filterFreq", 100 },
                { "ampAttack", 0.002 }, { "ampDecay", 1.2 }, { "ampSustain", 20 }, { "ampRelease", 0.6 },
                { "masterLevel", 0 } } },
            // One note at a time, with an octave below to stand on.
            { "Wide Saw Lead", {
                { "waveShape1", 3 }, { "voices1", 8 }, { "detune1", 0.5 }, { "spread1", 100 },
                { "waveShape2", 3 }, { "tune2", -12 }, { "voices2", 3 }, { "detune2", 0.15 }, { "spread2", 30 }, { "level2", -7 },
                { "filterType", 1 }, { "filterFreq", 122 }, { "filterResonance", 5 },
                { "ampAttack", 0.004 }, { "ampDecay", 0.4 }, { "ampSustain", 90 }, { "ampRelease", 0.2 },
                { "voiceMode", 1 }, { "legato", 40 }, { "masterLevel", 0 } } },
            { "Wide Saw Pad", {
                { "waveShape1", 3 }, { "voices1", 7 }, { "detune1", 0.45 }, { "spread1", 100 },
                { "waveShape2", 3 }, { "tune2", 12 }, { "voices2", 5 }, { "detune2", 0.3 }, { "spread2", 100 }, { "level2", -9 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 88 }, { "filterResonance", 5 },
                { "filterAmount", 0.15 }, { "filterKey", 30 },
                { "filterAttack", 1.2 }, { "filterDecay", 2.0 }, { "filterSustain", 70 }, { "filterRelease", 1.5 },
                { "ampAttack", 0.6 }, { "ampDecay", 1.0 }, { "ampSustain", 100 }, { "ampRelease", 1.5 },
                { "masterLevel", 0 } } },
        } };
    }
} // namespace

Bank slate()  { return make(); }

} // namespace carve::plugins::presets::banks

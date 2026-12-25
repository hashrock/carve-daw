#pragma once

#include <array>
#include <cstdint>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::slate
{

// Slate, Carve's own subtractive synth: four oscillators with unison, a
// state-variable filter with its own envelope, an amp envelope, one LFO, and
// mono / legato / poly voicing.
//
// It took over from tracktion's 4OSC, which Slate's panel used to front, and
// keeps 4OSC's property names, ranges and defaults for everything it does: a
// song's patch moves over by changing the PLUGIN element's type and reading
// LFO 1's route out of 4OSC's modulation matrix (model/LegacyInstruments).
// What it leaves out -- LFO 2, the modulation envelopes and matrix, the
// built-in distortion, chorus, delay and reverb -- Slate's panel never showed.
//
// Written here from the textbook pieces, none of 4OSC's code: polyBLEP
// oscillators, Zavalishin's topology-preserving state-variable filter (two in
// series for 24 dB), an amp envelope of one-pole curves and a straight-line
// filter envelope. What sets how loud a patch is follows 4OSC's laws, so a
// song from before the switch plays at the level it had: the velocity curve,
// the pan law, the filter's Q, the envelopes' shapes, the filter
// envelope's range and the noise level (each where it is used, in Slate.cpp).
class Slate
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveSlate", .name = "Slate", .shortName = "Slate",
                                       .instrument = true, .takesMidi = true, .readsTempo = true };

    static constexpr int numOscillators = 4;
    static constexpr int maxUnison = 8;
    static constexpr int maxVoices = 32;

    // Per oscillator, in this order, from oscillator(i).
    enum OscParameter { waveShape, tune, fineTune, level, pulseWidth, unison, detune, spread, pan, numOscParameters };

    enum Parameter
    {
        ampAttack = numOscillators * numOscParameters, ampDecay, ampSustain, ampRelease, ampVelocity, ampAnalog,
        filterType, filterSlope, filterFreq, filterResonance, filterAmount, filterKey, filterVelocity,
        filterAttack, filterDecay, filterSustain, filterRelease,
        voiceMode, polyVoices, glide, masterLevel,
        lfoWaveShape, lfoSync, lfoRate, lfoDepth, lfoBeat, lfoDestination,
        numParameters
    };

    static constexpr int oscillator (int index, OscParameter p)  { return index * numOscParameters + p; }

    // The values behind the choice parameters, as 4OSC stored them.
    enum Wave { waveOff, waveSine, waveSquare, waveSaw, waveTriangle, waveNoise };
    enum FilterKind { filterOff, lowPass, highPass, bandPass, notch };
    enum VoiceMode { mono, legato, poly };
    enum LfoWave { lfoOff, lfoSine, lfoTriangle, lfoSawUp, lfoSawDown, lfoSquare, lfoRandom };
    enum LfoTarget { toNothing, toPitch, toFilter, toWidth };

    static const std::array<ParameterInfo, numParameters> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;
};

} // namespace carve::kernels::slate

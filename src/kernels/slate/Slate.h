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
// the pan and unison law, the filter's Q, the envelopes' shapes, the filter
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

    Slate();

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    struct Envelope
    {
        enum Stage { idle, attack, decay, sustain, release };
        Stage stage = idle;
        float level = 0.0f;

        bool isOn() const  { return stage != idle; }
    };

    // The amp envelope's arithmetic for one set of times, worked out once a
    // render: each segment is a one-pole curve aimed past where it ends.
    struct AmpRates
    {
        float attackCoeff, attackOffset, decayCoeff, decayOffset, releaseCoeff, releaseOffset, sustain;
    };

    // The filter envelope's: straight lines, each segment's step a sample
    // (full scale over its time) and the level it holds.
    struct FilterRates
    {
        float attack, decay, release, sustain;
    };

    struct Filter
    {
        float ic1[2][2] {}, ic2[2][2] {};   // [stage][channel]
    };

    struct Voice
    {
        bool active = false;
        int note = 60;
        float velocity = 1.0f;
        std::uint32_t age = 0;
        bool held = false, sustained = false;
        bool cut = false;   // let go by an all-notes-off: a quick release, whatever the knob says

        float pitch = 60.0f, targetPitch = 60.0f;   // glides from one to the other
        float glideStep = 0.0f;                      // semitones a sample, while gliding

        std::array<std::array<double, maxUnison>, numOscillators> phase {};
        std::uint32_t noise = 1;

        Envelope amp, filterEnv;
        Filter filter;

        // Each oscillator's unison voices' increments and pans, refreshed a chunk at a time.
        std::array<std::array<float, maxUnison>, numOscillators> increment {};
        std::array<std::array<float, maxUnison>, numOscillators> gainLeft {}, gainRight {};
        // Per filter stage: the second of a 24 dB pair has no resonance.
        float a1[2] {}, a2[2] {}, a3[2] {}, k[2] { 2.0f, 2.0f };
        bool stale = true;   // to be refreshed before its next sample

        // LFO 1, the voice's own, as 4OSC's was: it starts over with each
        // note, so a slow one bends each note from its pitch rather than
        // drifting the whole song away from it (see startVoice).
        double lfoPhase = 0.0;
        float lfoHeld = 0.0f;    // the random wave's current step
        float lfoValue = 0.0f;   // where it was at the chunk's start, times Depth
    };

    // Pitches, cutoffs and the LFO move every this many samples, on a grid
    // counted from the start, not from each block's: a host that splits
    // blocks differently (as carve-core and tracktion did) hears the same sound.
    static constexpr int chunk = 16;
    int chunkPosition = 0;

    void handle (const juce::MidiMessage&, const ProcessBlock&) noexcept;
    void followVoiceMode (const ProcessBlock&) noexcept;
    void noteOn (int note, float velocity, const ProcessBlock&) noexcept;
    void noteOff (int note, const ProcessBlock&) noexcept;
    void releaseAll (bool quickly, const ProcessBlock&) noexcept;
    void startVoice (Voice&, int note, float velocity, bool glideFromCurrent, const ProcessBlock&) noexcept;
    void glideTo (Voice&, int note, bool slide, const ProcessBlock&) const noexcept;
    void render (float* left, float* right, int numSamples, const ProcessBlock&) noexcept;
    void refresh (Voice&, const ProcessBlock&, float lfo) noexcept;
    float lfoAt (const Voice&, const ProcessBlock&) const noexcept;
    void advanceLfo (Voice&, const ProcessBlock&, int numSamples) noexcept;
    AmpRates ampRatesFor (float attackSeconds, float decaySeconds, float sustainLevel,
                          float releaseSeconds, bool analog) const noexcept;
    FilterRates filterRatesFor (const ProcessBlock&) const noexcept;
    static float step (Envelope&, const AmpRates&) noexcept;
    static float step (Envelope&, const FilterRates&) noexcept;
    static void start (Envelope&, const FilterRates&) noexcept;
    void stopVoice (Voice&, const ProcessBlock&) const noexcept;
    bool isMonophonic (const ProcessBlock&) const noexcept;

    double sampleRate = 44100.0;
    std::array<Voice, maxVoices> voices;
    std::uint32_t nextAge = 1;

    // The keys held, last pressed last: what mono and legato go back to. Kept
    // in poly too, for a switch of Voice mode with keys down.
    std::array<int, 32> heldNotes {};
    int numHeld = 0;

    // The voice mode as of the last block, and the voice mono and legato
    // play: the newest note's when they were switched to (followVoiceMode).
    bool monophonic = false;
    int monoVoice = 0;

    bool pedalDown = false;
    float bendSemitones = 0.0f;

    std::uint32_t lfoNoise = 0x2545f491u;
    std::uint32_t phaseNoise = 0x6c8e9cf5u;   // where each note's oscillators start

    float masterGain = -1.0f;   // smoothed towards masterLevel; negative until the first block
};

} // namespace carve::kernels::slate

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
// series for 24 dB), and envelopes that are one-pole curves ("analog") or
// straight lines.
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
        float releaseFrom = 0.0f;   // the level a linear release falls from

        void start()    { stage = attack; }
        void stop()     { if (stage != idle) { stage = release; releaseFrom = level; } }
        bool isOn() const  { return stage != idle; }
    };

    // One time's worth of envelope arithmetic, worked out once a chunk.
    struct EnvelopeRates
    {
        float attackCoeff, attackStep, decayCoeff, decayStep, releaseCoeff, releaseStep, sustain;
        bool analog;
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

        std::array<std::array<double, maxUnison>, numOscillators> phase {};
        std::uint32_t noise = 1;

        Envelope amp, filterEnv;
        Filter filter;

        // Each oscillator's unison voices' increments and pans, refreshed a chunk at a time.
        std::array<std::array<float, maxUnison>, numOscillators> increment {};
        std::array<std::array<float, maxUnison>, numOscillators> gainLeft {}, gainRight {};
        float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, k = 2.0f;
        bool stale = true;   // to be refreshed before its next sample
    };

    // Pitches, cutoffs and the LFO move every this many samples, on a grid
    // counted from the start, not from each block's: a host that splits
    // blocks differently (as carve-core and tracktion did) hears the same sound.
    static constexpr int chunk = 16;
    int chunkPosition = 0;
    float lfoValue = 0.0f;

    void handle (const juce::MidiMessage&, const ProcessBlock&) noexcept;
    void noteOn (int note, float velocity, const ProcessBlock&) noexcept;
    void noteOff (int note, const ProcessBlock&) noexcept;
    void releaseAll (bool quickly) noexcept;
    void startVoice (Voice&, int note, float velocity, bool glideFromCurrent, const ProcessBlock&) noexcept;
    void render (float* left, float* right, int numSamples, const ProcessBlock&) noexcept;
    void refresh (Voice&, const ProcessBlock&, float lfo) noexcept;
    float advanceLfo (const ProcessBlock&, int numSamples) noexcept;
    EnvelopeRates ratesFor (float attackSeconds, float decaySeconds, float sustainLevel,
                            float releaseSeconds, bool analog) const noexcept;
    static float step (Envelope&, const EnvelopeRates&) noexcept;
    bool isMonophonic (const ProcessBlock&) const noexcept;

    double sampleRate = 44100.0;
    std::array<Voice, maxVoices> voices;
    std::uint32_t nextAge = 1;

    // Mono and legato: the keys held, last pressed last.
    std::array<int, 32> heldNotes {};
    int numHeld = 0;

    bool pedalDown = false;
    float bendSemitones = 0.0f;

    double lfoPhase = 0.0;
    float lfoHeld = 0.0f;   // the random wave's current step
    std::uint32_t lfoNoise = 0x2545f491u;

    float masterGain = -1.0f;   // smoothed towards masterLevel; negative until the first block
};

} // namespace carve::kernels::slate

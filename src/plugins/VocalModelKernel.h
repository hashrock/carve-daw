#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <vector>

#include "kernels/plugin/PluginKernel.h"
#include "voice/VocalModel.h"
#include "voice/VocalScore.h"

namespace carve::plugins
{

// The Modelled Voice's sound: the physically modelled voice of
// src/voice/VocalModel.h, run live, a sample at a time. What it sings comes
// two ways. A part's notes are planned ahead on the message thread
// (VocalModelPlugin), each into a Plan under an id; a trigger in the clip -- a
// SysEx carrying the id -- copies the plan into the voice's queue. Live keys
// are planned here, on the spot, singing the live lyric a mora per key.
//
// The kernel (kernels/plugin/PluginKernel.h): a reset is a new kernel, which
// is a new voice with its noise and random sources at their seeds. The plans
// and the live lyric are handed in through Shared.
class VocalModelKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveVocalModel", .name = "Modelled Voice", .shortName = "Voice",
                                                .instrument = true, .takesMidi = true };

    // The knobs, grouped as on the prototype's "voice design" panel.
    enum Parameter
    {
        tractLength, fold, resonance,          // body
        breath, press, registerMix,            // folds and breath
        jitter, shimmer,
        throat, pharynx, twang,                // throat
        nasal,                                 // nose
        clarity, vowelPreset,                  // mouth
        vibrato, vibratoRate, drift,           // singing
        brightness, body, ring, air,           // mic and room
        reverb, volume,
        strength, speed                        // expression, how quickly it moves
    };

    static const std::array<kernels::ParameterInfo, 25> parameters;

    // A note's movements, relative to the note's start.
    struct Plan
    {
        std::vector<voice::vocal::Event> events;
        double leadSec = 0.0;   // where its trigger is, ahead of the note
    };

    static constexpr int maxPlans = 1 << 16;

    struct Shared
    {
        Shared();

        // Plans, by id, for the kernel. The message thread replaces an id's
        // plan whole and keeps the old one a while before it is freed: the
        // kernel reads it only for as long as a trigger takes to copy it.
        std::unique_ptr<std::atomic<const Plan*>[]> table;

        // The live lyric's moras, swapped in under a lock the kernel only tries.
        juce::SpinLock liveLock;
        std::array<voice::vocal::Mora, 64> liveMoras {};
        int numLiveMoras = 0;
        int liveIndex = 0;

        // For the editor.
        std::atomic<bool> voiced { false };
        std::atomic<float> sungHz { 0.0f };
    };

    static juce::MidiMessage createTrigger (int id, double skipSec);
    static bool parseTrigger (const juce::MidiMessage&, int& id, double& skipSec);

    static voice::vocal::Options makeOptions (std::span<const float>);

    explicit VocalModelKernel (Shared& s) : shared (s) {}

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    void updateSynthOptions (std::span<const float>);
    void liveNoteOn (int note, double speedNow);
    void liveNoteOff (int note);
    void stopAll();
    void render (float* left, float* right, int numSamples, float wet);

    double sampleRate = 44100.0;
    std::unique_ptr<voice::vocal::Synth> synth;

    struct Applied
    {
        std::array<double, 21> values {};
        int vowelPreset = 0;
    };

    Applied applied;

    struct Live
    {
        bool active = false, held = false;
        int midi = 60;
        voice::vocal::Mora mora;
        double t = 0, off = 0;
    };

    Live live;
    voice::vocal::PlanState liveState;
    voice::vocal::EventList scratchEvents;

    // The room: a small feedback delay network, in place of the prototype's
    // convolution with decaying noise (1.8s, a 0.33s time constant).
    struct Room
    {
        void prepare (double rate);
        void process (const float* in, float* left, float* right, int n, float wet);

        static constexpr int numLines = 8;
        std::array<std::vector<float>, numLines> lines;
        std::array<int, numLines> positions {};
        std::array<float, numLines> feedback {}, damp {};
        std::array<float, numLines> state {};
    };

    Room room;
    std::array<float, 512> mono {};
};

} // namespace carve::plugins

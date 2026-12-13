#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

#include "kernels/plugin/Exchange.h"
#include "kernels/plugin/PluginKernel.h"
#include "voice/VoiceSynth.h"

namespace carve::plugins
{

// The UTAU singer's playing side as a kernel (kernels/plugin/PluginKernel.h).
//
// UtauPlugin does the preparing on the message thread -- which recording a
// note sings, the synthesis on the worker pool -- and leaves a snippet of
// finished audio for each note in Shared's table. This plays them: a trigger
// SysEx in the clip starts one, and plain MIDI notes (a keyboard, the piano
// roll's previews) play the bank's live-note recording, transposed.
class UtauKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveUtau", .name = "UTAU Singer", .shortName = "UTAU",
                                                .instrument = true, .takesMidi = true };

    // The voice's settings live in the generator (voice::VoiceStyle) and
    // reach the singer through the sync (compileClips): nothing here is automatable.
    static const std::array<kernels::ParameterInfo, 0> parameters;

    // What a trigger plays: one note, synthesised. The audio is written once
    // by its worker and read-only after `ready`.
    struct Snippet
    {
        juce::AudioBuffer<float> audio;
        double sampleRate = 44100.0;
        std::atomic<bool> ready { false };
        std::atomic<int> playing { 0 };     // voices reading it right now

        // Whether the song still has this note. A synthesis that has not
        // started by the time it is no longer wanted -- a knob moved, a
        // phrase rewritten -- is skipped, and started again should the note
        // come back.
        std::atomic<bool> wanted { true };
        std::atomic<bool> skipped { false };
    };

    // Ids are handed out in order and wrap; a slot is only reused long after
    // what was in it went quiet.
    static constexpr int maxSnippets = 1 << 16;

    struct Shared
    {
        Shared();

        // id -> snippet, written by the message thread, read by the audio
        // thread. A snippet stays alive while a voice reads it: the plugin
        // frees one only once its `playing` count has been 0 for a while.
        std::unique_ptr<std::atomic<Snippet*>[]> table;

        // The bank's live-note recording.
        kernels::Exchange<voice::RawSample> liveSample;

        // The Inst tab's Gain, on top of the dynamics.
        std::atomic<float> outputGain { 1.0f };
    };

    explicit UtauKernel (Shared& s) : shared (s) {}

    // A kernel let go of (a reset, a new rate) lets go of the snippets its
    // voices were reading, so the plugin can free them.
    ~UtauKernel();

    UtauKernel (const UtauKernel&) = delete;
    UtauKernel& operator= (const UtauKernel&) = delete;

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

    // The trigger SysEx: plays snippet `id`, starting skipSec into it -- for
    // a note whose lead-in would start before its clip does.
    static juce::MidiMessage createTrigger (int id, double skipSec);
    static bool parseTrigger (const juce::MidiMessage&, int& id, double& skipSec) noexcept;

    // CC 11's step as the gain it stands for.
    static float gainForExpressionStep (int step) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    struct Voice
    {
        Snippet* snippet = nullptr;                          // a sung note, or
        std::shared_ptr<const voice::RawSample> raw;         // the live-note recording
        double position = 0.0, step = 1.0;   // position below 0: still waiting to start
        std::uint64_t startedAt = 0;         // order the sung notes started in
        int note = -1;                       // live notes only, for their note-off
        float gain = 1.0f;
        int releaseLeft = -1;                // counting down a fade-out; -1 while held
        int releaseLength = 1;
        bool active = false;
    };

    void startSnippet (int id, double skipSec) noexcept;

    // How long to hold back a note's sound, in host samples, so that it comes
    // in on the same phase as the sound it crossfades with: each note is
    // synthesised on its own, and two waves half a period apart cancel
    // where they overlap -- a dip in the level at the join. UTAU's wavtool
    // has its crossfade optimisation and OpenUtau's convergence for this; the
    // delay is at most one period of the voice, a few ms. 0 when nothing is
    // sounding to join.
    int alignmentDelay (const Snippet& next, double nextPosition, double nextStep) const noexcept;

    void startLiveNote (int note, float velocity) noexcept;
    void releaseLiveNote (int note) noexcept;
    void stopAll (int fadeSamples) noexcept;
    void renderVoices (float* left, float* right, int numSamples) noexcept;
    void finish (Voice&) noexcept;

    // The dynamics (Pattern::Controller::singDynamics), as CC 11 brings
    // them: a gain on everything the singer sings, eased towards over a few
    // ms so the curve's steps do not click.
    void applyExpression (float* const* channels, int numChannels, int numSamples) noexcept;

    double sampleRate = 44100.0;
    float expressionTarget = 1.0f, expressionGain = 1.0f;
    std::uint64_t voicesStarted = 0;
    std::array<Voice, 32> voices;
};

} // namespace carve::plugins

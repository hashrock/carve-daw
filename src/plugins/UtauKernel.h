#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "kernels/plugin/EditorLayout.h"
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

    // No knobs here: the table only names the help page, for the editor's
    // "?". The editor itself (UtauEditor: the singer, the voice's knobs,
    // the pitch preview) is drawn by hand.
    static const kernels::layout::EditorLayout editorLayout;

    // What carve-core reads of a snippet, or of the live-note recording,
    // when it plays the singer natively (carve-core/src/instruments/utau.rs;
    // laid out as carve_engine.h's CarveSnippetHead): whether its audio is
    // written, how many voices read it, and its audio, flat. carve-core
    // counts its own voices in `playing`, as the kernel and the port's
    // bridge do, so the singer frees nothing it reads.
    struct SnippetHead
    {
        std::atomic<bool> ready { false };
        std::atomic<int> playing { 0 };     // voices reading it right now
        const float* data = nullptr;        // mono, `frames` long; null if empty
        int frames = 0;
        double rate = 44100.0;
        double hz = 0.0;                    // the live-note recording's pitch; 0 for a note
    };

    // What a trigger plays: one note, synthesised. The audio is written once
    // by its worker and read-only after `ready`.
    struct Snippet : SnippetHead
    {
        juce::AudioBuffer<float> audio;
        double sampleRate = 44100.0;

        // `audio` and `sampleRate` written: their flat view filled in, then
        // marked ready (release), for whichever plays it.
        void publish() noexcept
        {
            const auto hasAudio = audio.getNumChannels() > 0;
            data = hasAudio ? audio.getReadPointer (0) : nullptr;
            frames = hasAudio ? audio.getNumSamples() : 0;
            rate = sampleRate;
            ready.store (true, std::memory_order_release);
        }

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

        // The live-note recording as carve-core reads it when it plays the
        // singer natively: the newest, or null. The ones it replaced are
        // kept until no voice reads them (collectLiveRecordings). Message
        // thread, but for the audio thread's reads.
        std::atomic<const SnippetHead*> liveRecording { nullptr };
        void publishLiveRecording (std::shared_ptr<const voice::RawSample>);
        void collectLiveRecordings();

        // Where carve-core finds the snippets and the live-note recording
        // (carve_engine.h's CarveSnippetTable, handed at bind): the table,
        // how far a Snippet's head is from the Snippet, and the recording.
        struct NativeTable
        {
            const std::atomic<Snippet*>* slots = nullptr;
            size_t count = 0;
            size_t headOffset = 0;
            const std::atomic<const SnippetHead*>* live = nullptr;
        };
        NativeTable nativeTable;

    private:
        struct LiveRecording : SnippetHead
        {
            std::shared_ptr<const voice::RawSample> sample;
            double retiredMs = 0.0;   // when another replaced it; 0 while it is the newest
        };
        std::vector<std::unique_ptr<LiveRecording>> liveRecordings;   // the newest last
    };

    // A snippet, or the live-note recording, as the Rust port reads it
    // (carve-core/src/instruments/utau.rs): flat, laid out as
    // carve_effects.h's CarveFxSnippet. `handle` is the Snippet or the
    // RawSample itself, which the port reports back while a voice reads it.
    struct SnippetView
    {
        const float* audio = nullptr;
        int frames = 0;
        int id = -1;
        double sampleRate = 44100.0;
        double hz = 0.0;
        const void* handle = nullptr;

        static SnippetView of (const juce::AudioBuffer<float>& audio, int id, double sampleRate, double hz,
                               const void* handle) noexcept
        {
            const auto hasAudio = audio.getNumChannels() > 0;
            return { hasAudio ? audio.getReadPointer (0) : nullptr, hasAudio ? audio.getNumSamples() : 0,
                     id, sampleRate, hz, handle };
        }
    };

    // What the port is handed besides MIDI (kernels/plugin/RustPort.h): the
    // Gain knob as its one input; before a block, the snippets the block's
    // triggers name that are ready, and the live-note recording if the
    // block has a note-on; and after it, which of them its voices still
    // read. The bridge marks those as playing and holds the recordings, as
    // the kernel's own voices do, so the singer frees nothing the port may
    // read. Looked up at the block's start rather than at the trigger, which
    // the singer's grace before freeing (UtauSinger's retireGraceMs) covers
    // as it covers the kernel's lookup.
    struct PortBridge
    {
        static constexpr size_t numInputs = 1;
        static constexpr bool handsSnippets = true;
        static constexpr size_t maxOffered = 1024;   // as RustPort's room for a block's MIDI

        explicit PortBridge (Shared& s) noexcept : shared (s) {}

        ~PortBridge()
        {
            for (size_t i = 0; i < numHeld; ++i)
                held[i]->playing.fetch_sub (1);
            for (size_t i = 0; i < numOffered; ++i)
                offered[i]->playing.fetch_sub (1);
        }

        PortBridge (const PortBridge&) = delete;
        PortBridge& operator= (const PortBridge&) = delete;

        void prepare (const kernels::ProcessSpec&) {}

        void before (const kernels::ProcessBlock& block, std::span<float> inputs, std::span<const double>&) noexcept
        {
            inputs[0] = shared.outputGain.load (std::memory_order_relaxed);
            bool wantsLive = false;

            for (const auto& m : block.midi)
            {
                int id = -1;
                double skip = 0.0;

                if (parseTrigger (m, id, skip))
                {
                    if (id < 0 || id >= maxSnippets || numOffered == maxOffered)
                        continue;

                    auto* snippet = shared.table[(size_t) id].load();

                    if (snippet == nullptr || ! snippet->ready.load (std::memory_order_acquire)
                        || std::find (offered.begin(), offered.begin() + (long) numOffered, snippet)
                               != offered.begin() + (long) numOffered)
                        continue;

                    snippet->playing.fetch_add (1);
                    offered[numOffered] = snippet;
                    views[numOffered] = SnippetView::of (snippet->audio, id, snippet->sampleRate, 0.0, snippet);
                    ++numOffered;
                }
                else if (m.isNoteOn())
                {
                    wantsLive = true;
                }
            }

            // Picked up only for a note-on, as the kernel does: a bank loaded
            // while nothing plays costs the audio thread nothing until then.
            if (wantsLive)
                live = shared.liveSample.pickUpShared();
        }

        // Calls hand (views, count, live view or null) before the block.
        template <typename Hand>
        void handSnippets (Hand&& hand) noexcept
        {
            if (live != nullptr)
            {
                liveView = SnippetView::of (live->audio, -1, live->sampleRate, live->hz, live.get());
                hand (views.data(), numOffered, &liveView);
            }
            else
            {
                hand (views.data(), numOffered, static_cast<const SnippetView*> (nullptr));
            }
        }

        // After the block: what the port's voices read now, one handle per
        // voice. Counted before the old counts are let go, so a snippet
        // still read never touches 0.
        void heldAfter (std::span<const void* const> handles) noexcept
        {
            std::array<Snippet*, maxHeld> nowHeld {};
            std::array<std::shared_ptr<const voice::RawSample>, maxHeld> nowRaw {};
            size_t numNowHeld = 0, numNowRaw = 0;

            for (const auto* handle : handles)
            {
                if (auto* snippet = findSnippet (handle); snippet != nullptr && numNowHeld < maxHeld)
                {
                    snippet->playing.fetch_add (1);
                    nowHeld[numNowHeld++] = snippet;
                }
                else if (const auto* raw = findRaw (handle); raw != nullptr && numNowRaw < maxHeld
                         && std::none_of (nowRaw.begin(), nowRaw.begin() + (long) numNowRaw,
                                          [handle] (const auto& r) { return r.get() == handle; }))
                {
                    nowRaw[numNowRaw++] = *raw;
                }
            }

            for (size_t i = 0; i < numHeld; ++i)
                held[i]->playing.fetch_sub (1);
            for (size_t i = 0; i < numOffered; ++i)
                offered[i]->playing.fetch_sub (1);

            held = nowHeld;
            numHeld = numNowHeld;
            numOffered = 0;

            // Letting a recording go here never frees it: the exchange keeps
            // every one it replaced until nobody else holds it.
            for (size_t i = 0; i < maxHeld; ++i)
                heldRaw[i] = i < numNowRaw ? std::move (nowRaw[i]) : nullptr;
            live = nullptr;
        }

        void after (const kernels::ProcessBlock&) noexcept {}

    private:
        static constexpr size_t maxHeld = 32;   // a handle per voice

        Snippet* findSnippet (const void* handle) const noexcept
        {
            for (size_t i = 0; i < numHeld; ++i)
                if (held[i] == handle)
                    return held[i];
            for (size_t i = 0; i < numOffered; ++i)
                if (offered[i] == handle)
                    return offered[i];
            return nullptr;
        }

        const std::shared_ptr<const voice::RawSample>* findRaw (const void* handle) const noexcept
        {
            if (live != nullptr && live.get() == handle)
                return &live;
            for (const auto& raw : heldRaw)
                if (raw != nullptr && raw.get() == handle)
                    return &raw;
            return nullptr;
        }

        Shared& shared;
        std::array<Snippet*, maxOffered> offered {};
        std::array<SnippetView, maxOffered> views {};
        size_t numOffered = 0;
        std::array<Snippet*, maxHeld> held {};
        size_t numHeld = 0;
        std::shared_ptr<const voice::RawSample> live;
        SnippetView liveView;
        std::array<std::shared_ptr<const voice::RawSample>, maxHeld> heldRaw {};
    };

    // For the port: it reports nothing for an editor.
    static void publishMeters (Shared&, std::span<const float>) noexcept {}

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
    // A stop or a seek (kernels::isHalt): the sung notes fade, live ones play on.
    void halt (int fadeSamples) noexcept;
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

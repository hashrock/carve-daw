#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "VocalModelEngine.h"
#include "kernels/plugin/EditorLayout.h"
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
// and the live lyric are handed in through Shared. The voice and its room are
// carve-core's port (VocalModelEngine).
//
// carve-core plays the Modelled Voice natively with its own port of this
// kernel (carve-core/src/instruments/vocal_model/kernel.rs, and score.rs for
// the live keys' planning), reading the same Shared through nativeTable. This
// one is what the host's path plays (CARVE_HOSTED_INSTRUMENTS=1) and what
// `carve-render --check-rust-ports` holds the port against.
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

    // The editor's knobs as data (kernels/plugin/EditorLayout.h), for the app
    // and the web playground.
    static const kernels::layout::EditorLayout editorLayout;

    // A note's movements, relative to the note's start: `count` events from
    // `first`, and where its trigger is, ahead of the note. Laid out as
    // carve_engine.h's CarvePlanHead, which a native kernel (carve-core's
    // vocal_model/kernel.rs) reads through Shared::nativeTable.
    struct PlanHead
    {
        const voice::vocal::Event* first = nullptr;
        std::int32_t count = 0;
        double leadSec = 0.0;
    };

    // A plan and the events its head points at. Fill `events` and
    // `leadSec`, then seal() it before it goes into a table; it does not
    // change after.
    struct Plan : PlanHead
    {
        std::vector<voice::vocal::Event> events;

        void seal() noexcept
        {
            first = events.data();
            count = (std::int32_t) events.size();
        }
    };

    static constexpr int maxPlans = 1 << 16;

    // The live lyric, replaced whole: its moras, and a number made new each
    // time, so the next key after a new lyric starts from its first mora.
    // Laid out as carve_engine.h's CarveLiveLyric.
    struct LiveLyric
    {
        std::uint32_t serial = 0;
        std::int32_t count = 0;
        std::array<voice::vocal::Mora, 64> moras {};
    };

    struct Shared
    {
        Shared();

        // Plans, by id, for the kernel. The message thread replaces an id's
        // plan whole and keeps the old one a while before it is freed: the
        // kernel reads it only for as long as a trigger takes to copy it.
        std::unique_ptr<std::atomic<const Plan*>[]> table;

        // The live lyric's moras. The message thread replaces the lyric
        // whole (setLiveLyric) and frees the old one seconds later
        // (collectLiveLyrics); the kernel reads a mora when a key is
        // pressed, without a lock.
        std::atomic<const LiveLyric*> liveLyric { nullptr };
        void setLiveLyric (const std::vector<voice::vocal::Mora>&, double nowMs);
        void collectLiveLyrics (double nowMs);

        // For the editor.
        std::atomic<bool> voiced { false };
        std::atomic<float> sungHz { 0.0f };

        // Where carve-core finds the plans and the live lyric (carve_engine.h's
        // CarvePlanTable, handed at bind): the table, how far a Plan's head is
        // from the Plan, and the lyric.
        struct NativeTable
        {
            const std::atomic<const Plan*>* slots = nullptr;
            size_t count = 0;
            size_t headOffset = 0;
            const std::atomic<const LiveLyric*>* live = nullptr;
        };
        NativeTable nativeTable;

    private:
        // Message thread only: the lyric now, and those replaced, each with
        // when, until no kernel can still be reading them.
        std::shared_ptr<const LiveLyric> currentLyric;
        std::vector<std::pair<std::shared_ptr<const LiveLyric>, double>> retiredLyrics;
        std::uint32_t lyricSerial = 0;
    };

    // What the native kernel reports after a block (carve-core's
    // vocal_model/kernel.rs), into the window's Shared: whether it is voiced
    // and the pitch it sings.
    static constexpr size_t numMeters = 2;
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < numMeters)
            return;
        s.voiced.store (meters[0] > 0.5f, std::memory_order_relaxed);
        s.sungHz.store (meters[1], std::memory_order_relaxed);
    }

    static juce::MidiMessage createTrigger (int id, double skipSec);
    static bool parseTrigger (const juce::MidiMessage&, int& id, double& skipSec);

    static voice::vocal::Options makeOptions (std::span<const float>);

    explicit VocalModelKernel (Shared& s) : shared (s) {}

    // `backend`: what renders the voice -- the port the app plays, or the C++
    // original `carve-render --check-rust-ports` compares it with.
    VocalModelKernel (Shared& s, VocalModelEngine::Backend b) : shared (s), backend (b) {}

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    void updateSynthOptions (std::span<const float>);
    voice::vocal::Mora nextLiveMora();
    void liveNoteOn (int note, double speedNow);
    void liveNoteOff (int note);
    void stopAll();
    // A stop or a seek (kernels::isHalt): the song's singing ends, a live key sings on.
    void halt();

    double sampleRate = 44100.0;
    VocalModelEngine::Backend backend = VocalModelEngine::defaultBackend;
    std::unique_ptr<VocalModelEngine> synth;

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

    // Where the next key is in the live lyric, and which lyric that was.
    int liveIndex = 0;
    std::uint32_t liveSerial = 0;
    voice::vocal::EventList scratchEvents;

};

} // namespace carve::plugins

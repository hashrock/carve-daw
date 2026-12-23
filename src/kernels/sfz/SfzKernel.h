#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/Exchange.h"
#include "../plugin/PluginKernel.h"
#include "../sampler/Sampler.h"
#include "SfzFile.h"

namespace carve::kernels::sfz
{

// A region as the player reads it, flat: the parsed Region's numbers, the
// enums as ints, its sample's audio, and its controller conditions as a
// range of SourceView::controllers. Laid out as carve_effects.h's
// CarveFxSfzRegion, which the Rust port (carve-core/src/instruments/sfz.rs)
// reads the same bytes as: the C++ player below and the port play from the
// one layout, so they cannot read an instrument differently.
struct RegionView
{
    // The sample: `frames` frames at `left` and `right` (the left again for
    // a mono file), `channels` of them in the file. Null for a sample that
    // could not be read; the region stays silent.
    const float* left = nullptr;
    const float* right = nullptr;
    std::int64_t frames = 0;
    double sampleRate = 44100.0;
    std::int32_t channels = 0;

    std::int32_t loKey = 0, hiKey = 127, loVel = 1, hiVel = 127;
    std::int32_t keyCenter = 60;
    float keyTrack = 100.0f;
    std::int32_t transpose = 0;
    float tune = 0.0f, bendUp = 200.0f, bendDown = -200.0f;
    float volume = 0.0f, amplitude = 100.0f, pan = 0.0f, ampVelTrack = 100.0f;

    std::int64_t offset = 0, end = -1, loopStart = -1, loopEnd = -1;
    std::int32_t loopMode = 0;   // LoopMode
    std::int32_t trigger = 0;    // Trigger

    float ampDelay = 0.0f, ampAttack = 0.0f, ampHold = 0.0f, ampDecay = 0.0f, ampSustain = 100.0f, ampRelease = 0.001f;

    std::int32_t seqLength = 1, seqPosition = 1;
    float loRand = 0.0f, hiRand = 1.0f;
    std::int32_t swLast = -1, swDown = -1, swUp = -1, swPrevious = -1;
    std::int32_t group = 0, offBy = 0;
    std::int32_t offMode = 0;    // OffMode

    std::uint32_t firstController = 0, numControllers = 0;

    float width = 100.0f;
    std::int32_t velocityCurve = -1;   // into SourceView::curves; -1 for the square
    std::uint32_t firstModulation = 0, numModulations = 0;

    static RegionView of (const Region&, const sampler::AudioData*) noexcept;
};

// A controller condition of a region (ControllerRange), as CarveFxSfzController.
struct ControllerView
{
    std::int32_t cc = 0, lo = 0, hi = 127;
};

// A controller moving something of a region (Modulation), as
// CarveFxSfzModulation: `curve` is a place in SourceView::curves.
struct ModulationView
{
    std::int32_t target = 0;   // ModTarget
    std::int32_t cc = 0;
    float depth = 0.0f;
    std::int32_t curve = 0;
};

// A whole instrument as the player reads it, laid out as CarveFxSfz: its
// regions in the file's order, their controller conditions, the
// controllers' values before the song moves them, which keys switch rather
// than play, which a release trigger answers, the switch in force before one
// is pressed, what the controllers move, and the curves (each 128 values)
// they and the velocities go through.
struct SourceView
{
    const RegionView* regions = nullptr;
    std::size_t numRegions = 0;
    const ControllerView* controllers = nullptr;
    std::size_t numControllers = 0;
    float initialControllers[128] {};
    std::uint8_t switchKeys[128] {};
    std::uint8_t releaseKeys[128] {};   // keys some release-trigger region covers
    std::int32_t initialSwitch = -1;
    const ModulationView* modulations = nullptr;
    std::size_t numModulations = 0;
    const CurveTable* curves = nullptr;
    std::size_t numCurves = 0;
};

// What a player plays: an instrument and its samples, decoded. Built off the
// audio thread (plugins/SfzPlugin's makeSfzSource) and handed over through
// the kernel's Shared; never changed after.
struct Source
{
    std::shared_ptr<const Instrument> instrument;

    // Whatever the publisher made the rest from, kept alive with it (its
    // cache holds loads only while a source does).
    std::shared_ptr<const void> owner;

    // One per region, in the instrument's order: the decoded sample, shared
    // between regions (and players) that name the same file. Null for a
    // sample that could not be read; its region stays silent.
    std::vector<std::shared_ptr<const sampler::AudioData>> audio;

    // The instrument and its audio laid out for the player (index()), which
    // reads nothing else: `view` points into the vectors.
    std::vector<RegionView> regions;
    std::vector<ControllerView> controllers;
    std::vector<ModulationView> modulations;
    std::vector<CurveTable> curves;
    SourceView view;

    // Counts up with every publish, so a kernel never goes back to an older
    // one the exchange still holds.
    std::uint64_t serial = 0;

    // Lays the instrument and its audio out (regions, controllers, view).
    // Again after either changes; a copied Source must call it too.
    void index();
};

// An SFZ player, as an internal instrument: each note starts every region
// whose conditions it meets -- key and velocity range, the keyswitch in
// force, the round robin's turn, the random draw, controller ranges -- each
// voice a sample repitched from its key centre through the region's
// amplitude envelope, until the note (or the sample, for a one-shot) ends.
//
// Keyswitches are what the piano roll's articulations will drive: the
// instrument's list of them (Instrument::articulations, each a switch key
// and its sw_label) is what an articulation lane offers, and choosing one is
// a note on the switch key ahead of the note, which this player takes as a
// switch and does not sound. So the player needs nothing more than notes to
// change articulation, whoever sends them: the pattern, a MIDI keyboard, or
// a lane the sync turns into switch notes.
//
// What it plays comes from outside, through Shared (plugins/SfzPlugin, from
// the song's file). Its parameters are a few that any instrument has a use
// for, each at rest leaving the instrument as its author wrote it, and one
// for each MIDI controller, which is how the controls the author gave the
// instrument (Instrument::controls) are set and automated. A controller
// nobody set (`unset`) is where the instrument starts it, so an instrument
// opened for the first time sounds as written; a controller message moves it
// as well, and whichever came last holds.
class SfzKernel
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveSfz", .name = "SFZ Player", .shortName = "SFZ",
                                       .instrument = true, .takesMidi = true };

    enum Parameter { level, attackKnob, releaseKnob, velocityKnob, tuneKnob, firstController };
    static constexpr size_t numParameters = firstController + 128;
    static const std::array<ParameterInfo, numParameters> parameters;

    // A controller parameter's default, below its range: left to the
    // instrument.
    static constexpr float unset = -1.0f;

    static const layout::EditorLayout editorLayout;

    struct Shared
    {
        Exchange<Source> source;

        // What the source was made from, for the publisher to tell an
        // unchanged file from a new one, and what it said of it then (a
        // missing sample). Message thread only.
        juce::String madeFrom, report;

        // The keyswitch in force as the player last left it, for the editor
        // to show which articulation plays; -1 for none. Written by the
        // audio thread.
        std::atomic<int> currentSwitch { -1 };
    };

    // What the Rust port reports after a block: the switch in force.
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (! meters.empty())
            s.currentSwitch.store ((int) meters[0], std::memory_order_relaxed);
    }

    static std::array<float, 1> meterValues (const Shared& s) noexcept
    {
        return { (float) s.currentSwitch.load (std::memory_order_relaxed) };
    }

    // What the port is handed besides notes (kernels::RustPort): the
    // source's view, when another is published, as SoundFontKernel's bridge
    // hands its font. The bridge holds the source while the port reads it.
    struct PortBridge
    {
        static constexpr std::size_t numInputs = 0;
        static constexpr bool handsSfz = true;

        explicit PortBridge (Shared& s) noexcept : shared (s) {}

        void prepare (const ProcessSpec&)
        {
            current = shared.source.get();
            fresh = true;
            next = nullptr;
        }

        void before (const ProcessBlock&, std::span<float>, std::span<const double>&) noexcept
        {
            const auto& latest = shared.source.pickUpShared();
            const auto& against = next != nullptr ? next : current;
            if (latest != nullptr && (against == nullptr || latest->serial > against->serial))
                next = latest;
        }

        void after (const ProcessBlock&) noexcept {}

        // Calls hand (const SourceView* or null) for each change, before the
        // block: the source held after a prepare, then a newer one.
        template <typename Hand>
        void changedSfz (Hand&& hand) noexcept
        {
            if (fresh)
            {
                hand (current != nullptr ? &current->view : nullptr);
                fresh = false;
            }

            if (next != nullptr)
            {
                hand (&next->view);
                current = std::exchange (next, nullptr);
            }
        }

    private:
        Shared& shared;
        std::shared_ptr<const Source> current, next;
        bool fresh = true;
    };

    explicit SfzKernel (Shared& s) noexcept : shared (s) {}

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    // The most voices that sound at once; a note past it takes the voice
    // furthest into its release, or else the oldest.
    static constexpr int maxVoices = 96;

private:
    enum class Stage { delay, attack, hold, decay, sustain, release, done };

    struct Voice
    {
        const RegionView* region = nullptr;
        int note = -1;            // -1 for a release trigger's, which no note-off ends
        int key = 0, velocity = 0;   // what started it
        std::uint32_t age = 0;
        double position = 0.0, baseStep = 1.0, step = 1.0;
        std::int64_t end = 0;      // one past the last frame played
        std::int64_t loopStart = 0, loopEnd = 0;   // loopEnd 0: no loop
        bool loops = false, oneShot = false, sustained = false;
        float gainLeft = 0.0f, gainRight = 0.0f, width = 1.0f;
        // Where the four above that a control moves are headed, and the
        // samples left to get there (rampLeft 0: they are there).
        double toBaseStep = 1.0, baseStepRate = 0.0, bendFactor = 1.0;
        float toLeft = 0.0f, toRight = 0.0f, toWidth = 1.0f;
        float leftRate = 0.0f, rightRate = 0.0f, widthRate = 0.0f;
        int rampLeft = 0;
        // The envelope as the controllers had it when the note began.
        float delay = 0.0f, attack = 0.0f, hold = 0.0f, decay = 0.0f, release = 0.0f;
        Stage stage = Stage::done;
        float level = 0.0f, rate = 0.0f;   // envelope level and its step a sample
        int stageLeft = 0;                 // samples left in a timed stage
        float sustainLevel = 1.0f;

        bool active() const noexcept  { return stage != Stage::done; }
    };

    void takeSource() noexcept;
    void handleMidi (const juce::MidiMessage&) noexcept;
    void noteOn (int note, int velocity) noexcept;
    void noteOff (int note) noexcept;
    void startRegions (int note, int velocity, bool release) noexcept;
    bool meetsConditions (const RegionView&, int note, int velocity) const noexcept;
    void startVoice (const RegionView&, int note, int velocity, bool releaseTrigger) noexcept;
    void release (Voice&) noexcept;
    void cut (Voice&, float seconds) noexcept;
    void enterStage (Voice&, Stage) noexcept;
    void updatePitch (Voice&) const noexcept;
    float modulated (const RegionView&, ModTarget, float base) const noexcept;
    void aim (Voice&) const noexcept;
    void retarget (Voice&) noexcept;
    void advanceRamp (Voice&) const noexcept;
    void setController (int cc, float value) noexcept;
    void applyParameters (std::span<const float>) noexcept;
    int samplesFor (float seconds) const noexcept;
    void render (float* left, float* right, int numSamples) noexcept;
    void renderVoice (Voice&, float* left, float* right, int numSamples) noexcept;
    void advanceEnvelope (Voice&) noexcept;
    float nextRandom() noexcept;

    Shared& shared;
    std::shared_ptr<const Source> source;
    const SourceView* view = nullptr;
    std::array<Voice, maxVoices> voices {};

    double sampleRate = 44100.0;
    std::uint32_t nextAge = 1;
    float levelGain = 1.0f;

    // The parameters as last read; a controller's `unset` until it is set.
    float attackAdded = 0.0f, releaseAmount = 0.0f, velocityAmount = 1.0f, tuneCents = 0.0f;
    std::array<float, 128> controllerParameters {};

    // The channel: held keys (with each one's velocity, for its release
    // trigger), the sustain pedal, the controllers, the bend.
    std::array<bool, 128> held {};
    int numHeld = 0;
    std::array<int, 128> heldVelocity {};
    std::array<std::uint32_t, 128> roundRobin {}, releaseRobin {};
    std::array<float, 128> controllers {};
    bool pedal = false;
    float bend = 0.0f;   // the wheel, as a fraction of its range: -1 to 1
    int currentSwitch = -1, previousNote = -1;

    // The random draw (lorand / hirand): a xorshift, so the port draws the
    // same numbers.
    std::uint32_t randomState = 0x5f2u;

    // One block's worth of output, left then right.
    std::vector<float> scratch;
};

} // namespace carve::kernels::sfz

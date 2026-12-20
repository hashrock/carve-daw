#pragma once

#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/Exchange.h"
#include "../plugin/PluginKernel.h"
#include "../sampler/Sampler.h"
#include "SfzFile.h"

namespace carve::kernels::sfz
{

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

    // The regions each key might start, by trigger: what a note-on and a
    // note-off look through, so neither walks every region of a large
    // library. Built by index().
    std::array<std::vector<int>, 128> attackRegions, releaseRegions;

    // Counts up with every publish, so a kernel never goes back to an older
    // one the exchange still holds.
    std::uint64_t serial = 0;

    // Fills attackRegions and releaseRegions from the instrument.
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
// the song's file): nothing of it is a parameter but the level.
class SfzKernel
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveSfz", .name = "SFZ Player", .shortName = "SFZ",
                                       .instrument = true, .takesMidi = true };

    enum Parameter { level };
    static const std::array<ParameterInfo, 1> parameters;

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
        const Region* region = nullptr;
        const sampler::AudioData* audio = nullptr;
        int note = -1;            // -1 for a release trigger's, which no note-off ends
        std::uint32_t age = 0;
        double position = 0.0, baseStep = 1.0, step = 1.0;
        juce::int64 end = 0;      // one past the last frame played
        juce::int64 loopStart = 0, loopEnd = 0;   // loopEnd 0: no loop
        bool loops = false, oneShot = false, sustained = false;
        float gainLeft = 0.0f, gainRight = 0.0f;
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
    void startRegions (const std::vector<int>& candidates, int note, int velocity, bool release) noexcept;
    bool meetsConditions (const Region&, int note, int velocity) const noexcept;
    void startVoice (int regionIndex, int note, int velocity, bool releaseTrigger) noexcept;
    void release (Voice&) noexcept;
    void cut (Voice&, float seconds) noexcept;
    void enterStage (Voice&, Stage) noexcept;
    void updatePitch (Voice&) const noexcept;
    void render (float* left, float* right, int numSamples) noexcept;
    void renderVoice (Voice&, float* left, float* right, int numSamples) noexcept;
    void advanceEnvelope (Voice&) noexcept;

    Shared& shared;
    std::shared_ptr<const Source> source;
    std::array<Voice, maxVoices> voices {};

    double sampleRate = 44100.0;
    std::uint32_t nextAge = 1;
    float levelGain = 1.0f;

    // The channel: held keys (with each one's velocity, for its release
    // trigger), the sustain pedal, the controllers, the bend.
    std::bitset<128> held;
    std::array<int, 128> heldVelocity {};
    std::array<std::uint32_t, 128> roundRobin {}, releaseRobin {};
    std::array<int, 128> controllers {};
    bool pedal = false;
    float bend = 0.0f;   // the wheel, as a fraction of its range: -1 to 1
    int currentSwitch = -1, previousNote = -1;
    juce::Random random { 0x5f2 };

    // One block's worth of output, left then right.
    std::vector<float> scratch;
};

} // namespace carve::kernels::sfz

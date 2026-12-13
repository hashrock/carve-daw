#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "kernels/plugin/PluginKernel.h"
#include "InstrumentFx.h"

namespace ctd
{
struct Kit;
struct Alias;
struct Instrument;
struct Hit;
struct RenderOptions;
class HitVoice;
} // namespace ctd

namespace carve::plugins
{

// A recorded acoustic kit, as an internal instrument -- without the samples.
//
// Every hit of the kit (26 instruments, 333 hits, from a CC0 multi-sampled
// kit) was analysed into three parts that are put back together as it plays:
//
//   attack  the first 15-160ms of the recording that the other two do not
//           explain, kept as it was (PCM);
//   body    the drum's resonant modes, as decaying sines;
//   noise   what is left -- snare wires, cymbal wash -- as a time-varying
//           spectral envelope played through a random-phase inverse FFT.
//
// So the whole kit is 1.7MB, every hit is a fresh waveform (the noise is
// never the same twice), and each of the three parts has a knob of its own.
// The engine is CtdDecoder.h, a port of the prototype's decoder, which runs
// at the kit's own 48kHz; at any other rate the output is resampled.
//
// Notes follow the General MIDI kit where it has the drum (see getPads); the
// hats share a choke group, so a closed hat stops an open one.
//
// The per-drum knobs live in the plugin's tree as plain properties, not as
// automatable parameters: twenty-eight drums with seven knobs each would bury
// every other automation target, and none of them is the kind of thing that
// moves within a song. The editor writes them, the kernel reads a copy
// (Shared).
//
// The kernel (kernels/plugin/PluginKernel.h); AcousticDrumsPlugin is its type
// (PluginType) and keeps the drums' knobs in its state.
class AcousticDrumsKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveAcousticDrums", .name = "Acoustic Drums", .shortName = "Drums",
                                                .instrument = true, .takesMidi = true };

    // The kit's bus compressor, after everything, off until switched on.
    // Unlike the drums' knobs these are automatable: there are six, and a
    // compressor opening up for a chorus is the kind of thing a song does.
    enum Parameter { compThreshold, compRatio, compAttack, compRelease, compMakeup, compMix };
    static const std::array<kernels::ParameterInfo, 6> parameters;

    enum class Group { kickSnare, hats, toms, cymbals, percussion };

    struct Pad
    {
        const char* id;          // the kit's instrument id (or alias id)
        const char* name;
        const char* shortName;   // what fits on a pad
        std::array<int, 2> notes;   // the second is 0 when there is only one
        float mix;               // the kit's balance against itself
        Group group;
    };

    static constexpr int numPads = 28;
    static const std::array<Pad, numPads>& getPads();
    static const char* getGroupName (Group);

    // The pad a note plays, or -1.
    static int getPadForNote (int note);

    // The knobs every drum has.
    enum class Param { level, tune, decay, attack, body, noise, tone };
    static constexpr int numParams = 7;

    struct ParamSpec
    {
        const char* key;
        const char* name;
        float minimum, maximum, defaultValue;
        const char* unit;
    };

    static const ParamSpec& getParamSpec (Param);
    static juce::String formatValue (Param, float value);

    static const ctd::Kit* getKit();

    // Each pad's knobs, written from the plugin's state, read by the kernel.
    using PadValues = std::array<std::array<std::atomic<float>, numParams>, numPads>;

    // What the decoder is handed for this pad as the knobs stand.
    static ctd::RenderOptions makeRenderOptions (int pad, const PadValues&);
    static fx::BusCompressor::Settings makeCompressorSettings (std::span<const float>);

    struct Shared
    {
        PadValues values;
        std::atomic<bool> compressorOn { false };

        // For the editor: a hit counter per pad (see DrumSynthKernel::DrumActivity
        // for why a counter), and the compressor's reduction and history.
        std::array<std::atomic<std::uint32_t>, numPads> hitCounts {};
        std::atomic<float> reductionDb { 0.0f };
        fx::LevelHistory compressorHistory;
    };

    explicit AcousticDrumsKernel (Shared&);
    ~AcousticDrumsKernel();

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    struct Slot;
    struct Bridge;

    void trigger (int pad, float velocity, bool fullQuality);
    void renderVoices (float* out, int numSamples);
    void killAll();

    double sampleRate = 44100.0;
    std::vector<std::unique_ptr<Slot>> slots;
    std::array<std::uint32_t, numPads> roundRobin {};
    std::uint32_t noteSeed = 0;
    std::uint64_t age = 0;
    std::unique_ptr<Bridge> bridge;
    fx::BusCompressor compressor;
};

} // namespace carve::plugins

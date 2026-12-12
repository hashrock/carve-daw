#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include "kernels/plugin/PluginKernel.h"
#include "BassModel.h"

namespace carve::plugins
{

// The Modelled Bass as a kernel (kernels/plugin/PluginKernel.h): the model
// (BassModel.h) and the keys held. BassModelPlugin shows it to tracktion.
//
// One note per string, as on the instrument. A note that starts while
// another is held is played, as the Legato setting says, by plucking it
// (Retrigger), by hammering on or pulling off on the held note's string, or
// by sliding there; letting the later note go while the earlier one is still
// held goes back to it (a trill). Notes that start together -- a chord, a
// double stop -- are always plucked.
class BassModelKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveBassModel", .name = "Modelled Bass", .shortName = "Bass",
                                                .instrument = true, .takesMidi = true };

    enum Parameter { style, pluck, pickup, height, tone, action, sustain, bright, mute, slide, fretless, legato,
                     drive, amp, volume };
    static const std::array<kernels::ParameterInfo, 15> parameters;

    // For the editor, from the audio thread: each string's stopped fret, the
    // note held on it (-1 for none), and its shape.
    struct StringState
    {
        std::atomic<int> fret { 0 }, held { -1 };
        std::array<std::atomic<float>, 32> shape {};
    };

    struct Shared
    {
        std::array<StringState, bassmodel::numStrings> strings;
    };

    explicit BassModelKernel (Shared& s) : shared (s) {}

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    static bassmodel::Options optionsFrom (std::span<const float>);
    void startNote (int note, float velocity);
    void endNote (int note);
    void show() const noexcept;

    bassmodel::Bass model;
    double sampleRate = 44100.0;

    // The keys down, in the order they went down, and when.
    struct Key { int note = 0; float velocity = 0.0f; std::int64_t at = 0; };
    std::array<Key, 16> keys {};
    int numKeys = 0;
    std::int64_t samplePosition = 0;
};

} // namespace carve::plugins

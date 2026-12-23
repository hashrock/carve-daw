// Where a parameter's value sits on its knob (kernels::knobRangeOf), and the
// Compressor's ratio, which is stored as its inverse and shown reversed.

#include <cmath>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "kernels/buscompressor/BusCompressor.h"
#include "kernels/compressor/Compressor.h"
#include "plugins/DrumSynthKernel.h"
#include "plugins/Parameter.h"

using namespace carve;

TEST_CASE ("Turning a compressor's ratio up is a higher ratio", "[knob-range]")
{
    using C = kernels::compressor::Compressor;
    using B = kernels::buscompressor::BusCompressor;

    const auto ratio = kernels::knobRangeOf (C::parameters[C::ratio]);
    CHECK (std::abs (ratio.convertFrom0to1 (0.0f) - 0.95f) < 1.0e-6f);   // 1.05 : 1
    CHECK (ratio.convertFrom0to1 (1.0f) == 0.0f);                        // INF : 1

    const auto bus = kernels::knobRangeOf (B::parameters[B::ratio]);
    CHECK (bus.convertFrom0to1 (0.0f) == 1.0f);
    CHECK (bus.convertFrom0to1 (1.0f) == 20.0f);
}

TEST_CASE ("A reversed knob reads back where it was set, and stores the same values", "[knob-range][property]")
{
    using C = kernels::compressor::Compressor;

    CHECK (rc::check ("round trip", []
    {
        const auto position = (float) *rc::gen::inRange (0, 1001) / 1000.0f;
        const auto& info = C::parameters[C::ratio];
        plugins::Parameter parameter (info, juce::ValueTree ("PLUGIN"));
        parameter.setNormalisedParameter (position);

        const auto value = parameter.getCurrentValue();
        RC_ASSERT (value >= info.start && value <= info.end);
        RC_ASSERT (std::abs (parameter.getCurrentNormalisedValue() - position) < 1.0e-4f);

        // A value set outright is stored as it is, whichever way the knob runs.
        parameter.setParameter (0.25f);
        RC_ASSERT (parameter.getCurrentValue() == 0.25f);
    }));
}

TEST_CASE ("The clap goes down to 10 ms, its knob's middle where it was", "[knob-range]")
{
    using D = plugins::DrumSynthKernel;
    const auto& decay = D::parameters[D::clapDecay];
    const auto range = kernels::knobRangeOf (decay);
    const auto before = juce::NormalisableRange<float> (0.05f, 0.8f, 0.0f, 0.6f);

    CHECK (decay.defaultValue == 0.05f);
    CHECK (range.convertFrom0to1 (0.0f) == 0.01f);
    CHECK (range.convertFrom0to1 (1.0f) == 0.8f);
    CHECK (std::abs (range.convertFrom0to1 (0.5f) - before.convertFrom0to1 (0.5f)) < 0.001f);
    CHECK (decay.toText (0.01f) == "10 ms");
    CHECK (std::abs (decay.fromText ("10 ms") - 0.01f) < 1.0e-6f);
}

TEST_CASE ("A curve from before a range was widened is read with the range it had", "[knob-range]")
{
    using D = plugins::DrumSynthKernel;
    const auto& decay = D::parameters[D::clapDecay];
    const auto rangeFor = [] (const kernels::ParameterInfo& info, const std::vector<float>& values)
    {
        return kernels::automationRangeOf (info, values, [] (float value) { return value; });
    };

    CHECK (rangeFor (decay, { 0.05f, 0.3f, 0.8f }) == juce::Range<float> (0.05f, 0.8f));
    CHECK (rangeFor (decay, { 0.3f, 0.02f }) == juce::Range<float> (0.01f, 0.8f));

    const auto& snare = D::parameters[D::snareDecay];
    CHECK (rangeFor (snare, { 0.3f }) == juce::Range<float> (snare.start, snare.end));
}

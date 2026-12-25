// The Modelled Bass's factory sounds, played as the app plays them
// (kernels::Ported, carve-core's sound). That it plays in tune, dies away and
// never blows up is tested beside the model (carve-core/tests/models.rs).

#include <algorithm>
#include <cmath>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "kernels/plugin/RustPort.h"
#include "plugins/BassModelKernel.h"

using namespace carve;

TEST_CASE ("Bass model: every factory sound plays at a sensible level", "[bassmodel]")
{
    using K = plugins::BassModelKernel;
    constexpr double rate = 48000.0;
    constexpr int blockSize = 480, blocksPerNote = 40;   // 0.4 s

    for (int i = 0; i < plugins::bassmodel::numFactoryPresets; ++i)
    {
        const auto o = plugins::bassmodel::getFactoryPreset (i);
        std::vector<float> parameters (K::parameters.size());
        parameters[K::style] = (float) o.style;
        parameters[K::pluck] = (float) o.pluck;
        parameters[K::pickup] = (float) o.pickup;
        parameters[K::height] = (float) o.height;
        parameters[K::tone] = (float) o.tone;
        parameters[K::action] = (float) o.action;
        parameters[K::sustain] = (float) o.sustain;
        parameters[K::bright] = (float) o.bright;
        parameters[K::mute] = (float) o.mute;
        parameters[K::slide] = (float) o.slide;
        parameters[K::fretless] = o.fretless ? 1.0f : 0.0f;
        parameters[K::legato] = (float) o.legato;
        parameters[K::drive] = (float) o.drive;
        parameters[K::amp] = (float) o.amp;
        parameters[K::volume] = (float) o.volume;

        kernels::Instance<kernels::Ported<K>> bass;
        bass.prepare ({ rate, blockSize });

        std::vector<float> left ((size_t) blockSize), right ((size_t) blockSize);
        float* channels[] { left.data(), right.data() };
        double sum = 0.0;
        float peak = 0.0f;
        int previous = -1;

        for (const int note : { 28, 33, 40, 36 })
        {
            for (int b = 0; b < blocksPerNote; ++b)
            {
                std::vector<juce::MidiMessage> midi;
                if (b == 0)
                {
                    if (previous >= 0)
                        midi.push_back (juce::MidiMessage::noteOff (1, previous));
                    midi.push_back (juce::MidiMessage::noteOn (1, note, 0.85f));
                    previous = note;
                }
                std::vector<const juce::MidiMessage*> pointers;
                for (const auto& m : midi)
                    pointers.push_back (&m);

                kernels::ProcessBlock block;
                block.channels = channels;
                block.numChannels = 2;
                block.numSamples = blockSize;
                block.midi = kernels::MidiView (pointers.data(), pointers.size());
                block.parameters = parameters;
                bass.process (block);

                for (const auto x : left)
                {
                    sum += (double) x * x;
                    peak = std::max (peak, std::abs (x));
                }
            }
        }

        INFO (plugins::bassmodel::getFactoryPresetName (i));
        const auto level = 10.0 * std::log10 (sum / (4.0 * blocksPerNote * blockSize) + 1e-30);
        CHECK (level > -32.0);
        CHECK (level < -8.0);
        CHECK (peak < 1.0f);
    }
}

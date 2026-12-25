// An SFZ instrument (.sfz), as plugins/SfzPlugin reads one: the text parsed
// (with the input's second half, after a "\0\0", as the file it #includes),
// then played by carve-core's player -- every region given a short made-up sample -- through notes
// across the keyboard, switch keys, the sustain pedal and the bend.
//
// What comes out is held to the reader's ranges (keys and velocities inside
// MIDI's) and to the player's: every sample it writes finite.

#include <cmath>
#include <vector>

#include "FuzzSupport.h"
#include "kernels/plugin/RustPort.h"
#include "kernels/sfz/SfzKernel.h"

using namespace carve;

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    if (size > 64 * 1024)
        return 0;

    // Split on the bytes: a string stops at the first zero.
    size_t split = size;
    for (size_t i = 0; i + 1 < size; ++i)
        if (data[i] == 0 && data[i + 1] == 0)
        {
            split = i;
            break;
        }

    const auto main = fuzz::utf8 (data, split);
    const auto included = split + 2 <= size ? fuzz::utf8 (data + split + 2, size - split - 2) : juce::String();

    auto instrument = std::make_shared<kernels::sfz::Instrument> (kernels::sfz::parse (main, [&included] (const juce::String&)
    {
        return std::optional<juce::String> (included);
    }));

    for (const auto& r : instrument->regions)
    {
        CARVE_FUZZ_CHECK (r.loKey >= 0 && r.hiKey <= 127);
        CARVE_FUZZ_CHECK (r.loVel >= 0 && r.hiVel <= 127);
        CARVE_FUZZ_CHECK (r.sample.isNotEmpty());
    }

    // A tenth of a second of a ramp for every region: loops, offsets and
    // ends past it are the player's to keep inside.
    auto audio = std::make_shared<kernels::sampler::AudioData>();
    audio->buffer.setSize (2, 4410);
    for (int i = 0; i < audio->buffer.getNumSamples(); ++i)
        for (int c = 0; c < 2; ++c)
            audio->buffer.setSample (c, i, (float) i / 4410.0f - 0.5f);

    auto source = std::make_shared<kernels::sfz::Source>();
    source->audio.assign (instrument->regions.size(), audio);
    source->instrument = instrument;
    source->serial = 1;
    source->index();

    kernels::Instance<kernels::Ported<kernels::sfz::SfzKernel>> player;
    player.getShared().source.publish (source);
    player.prepare ({ 44100.0, 128 });

    std::vector<float> left (128), right (128), parameters;
    for (const auto& p : kernels::sfz::SfzKernel::parameters)
        parameters.push_back (p.defaultValue);
    float* channels[] { left.data(), right.data() };

    auto block = [&] (std::vector<juce::MidiMessage> midi)
    {
        std::vector<const juce::MidiMessage*> pointers;
        for (auto& m : midi)
            pointers.push_back (&m);
        kernels::ProcessBlock b;
        b.channels = channels;
        b.numChannels = 2;
        b.numSamples = 128;
        b.midi = kernels::MidiView (pointers.data(), pointers.size());
        b.parameters = parameters;
        player.process (b);
        for (size_t i = 0; i < 128; ++i)
            CARVE_FUZZ_CHECK (std::isfinite (left[i]) && std::isfinite (right[i]));
    };

    for (int note = 0; note < 128; note += 5)
    {
        block ({ juce::MidiMessage::noteOn (1, note, (juce::uint8) (1 + note % 127)),
                 juce::MidiMessage::pitchWheel (1, (note * 128) % 16384) });
        // A controller of each number in turn, by message and by its knob.
        parameters[kernels::sfz::SfzKernel::firstController + (size_t) note] = (float) ((note * 7) % 128);
        block ({ juce::MidiMessage::controllerEvent (1, 64, note % 2 == 0 ? 127 : 0),
                 juce::MidiMessage::controllerEvent (1, (note + 1) % 120, (note * 11) % 128),
                 juce::MidiMessage::noteOff (1, note) });
    }
    block ({ juce::MidiMessage::allNotesOff (1) });
    for (int i = 0; i < 8; ++i)
        block ({});

    return 0;
}

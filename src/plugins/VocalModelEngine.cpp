#include "VocalModelEngine.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <juce_core/juce_core.h>

#ifdef CARVE_RUST_WAVETABLE
#include "carve_vocal.h"
#endif

// Compiled with floating-point contraction off (CMakeLists.txt,
// CARVE_PORTED_KERNEL_SOURCES): the room's arithmetic is what carve-core's
// port (carve-core/src/instruments/vocal_model/mod.rs) repeats, and a fused
// multiply-add would round once where the port rounds twice.
namespace carve::plugins
{

namespace vocal = voice::vocal;

#ifdef CARVE_RUST_WAVETABLE
// The port takes the app's events as they are.
static_assert (sizeof (vocal::Event) == sizeof (CarveVocalEvent));
static_assert (offsetof (vocal::Event, t) == offsetof (CarveVocalEvent, t));
static_assert (offsetof (vocal::Event, kind) == offsetof (CarveVocalEvent, kind));
static_assert (offsetof (vocal::Event, target) == offsetof (CarveVocalEvent, target));
static_assert (offsetof (vocal::Event, value) == offsetof (CarveVocalEvent, value));
static_assert (offsetof (vocal::Event, duration) == offsetof (CarveVocalEvent, duration));

namespace
{
    CarveVocalOptions toPort (const vocal::Options& o)
    {
        CarveVocalOptions c {};
        c.tract_length = o.tractLength;
        c.fold = o.fold;
        c.breath = o.breath;
        c.vibrato = o.vibrato;
        c.vibrato_rate = o.vibratoRate;
        c.drift = o.drift;
        c.volume = o.volume;
        c.brightness = o.brightness;
        c.throat = o.throat;
        c.nasal = o.nasal;
        c.press = o.press;
        c.clarity = o.clarity;
        c.body = o.body;
        c.ring = o.ring;
        c.air = o.air;
        c.register_mix = o.registerMix;
        c.twang = o.twang;
        c.resonance = o.resonance;
        c.pharynx = o.pharynx;
        c.jitter = o.jitter;
        c.shimmer = o.shimmer;
        for (size_t i = 0; i < 5; ++i)
            c.vowel_nasal[i] = o.vowelNasal[i];
        c.seed = o.seed;
        c.vowel_preset = o.vowelPreset;
        return c;
    }
}
#endif

VocalModelEngine::VocalModelEngine (double sampleRate, const vocal::Options& options, Backend backend)
{
   #ifdef CARVE_RUST_WAVETABLE
    if (backend == Backend::rust)
    {
        const auto c = toPort (options);
        port = carve_vocal_new (sampleRate, &c);
        if (port != nullptr)
            return;
    }
   #else
    juce::ignoreUnused (backend);
   #endif

    synth = std::make_unique<vocal::Synth> (sampleRate, options);
    room.prepare (sampleRate);
}

VocalModelEngine::~VocalModelEngine()
{
   #ifdef CARVE_RUST_WAVETABLE
    carve_vocal_free (port);
   #endif
}

// Each call goes to the port when there is one, else to the C++ voice.

void VocalModelEngine::setOption (vocal::Synth::Key key, double value)
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
    {
        carve_vocal_set_option (port, (int) key, value);
        return;
    }
   #endif
    synth->setOption (key, value);
}

void VocalModelEngine::setVowelPreset (int index)
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
    {
        carve_vocal_set_vowel_preset (port, index);
        return;
    }
   #endif
    synth->setVowelPreset (index);
}

void VocalModelEngine::schedule (const vocal::Event* events, int count, double offset)
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
    {
        carve_vocal_schedule (port, reinterpret_cast<const CarveVocalEvent*> (events), count, offset);
        return;
    }
   #endif
    synth->schedule (events, count, offset);
}

void VocalModelEngine::clear()
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
    {
        carve_vocal_clear (port);
        return;
    }
   #endif
    synth->clear();
}

void VocalModelEngine::silence()
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
    {
        carve_vocal_silence (port);
        return;
    }
   #endif
    synth->silence();
}

double VocalModelEngine::time() const
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
        return carve_vocal_time (port);
   #endif
    return synth->time();
}

double VocalModelEngine::getCenter() const
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
        return carve_vocal_center (port);
   #endif
    return synth->getCenter();
}

bool VocalModelEngine::isVoiced() const
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
        return carve_vocal_is_voiced (port);
   #endif
    return synth->isVoiced();
}

double VocalModelEngine::getMeasuredHz() const
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
        return carve_vocal_measured_hz (port);
   #endif
    return synth->getMeasuredHz();
}

void VocalModelEngine::render (float* left, float* right, int numSamples, float wet)
{
   #ifdef CARVE_RUST_WAVETABLE
    if (port != nullptr)
    {
        carve_vocal_render (port, left, right, numSamples, wet);
        return;
    }
   #endif

    while (numSamples > 0)
    {
        const int n = juce::jmin (numSamples, (int) mono.size());
        synth->process (mono.data(), n);

        for (int i = 0; i < n; ++i)
        {
            left[i] = mono[(size_t) i];

            if (right != nullptr)
                right[i] = mono[(size_t) i];
        }

        room.process (mono.data(), left, right, n, wet);

        left += n;

        if (right != nullptr)
            right += n;

        numSamples -= n;
    }
}

//==============================================================================
// The room

void VocalModelEngine::Room::prepare (double rate)
{
    // Mutually prime-ish lengths, 30-75ms; decaying 60dB in about 2.3s, as
    // the prototype's impulse response (a 0.33s time constant) does.
    constexpr double lengthsMs[numLines] = { 29.7, 37.1, 41.1, 43.7, 53.3, 59.9, 67.1, 73.3 };
    constexpr double rt60 = 2.3;

    for (int i = 0; i < numLines; ++i)
    {
        const auto length = juce::jmax (1, (int) std::lround (lengthsMs[i] * 0.001 * rate));
        lines[(size_t) i].assign ((size_t) length, 0.0f);
        positions[(size_t) i] = 0;
        feedback[(size_t) i] = (float) std::pow (10.0, -3.0 * (double) length / (rt60 * rate));
        damp[(size_t) i] = (float) (1.0 - std::exp (-juce::MathConstants<double>::twoPi * 6000.0 / rate));
        state[(size_t) i] = 0.0f;
    }
}

void VocalModelEngine::Room::process (const float* in, float* left, float* right, int n, float wet)
{
    if (lines[0].empty())
        return;

    // The energy the loop adds up to, taken back out: an impulse leaves the
    // room about as loud as it went in.
    float g2 = 0.0f;

    for (auto g : feedback)
        g2 += g * g;

    const float norm = std::sqrt (juce::jmax (0.0f, 1.0f - g2 / (float) numLines)) * 1.4142f;
    const float inGain = 1.0f / std::sqrt ((float) numLines);

    for (int i = 0; i < n; ++i)
    {
        std::array<float, numLines> out {};
        float sum = 0.0f;

        for (size_t k = 0; k < (size_t) numLines; ++k)
        {
            out[k] = lines[k][(size_t) positions[k]];
            sum += out[k];
        }

        float l = 0.0f, r = 0.0f;

        for (size_t k = 0; k < (size_t) numLines; ++k)
        {
            (k % 2 == 0 ? l : r) += out[k];

            // Householder mixing, a loss for the decay, a low-pass for the air.
            const auto mixed = (out[k] - 2.0f / (float) numLines * sum) * feedback[k];
            state[k] += (mixed - state[k]) * damp[k];
            lines[k][(size_t) positions[k]] = state[k] + in[i] * inGain;

            if (++positions[k] >= (int) lines[k].size())
                positions[k] = 0;
        }

        if (wet > 0.0f)
        {
            left[i] += l * norm * wet;

            if (right != nullptr)
                right[i] += r * norm * wet;
            else
                left[i] += r * norm * wet;
        }
    }
}

} // namespace carve::plugins

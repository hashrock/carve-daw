#include "VocalModelVoice.h"

#include <cstddef>

#include "carve_vocal.h"

namespace carve::test
{

namespace vocal = voice::vocal;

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

VocalModelVoice::VocalModelVoice (double sampleRate, const vocal::Options& options)
{
    const auto c = toPort (options);
    port = carve_vocal_new (sampleRate, &c);
}

VocalModelVoice::~VocalModelVoice()
{
    carve_vocal_free (port);
}

void VocalModelVoice::setOption (vocal::OptionKey key, double value)
{
    carve_vocal_set_option (port, (int) key, value);
}

void VocalModelVoice::setVowelPreset (int index)
{
    carve_vocal_set_vowel_preset (port, index);
}

void VocalModelVoice::schedule (const vocal::Event* events, int count, double offset)
{
    carve_vocal_schedule (port, reinterpret_cast<const CarveVocalEvent*> (events), count, offset);
}

void VocalModelVoice::clear()
{
    carve_vocal_clear (port);
}

void VocalModelVoice::silence()
{
    carve_vocal_silence (port);
}

double VocalModelVoice::time() const
{
    return carve_vocal_time (port);
}

double VocalModelVoice::getCenter() const
{
    return carve_vocal_center (port);
}

bool VocalModelVoice::isVoiced() const
{
    return carve_vocal_is_voiced (port);
}

double VocalModelVoice::getMeasuredHz() const
{
    return carve_vocal_measured_hz (port);
}

void VocalModelVoice::render (float* left, float* right, int numSamples, float wet)
{
    carve_vocal_render (port, left, right, numSamples, wet);
}

} // namespace carve::test

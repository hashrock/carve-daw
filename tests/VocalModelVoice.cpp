#include "VocalModelVoice.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>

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

//==============================================================================
namespace
{
    std::vector<vocal::Event> toEvents (const CarveVocalEvent* events, int count)
    {
        const auto* first = reinterpret_cast<const vocal::Event*> (events);
        return { first, first + count };
    }
}

double pressureFor (int midi, char vowel, double center)
{
    return carve_vocal_pressure_for (midi, (std::uint8_t) vowel, center, 1.0);
}

std::vector<vocal::Event> planKey (double t, int midi, const vocal::Mora& mora, double center)
{
    CarveVocalSungNote key {};
    key.t = t;
    key.dur = 1.0;
    key.midi = midi;
    key.mora = *reinterpret_cast<const CarveMora*> (&mora);
    key.dyn = 1.0;
    key.open = 1;
    key.speed = 1.0;
    CarveVocalPlanState state { -1, -1, 0, { -1, -1, -1, -1 } };
    std::array<CarveVocalEvent, 128> events {};
    return toEvents (events.data(), carve_vocal_plan_note (&key, nullptr, nullptr, &state, center, events.data()));
}

std::vector<vocal::Event> planKeyUp (double te)
{
    CarveVocalPlanState state { 'a', -1, 0, { -1, -1, -1, -1 } };
    std::array<CarveVocalEvent, 128> events {};
    return toEvents (events.data(), carve_vocal_plan_release (te, 0.6, 9.0, &state, -1, 0, events.data()));
}

std::vector<vocal::Event> planScore (const std::vector<ScoreNote>& notes, double start, double center)
{
    std::vector<CarveVocalPartNote> in;

    for (const auto& n : notes)
        in.push_back ({ n.t + start, n.dur, n.midi, 100, reinterpret_cast<const CarveMora*> (n.moras.data()), (int) n.moras.size() });

    const std::unique_ptr<CarveVocalPart, decltype (&carve_vocal_part_free)> part (
        carve_vocal_plan_part (in.data(), (int) in.size(), center, 1.0, 1.0, false, nullptr, 0), carve_vocal_part_free);
    std::vector<vocal::Event> out;

    for (int i = 0; i < (int) in.size(); ++i)
    {
        const CarveVocalEvent* first = nullptr;
        const auto count = carve_vocal_part_events (part.get(), i, &first);
        const auto events = toEvents (first, count);
        out.insert (out.end(), events.begin(), events.end());
    }

    for (auto& e : out)
        e.t = std::max (0.0, e.t);

    std::stable_sort (out.begin(), out.end(), [] (const vocal::Event& a, const vocal::Event& b) { return a.t < b.t; });
    return out;
}

} // namespace carve::test

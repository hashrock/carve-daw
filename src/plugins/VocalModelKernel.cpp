#include "VocalModelKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace vocal = voice::vocal;

namespace
{
    constexpr juce::uint8 triggerHeader[] = { 0x7d, 0x43, 0x56 };   // non-commercial id, "CV"

    // The order of Applied::values.
    constexpr vocal::Synth::Key optionKeys[] = {
        vocal::Synth::Key::tractLength, vocal::Synth::Key::fold, vocal::Synth::Key::resonance,
        vocal::Synth::Key::breath, vocal::Synth::Key::press, vocal::Synth::Key::registerMix,
        vocal::Synth::Key::throat, vocal::Synth::Key::twang, vocal::Synth::Key::nasal,
        vocal::Synth::Key::clarity, vocal::Synth::Key::vibrato, vocal::Synth::Key::vibratoRate,
        vocal::Synth::Key::drift, vocal::Synth::Key::brightness, vocal::Synth::Key::body,
        vocal::Synth::Key::ring, vocal::Synth::Key::air, vocal::Synth::Key::volume,
        vocal::Synth::Key::pharynx, vocal::Synth::Key::jitter, vocal::Synth::Key::shimmer
    };

    std::array<double, 21> optionValues (const vocal::Options& o)
    {
        return { o.tractLength, o.fold, o.resonance, o.breath, o.press, o.registerMix, o.throat, o.twang, o.nasal,
                 o.clarity, o.vibrato, o.vibratoRate, o.drift, o.brightness, o.body, o.ring, o.air, o.volume,
                 o.pharynx, o.jitter, o.shimmer };
    }

    float plain (const juce::String& s)         { return s.retainCharacters ("0123456789.-").getFloatValue(); }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
    juce::String times (float v)                { return juce::String::charToString (0x00d7) + juce::String (v, 2); }
    juce::String percent (float v)              { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    juce::String decibels (float v)             { return (v > 0.0f ? "+" : "") + juce::String (v, 1) + " dB"; }
    juce::String signedValue (float v)          { return (v > 0.0f ? "+" : "") + juce::String (v, 2); }

    const vocal::Character& start()             { return vocal::getCharacter (vocal::defaultCharacter); }
}

// In the order the plugin added them before it moved onto this type, with
// the same properties and defaults: songs keep their state. A new singer
// opens as the prototype's page does: the "default" character.
const std::array<kernels::ParameterInfo, 25> VocalModelKernel::parameters {{
    { "tractLength", "tractLength", "Tract Length", 10.5f, 15.0f, 0.0f, 1.0f, (float) start().tractLength,
      [] (float v) { return juce::String (v, 1) + " cm"; }, plain },
    { "fold", "fold", "Fold Size", 0.6f, 0.85f, 0.0f, 1.0f, (float) start().fold, times, plain },
    { "resonance", "resonance", "Resonance", 0.5f, 2.5f, 0.0f, 1.0f, (float) start().resonance, times, plain },
    { "breath", "breath", "Breathiness", 0.0f, 6.0f, 0.0f, 1.0f, (float) start().breath,
      [] (float v) { return juce::String (v, 2); }, plain },
    { "press", "press", "Press", -1.0f, 1.0f, 0.0f, 1.0f, (float) start().press, signedValue, plain },
    { "register", "register", "Register", 0.0f, 1.0f, 0.0f, 1.0f, (float) start().registerMix,
      [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "% head"; }, percentValue },
    { "jitter", "jitter", "Jitter", 0.0f, 3.0f, 0.0f, 1.0f, (float) start().jitter,
      [] (float v) { return juce::String (v, 2) + "%"; }, plain },
    { "shimmer", "shimmer", "Shimmer", 0.0f, 8.0f, 0.0f, 1.0f, (float) start().shimmer,
      [] (float v) { return juce::String (v, 1) + "%"; }, plain },
    { "throat", "throat", "Throat Width", 0.5f, 2.0f, 0.0f, 1.0f, (float) start().throat, times, plain },
    // The pharynx's length against the mouth's: a woman's is shorter than a
    // man's (0.75-0.85), a child's shorter still.
    { "pharynx", "pharynx", "Throat Length", 0.55f, 1.1f, 0.0f, 1.0f, (float) start().pharynx, times, plain },
    { "twang", "twang", "Twang", 0.0f, 1.0f, 0.0f, 1.0f, (float) start().twang, percent, percentValue },
    { "nasal", "nasal", "Nasality", 0.0f, 1.0f, 0.0f, 1.0f, (float) start().nasal, percent, percentValue },
    { "clarity", "clarity", "Vowel Clarity", 0.6f, 1.3f, 0.0f, 1.0f, (float) start().clarity, times, plain },
    { "vowelPreset", "vowelPreset", "Vowel Shapes", 0.0f, (float) (vocal::numVowelPresets - 1), 1.0f, 1.0f, 0.0f,
      [] (float v) { return juce::String (vocal::getVowelPreset (juce::roundToInt (v)).name); },
      [] (const juce::String& s) { return s.trim().equalsIgnoreCase ("standard") ? 1.0f : 0.0f; } },
    { "vibrato", "vibrato", "Vibrato", 0.0f, 2.5f, 0.0f, 1.0f, (float) start().vibrato, times, plain },
    { "vibratoRate", "vibratoRate", "Vibrato Rate", 3.0f, 8.0f, 0.0f, 1.0f, (float) start().vibratoRate,
      [] (float v) { return juce::String (v, 1) + " Hz"; }, plain },
    { "drift", "drift", "Drift", 0.0f, 3.0f, 0.0f, 1.0f, (float) start().drift, times, plain },
    { "brightness", "brightness", "Brightness", -0.5f, 2.0f, 0.0f, 1.0f, (float) start().brightness, percent, percentValue },
    { "body", "body", "Body", -12.0f, 12.0f, 0.0f, 1.0f, (float) start().body, decibels, plain },
    { "ring", "ring", "Ring", -12.0f, 12.0f, 0.0f, 1.0f, (float) start().ring, decibels, plain },
    { "air", "air", "Air", -6.0f, 12.0f, 0.0f, 1.0f, (float) start().air, decibels, plain },
    { "reverb", "reverb", "Room", 0.0f, 0.6f, 0.0f, 1.0f, 0.16f, percent, percentValue },
    { "volume", "volume", "Volume", 0.0f, 1.5f, 0.0f, 1.0f, 0.8f,
      [] (float v) { return v <= 0.0f ? juce::String ("-inf dB")
                                      : juce::String (juce::Decibels::gainToDecibels (v / 0.8f), 1) + " dB"; },
      [] (const juce::String& s) { return 0.8f * juce::Decibels::decibelsToGain (s.getFloatValue()); } },
    { "strength", "strength", "Expression", 0.0f, 2.0f, 0.0f, 1.0f, 1.0f, times, plain },
    // How quickly it moves into each note -- consonants, slurs, scoops: up
    // for a fast song. Skewed so that 1 is in the middle of the knob.
    { "speed", "speed", "Speed", 0.5f, 2.0f, 0.0f, 0.6309f, 1.0f, times, plain },   // log 0.5 / log (0.5 / 1.5)
}};

VocalModelKernel::Shared::Shared()
    : table (new std::atomic<const Plan*>[(size_t) maxPlans])
{
    for (int i = 0; i < maxPlans; ++i)
        table[(size_t) i].store (nullptr, std::memory_order_relaxed);
}

//==============================================================================
juce::MidiMessage VocalModelKernel::createTrigger (int id, double skipSec)
{
    const auto skip = juce::jlimit (0, (1 << 21) - 1, (int) std::lround (skipSec * 10000.0));   // 0.1 ms units

    const juce::uint8 data[] = { triggerHeader[0], triggerHeader[1], triggerHeader[2],
                                 (juce::uint8) ((id >> 14) & 0x7f), (juce::uint8) ((id >> 7) & 0x7f), (juce::uint8) (id & 0x7f),
                                 (juce::uint8) ((skip >> 14) & 0x7f), (juce::uint8) ((skip >> 7) & 0x7f), (juce::uint8) (skip & 0x7f) };

    return juce::MidiMessage::createSysExMessage (data, (int) sizeof (data));
}

bool VocalModelKernel::parseTrigger (const juce::MidiMessage& m, int& id, double& skipSec)
{
    if (! m.isSysEx() || m.getSysExDataSize() != 9)
        return false;

    const auto* d = m.getSysExData();

    if (d[0] != triggerHeader[0] || d[1] != triggerHeader[1] || d[2] != triggerHeader[2])
        return false;

    id = (d[3] << 14) | (d[4] << 7) | d[5];
    skipSec = ((d[6] << 14) | (d[7] << 7) | d[8]) / 10000.0;
    return true;
}

//==============================================================================
// Live keys

void VocalModelKernel::liveNoteOn (int note, double speedNow, Shared& shared)
{
    vocal::Mora mora;   // あ

    {
        const juce::SpinLock::ScopedTryLockType sl (shared.liveLock);

        if (sl.isLocked() && shared.numLiveMoras > 0)
        {
            mora = shared.liveMoras[(size_t) (shared.liveIndex % shared.numLiveMoras)];
            shared.liveIndex = (shared.liveIndex + 1) % shared.numLiveMoras;
        }
    }

    // As the prototype's worklet: a key pressed while the last is held (or
    // just let go) joins it; otherwise it starts afresh, and the consonant
    // delays the vowel, there being no way to start it early.
    auto& s = *synth;
    const double now = s.time();
    const bool joined = live.active && (live.held || now - live.off < 0.05);
    const double lead = vocal::leadTime (mora);
    const double t0 = now + 0.015 + (joined ? std::max (0.05, std::min (lead, std::max (0.06, (now - live.t) * 0.55))) : lead + 0.05);

    vocal::SungNote previous;

    if (joined)
    {
        previous.t = live.t;
        previous.dur = std::max (0.05, t0 - live.t);
        previous.midi = live.midi;
        previous.mora = live.mora;
    }

    if (! joined)
    {
        s.clear();
        liveState = {};
    }
    else if (! live.held)
    {
        s.clear();   // let go a moment ago: cancel the fade and carry on
    }

    vocal::SungNote n;
    n.t = t0;
    n.dur = 1;
    n.midi = note;
    n.mora = mora;
    n.open = true;
    n.speed = speedNow;

    scratchEvents.size = 0;
    vocal::planNote (n, joined ? &previous : nullptr, nullptr, liveState, s.getCenter(), scratchEvents);
    s.schedule (scratchEvents.events, scratchEvents.size);

    live = { true, true, note, mora, t0, 0.0 };
}

void VocalModelKernel::liveNoteOff (int note)
{
    if (! live.active || live.midi != note || ! live.held)
        return;

    auto& s = *synth;
    const double now = s.time();
    live.held = false;
    live.off = now;

    scratchEvents.size = 0;
    vocal::planRelease (std::max (now + 0.12, live.t + 0.15), 0.6, 9, liveState, scratchEvents);
    s.schedule (scratchEvents.events, scratchEvents.size);
}

void VocalModelKernel::stopAll (Shared& shared)
{
    synth->silence();
    live = {};
    liveState = {};

    const juce::SpinLock::ScopedTryLockType sl (shared.liveLock);

    if (sl.isLocked())
        shared.liveIndex = 0;
}

//==============================================================================
// Audio

vocal::Options VocalModelKernel::makeOptions (std::span<const float> p)
{
    vocal::Options o;
    o.tractLength = p[tractLength] / 100.0;
    o.fold = p[fold];
    o.resonance = p[resonance];
    o.breath = p[breath];
    o.press = p[press];
    o.registerMix = p[registerMix];
    o.throat = p[throat];
    o.pharynx = p[pharynx];
    o.jitter = p[jitter];
    o.shimmer = p[shimmer];
    o.twang = p[twang];
    o.nasal = p[nasal];
    o.clarity = p[clarity];
    o.vowelPreset = juce::roundToInt (p[vowelPreset]);
    o.vibrato = p[vibrato];
    o.vibratoRate = p[vibratoRate];
    o.drift = p[drift];
    o.brightness = p[brightness];
    o.body = p[body];
    o.ring = p[ring];
    o.air = p[air];
    o.volume = p[volume];
    return o;
}

void VocalModelKernel::prepare (const kernels::ProcessSpec& spec, Shared&)
{
    sampleRate = spec.sampleRate;
    const auto o = makeOptions (spec.parameters);
    synth = std::make_unique<vocal::Synth> (sampleRate, o);
    applied.values = optionValues (o);
    applied.vowelPreset = o.vowelPreset;
    room.prepare (sampleRate);
}

void VocalModelKernel::updateSynthOptions (std::span<const float> p)
{
    const auto o = makeOptions (p);
    const auto values = optionValues (o);

    for (size_t i = 0; i < values.size(); ++i)
        if (! juce::exactlyEqual (values[i], applied.values[i]))
        {
            synth->setOption (optionKeys[i], values[i]);
            applied.values[i] = values[i];
        }

    if (o.vowelPreset != applied.vowelPreset)
    {
        synth->setVowelPreset (o.vowelPreset);
        applied.vowelPreset = o.vowelPreset;
    }
}

void VocalModelKernel::render (float* left, float* right, int numSamples, float wet)
{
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

void VocalModelKernel::process (const kernels::ProcessBlock& block, Shared& shared) noexcept
{
    if (block.numChannels == 0)
        return;

    for (int ch = 0; ch < block.numChannels; ++ch)
        std::fill_n (block.channels[ch], block.numSamples, 0.0f);

    updateSynthOptions (block.parameters);

    if (block.allNotesOff)
        stopAll (shared);

    auto* left = block.channels[0];
    auto* right = block.numChannels > 1 ? block.channels[1] : nullptr;
    const auto wet = block.parameters[reverb] * 0.35f;
    int pos = 0;

    for (const auto& m : block.midi)
    {
        const int at = juce::jlimit (0, block.numSamples, juce::roundToInt (m.getTimeStamp() * sampleRate));

        if (at > pos)
        {
            render (left + pos, right != nullptr ? right + pos : nullptr, at - pos, wet);
            pos = at;
        }

        int id = -1;
        double skip = 0.0;

        if (parseTrigger (m, id, skip))
        {
            if (id >= 0 && id < maxPlans)
                if (const auto* plan = shared.table[(size_t) id].load())
                    synth->schedule (plan->events.data(), (int) plan->events.size(), synth->time() + plan->leadSec - skip);
        }
        else if (m.isNoteOn())
        {
            liveNoteOn (m.getNoteNumber(), block.parameters[speed], shared);
        }
        else if (m.isNoteOff())
        {
            liveNoteOff (m.getNoteNumber());
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            stopAll (shared);
        }
    }

    if (pos < block.numSamples)
        render (left + pos, right != nullptr ? right + pos : nullptr, block.numSamples - pos, wet);

    shared.voiced.store (synth->isVoiced(), std::memory_order_relaxed);
    shared.sungHz.store (synth->isVoiced() ? (float) synth->getMeasuredHz() : 0.0f, std::memory_order_relaxed);
}

//==============================================================================
// The room

void VocalModelKernel::Room::prepare (double rate)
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

void VocalModelKernel::Room::process (const float* in, float* left, float* right, int n, float wet)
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

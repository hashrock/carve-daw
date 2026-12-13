#include "PianoKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace
{
    const piano::Options defaults;

    juce::String times (float v)                { return juce::String::charToString (0x00d7) + juce::String (v, 2); }
    float plain (const juce::String& s)         { return s.retainCharacters ("0123456789.-").getFloatValue(); }
    juce::String percent (float v)              { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
}

// In the order the plugin added them before it moved onto this type, with
// the same properties and defaults: songs keep their state.
const std::array<kernels::ParameterInfo, 9> PianoKernel::parameters {{
    // Hardness is stored as an exponent: the felt's stiffness is 4^v times
    // the modelled one, so the knob's centre is the instrument as designed.
    { "hardness", "hardness", "Hammer Hardness", -2.0f, 2.0f, 0.0f, 1.0f, 0.0f,
      [] (float v) { return juce::String::charToString (0x00d7) + juce::String (std::pow (4.0f, v), 2); },
      [] (const juce::String& s)
      {
          const auto factor = s.retainCharacters ("0123456789.").getFloatValue();
          return factor > 0.0f ? std::log (factor) / std::log (4.0f) : 0.0f;
      } },
    { "knock", "knock", "Knock", 0.0f, 4.0f, 0.0f, 1.0f, (float) defaults.knock, times, plain },
    { "detune", "detune", "Unison Detune", 0.0f, 5.0f, 0.0f, 1.0f, (float) defaults.detune, times, plain },
    { "sympathetic", "sympathetic", "String Resonance", 0.0f, 3.0f, 0.0f, 1.0f, (float) defaults.sympathetic, times, plain },
    { "brightness", "brightness", "Brightness", 0.0f, 2.0f, 0.0f, 1.0f, (float) defaults.brightness, percent, percentValue },
    { "board", "board", "Soundboard", 0.0f, 2.0f, 0.0f, 1.0f, (float) defaults.board, times, plain },
    { "reverb", "reverb", "Room", 0.0f, 0.6f, 0.0f, 1.0f, (float) defaults.reverb, percent, percentValue },
    { "volume", "volume", "Volume", 0.0f, 1.5f, 0.0f, 1.0f, (float) defaults.volume,
      [] (float v) { return v <= 0.0f ? juce::String ("-inf dB") : juce::String (juce::Decibels::gainToDecibels (v / 0.8f), 1) + " dB"; },
      [] (const juce::String& s) { return 0.8f * juce::Decibels::decibelsToGain (s.getFloatValue()); } },
    { "pedal", "pedal", "Sustain Pedal", 0.0f, 1.0f, 1.0f, 1.0f, 0.0f,
      [] (float v) { return v >= 0.5f ? juce::String ("down") : juce::String ("up"); },
      [] (const juce::String& s) { return s.trim().equalsIgnoreCase ("down") || s.getFloatValue() >= 0.5f ? 1.0f : 0.0f; } },
}};

namespace
{
    using namespace kernels::layout;
    using P = PianoKernel;

    // Where in the instrument each knob acts: the hammer, the strings, the
    // case, the room. The pedal is a parameter (MIDI keyboards here send
    // notes only), so it is a switch in the strings' title band; the app's
    // keyboard has it too.
    constexpr Item pianoItems[] {
        section ("Hammer"),
            knob (P::hardness, "Hardness", Size::large),
            knob (P::knock, "Knock", Size::medium),

        section ("Strings"),
            toggle (P::pedal, "Pedal"),
            knob (P::detune, "Detune", Size::medium),
            knob (P::sympathetic, "Resonance", Size::medium),

        section ("Body"),
            knob (P::brightness, "Bright", Size::medium),
            knob (P::board, "Board", Size::medium),

        section ("Room"),
            knob (P::reverb, "Room", Size::medium),
            knob (P::volume, "Volume", Size::large),
    };
} // namespace

const kernels::layout::EditorLayout PianoKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "piano", .parameters = parameters, .items = pianoItems
};

void PianoKernel::prepare (const kernels::ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    model.prepare (sampleRate);
    allOff();
}

void PianoKernel::allOff() noexcept
{
    model.allNotesOff();
    shared.keysDown[0] = 0;
    shared.keysDown[1] = 0;
    shared.pedalDown = false;
    pedalDown = false;
    midiPedal = false;
}

void PianoKernel::process (const kernels::ProcessBlock& block) noexcept
{
    if (block.numChannels == 0)
        return;

    for (int ch = 0; ch < block.numChannels; ++ch)
        std::fill_n (block.channels[ch], block.numSamples, 0.0f);

    if (block.allNotesOff)
        allOff();

    const auto& p = block.parameters;
    piano::Options o;
    o.hardness = std::pow (4.0, (double) p[hardness]);
    o.knock = p[knock];
    o.detune = p[detune];
    o.sympathetic = p[sympathetic];
    o.brightness = p[brightness];
    o.board = p[board];
    o.reverb = p[reverb];
    o.volume = p[volume];
    model.setOptions (o);

    // The pedal is down if either the switch or the keyboard says so.
    auto updatePedal = [&]
    {
        const bool down = midiPedal || p[pedal] >= 0.5f;

        if (down != pedalDown)
        {
            model.setPedal (down);
            pedalDown = down;
            shared.pedalDown = down;
        }
    };

    updatePedal();

    auto setKey = [&] (int note, bool down)
    {
        if (! juce::isPositiveAndBelow (note, 128))
            return;

        const auto bit = std::uint64_t (1) << (note & 63);
        auto& word = shared.keysDown[note >> 6];

        if (down)
            word.fetch_or (bit, std::memory_order_relaxed);
        else
            word.fetch_and (~bit, std::memory_order_relaxed);
    };

    auto* left = block.channels[0];
    auto* right = block.numChannels > 1 ? block.channels[1] : nullptr;

    // Mono out gets the two sides summed and halved.
    auto renderTo = [&] (int from, int to)
    {
        if (to <= from)
            return;

        if (right != nullptr)
        {
            model.process (left + from, right + from, to - from);
        }
        else
        {
            // Rare enough (a mono track) that a stack buffer in pieces will do.
            float l[256], r[256];

            while (from < to)
            {
                const int n = juce::jmin (256, to - from);
                std::fill_n (l, n, 0.0f);
                std::fill_n (r, n, 0.0f);
                model.process (l, r, n);

                for (int i = 0; i < n; ++i)
                    left[from + i] = 0.5f * (l[i] + r[i]);

                from += n;
            }
        }
    };

    int pos = 0;

    for (const auto& m : block.midi)
    {
        const int at = juce::jlimit (0, block.numSamples, juce::roundToInt (m.getTimeStamp() * sampleRate));

        if (at > pos)
        {
            renderTo (pos, at);
            pos = at;
        }

        if (m.isNoteOn())
        {
            model.noteOn (m.getNoteNumber(), m.getFloatVelocity());
            setKey (m.getNoteNumber(), true);
        }
        else if (m.isNoteOff())
        {
            model.noteOff (m.getNoteNumber());
            setKey (m.getNoteNumber(), false);
        }
        else if (m.isSustainPedalOn() || m.isSustainPedalOff())
        {
            midiPedal = m.isSustainPedalOn();
            updatePedal();
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            allOff();
            updatePedal();
        }
    }

    renderTo (pos, block.numSamples);
    shared.voiceCount = model.getVoiceCount();
}

} // namespace carve::plugins

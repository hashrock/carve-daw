#include "BassModelKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace
{
    const bassmodel::Options d;

    const juce::StringArray styleNames { "Fingers", "Pick", "Thumb", "Pop", "Slap & Pop" };
    const juce::StringArray legatoNames { "Retrigger", "Hammer-on", "Slide" };

    // Notes this close together started as one chord, and are plucked.
    constexpr double chordWindow = 0.02;

    juce::String percent (float v)              { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
    juce::String times (float v)                { return juce::String::charToString (0x00d7) + juce::String (v, 2); }
    float plain (const juce::String& s)         { return s.retainCharacters ("0123456789.-").getFloatValue(); }

    juce::String choiceText (const juce::StringArray& names, float v)
    {
        return names[juce::jlimit (0, juce::jmax (0, names.size() - 1), juce::roundToInt (v))];
    }

    float choiceValue (const juce::StringArray& names, const juce::String& s)
    {
        const int i = names.indexOf (s.trim(), true);
        return (float) (i >= 0 ? i : juce::jlimit (0, juce::jmax (0, names.size() - 1), s.getIntValue()));
    }
}

// In the order the plugin added them before it moved onto this type, with
// the same properties and defaults: songs keep their state.
const std::array<kernels::ParameterInfo, 15> BassModelKernel::parameters {{
    { "style", "style", "Playing Style", 0.0f, 4.0f, 1.0f, 1.0f, (float) d.style,
      [] (float v) { return choiceText (styleNames, v); }, [] (const juce::String& s) { return choiceValue (styleNames, s); } },
    { "pluck", "pluck", "Pluck Position", 0.06f, 0.45f, 0.0f, 1.0f, (float) d.pluck,
      [] (float v) { return juce::String (juce::roundToInt (v * bassmodel::scaleLength * 100.0)) + " cm"; },
      [] (const juce::String& s) { return s.retainCharacters ("0123456789.").getFloatValue() / (float) (bassmodel::scaleLength * 100.0); } },
    { "pickup", "pickup", "Pickup Blend", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.pickup,
      [] (float v) { return v < 0.02f ? juce::String ("neck") : v > 0.98f ? juce::String ("bridge")
                                                    : juce::String (juce::roundToInt (v * 100.0f)) + "% bridge"; },
      [] (const juce::String& s) { return s.retainCharacters ("0123456789.").getFloatValue() * 0.01f; } },
    { "height", "height", "Pickup Height", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.height, percent, percentValue },
    { "tone", "tone", "Tone", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.tone, percent, percentValue },
    { "action", "action", "Action", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.action, percent, percentValue },
    { "sustain", "sustain", "Sustain", 0.2f, 2.0f, 0.0f, 1.0f, (float) d.sustain, times, plain },
    { "bright", "bright", "String Age", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.bright,
      [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "% new"; }, percentValue },
    { "mute", "mute", "Palm Mute", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.mute, percent, percentValue },
    { "slide", "slide", "Slide Time", 0.02f, 0.4f, 0.0f, 1.0f, (float) d.slide,
      [] (float v) { return juce::String (juce::roundToInt (v * 1000.0f)) + " ms"; },
      [] (const juce::String& s) { return s.retainCharacters ("0123456789.").getFloatValue() * 0.001f; } },
    { "fretless", "fretless", "Fretless Slides", 0.0f, 1.0f, 1.0f, 1.0f, (float) d.fretless,
      [] (float v) { return v >= 0.5f ? juce::String ("on") : juce::String ("off"); },
      [] (const juce::String& s) { return s.trim().equalsIgnoreCase ("on") || s.getFloatValue() >= 0.5f ? 1.0f : 0.0f; } },
    { "legato", "legato", "Legato", 0.0f, 2.0f, 1.0f, 1.0f, (float) d.legato,
      [] (float v) { return choiceText (legatoNames, v); }, [] (const juce::String& s) { return choiceValue (legatoNames, s); } },
    { "drive", "drive", "Drive", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.drive, percent, percentValue },
    { "amp", "amp", "DI / Amp", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.amp, percent, percentValue },
    { "volume", "volume", "Volume", 0.0f, 1.5f, 0.0f, 1.0f, (float) d.volume,
      [] (float v) { return v <= 0.0f ? juce::String ("-inf dB") : juce::String (juce::Decibels::gainToDecibels (v / 0.8f), 1) + " dB"; },
      [] (const juce::String& s) { return 0.8f * juce::Decibels::decibelsToGain (s.getFloatValue()); } },
}};

namespace
{
    using namespace kernels::layout;
    using K = BassModelKernel;

    // Grouped by where in the instrument each acts, as on the instrument:
    // the hand that plays, the hand that frets, the strings themselves, then
    // what turns their motion into sound (the pickups) and what shapes it
    // after (the amp). The menus are the playing style and what a note
    // played over a held one does.
    constexpr Item bassModelItems[] {
        section ("Right Hand"),
            choice (K::style, "Fingers|Pick|Thumb|Pop|Slap & Pop", "", NEEDS_TRANS ("Playing style")),
            knob (K::pluck, "Position", Size::large),

        section ("Fretting Hand"),
            choice (K::legato, "Retrigger|Hammer-on|Slide", "", NEEDS_TRANS ("What a note played over a held one does")),
            toggle (K::fretless, "Fretless"),
            knob (K::slide, "Slide", Size::medium),

        section ("Strings"),
            knob (K::action, "Action", Size::medium),
            knob (K::sustain, "Sustain", Size::medium),
            knob (K::bright, "Age", Size::medium),
            knob (K::mute, "Mute", Size::medium),

        pageRow(),
        section ("Pickups"),
            knob (K::pickup, "Neck/Bridge", Size::large),
            knob (K::height, "Height", Size::medium),
            knob (K::tone, "Tone", Size::medium),

        section ("Amp"),
            knob (K::amp, "DI/Amp", Size::medium),
            knob (K::drive, "Drive", Size::medium),
            knob (K::volume, "Volume", Size::large),
    };
} // namespace

const kernels::layout::EditorLayout BassModelKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "bass-model", .parameters = parameters, .items = bassModelItems
};

bassmodel::Options BassModelKernel::optionsFrom (std::span<const float> p)
{
    bassmodel::Options o;
    if (p.size() < parameters.size())
        return o;

    o.style = juce::roundToInt (p[style]);
    o.pluck = p[pluck];
    o.pickup = p[pickup];
    o.height = p[height];
    o.tone = p[tone];
    o.action = p[action];
    o.sustain = p[sustain];
    o.bright = p[bright];
    o.mute = p[mute];
    o.slide = p[slide];
    o.fretless = p[fretless] >= 0.5f;
    o.legato = juce::roundToInt (p[legato]);
    o.drive = p[drive];
    o.amp = p[amp];
    o.volume = p[volume];
    return o;
}

void BassModelKernel::prepare (const kernels::ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    // The strings are built for the options they start with.
    model.setOptions (optionsFrom (spec.parameters));
    model.prepare (sampleRate);
    show();
}

// A key down: plucked, or, while another is held, joined to it as the Legato
// setting says.
void BassModelKernel::startNote (int note, float velocity)
{
    const int mode = model.getOptions().legato;
    const Key* previous = numKeys > 0 ? &keys[(size_t) numKeys - 1] : nullptr;
    const bool join = previous != nullptr && mode != (int) bassmodel::Legato::retrigger
                       && (double) (samplePosition - previous->at) > chordWindow * sampleRate;

    model.noteOn (note, velocity, join && mode == (int) bassmodel::Legato::hammer, join && mode == (int) bassmodel::Legato::slide);

    for (int i = 0; i < numKeys; ++i)
        if (keys[(size_t) i].note == note)
        {
            std::move (keys.begin() + i + 1, keys.begin() + numKeys, keys.begin() + i);
            --numKeys;
            break;
        }

    if (numKeys == (int) keys.size())
    {
        std::move (keys.begin() + 1, keys.end(), keys.begin());
        --numKeys;
    }

    keys[(size_t) numKeys++] = { note, velocity, samplePosition };
}

// A key up. The last one let go while an earlier one is still held goes back
// to that one (pulled off or slid back), as a trill does.
void BassModelKernel::endNote (int note)
{
    int index = -1;

    for (int i = 0; i < numKeys; ++i)
        if (keys[(size_t) i].note == note)
            index = i;

    if (index < 0)
    {
        model.noteOff (note);
        return;
    }

    const bool wasLast = index == numKeys - 1;
    const float velocity = keys[(size_t) index].velocity;
    std::move (keys.begin() + index + 1, keys.begin() + numKeys, keys.begin() + index);
    --numKeys;

    const int mode = model.getOptions().legato;

    if (wasLast && numKeys > 0 && mode != (int) bassmodel::Legato::retrigger)
        model.noteOn (keys[(size_t) numKeys - 1].note, velocity * 0.7,
                      mode == (int) bassmodel::Legato::hammer, mode == (int) bassmodel::Legato::slide);

    model.noteOff (note);
}

void BassModelKernel::process (const kernels::ProcessBlock& block) noexcept
{
    if (block.numChannels == 0)
        return;

    if (block.allNotesOff)
    {
        model.allNotesOff();
        numKeys = 0;
    }

    model.setOptions (optionsFrom (block.parameters));

    auto* out = block.channels[0];
    int pos = 0;

    auto renderTo = [&] (int to)
    {
        if (to > pos)
        {
            model.process (out + pos, to - pos);
            samplePosition += to - pos;
            pos = to;
        }
    };

    for (const auto& m : block.midi)
    {
        renderTo (juce::jlimit (0, block.numSamples, juce::roundToInt (m.getTimeStamp() * sampleRate)));

        if (m.isNoteOn())
            startNote (m.getNoteNumber(), m.getFloatVelocity());
        else if (m.isNoteOff())
            endNote (m.getNoteNumber());
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            model.allNotesOff();
            numKeys = 0;
        }
    }

    renderTo (block.numSamples);

    // Mono: the same on both sides.
    for (int ch = 1; ch < block.numChannels; ++ch)
        if (ch < 2)
            std::copy_n (out, block.numSamples, block.channels[ch]);
        else
            std::fill_n (block.channels[ch], block.numSamples, 0.0f);

    show();
}

void BassModelKernel::show() const noexcept
{
    for (int si = 0; si < bassmodel::numStrings; ++si)
    {
        const auto v = model.view (si);
        auto& s = shared.strings[(size_t) si];
        s.fret.store (v.fret, std::memory_order_relaxed);
        s.held.store (v.held, std::memory_order_relaxed);

        for (size_t k = 0; k < v.shape.size(); ++k)
            s.shape[k].store (v.shape[k], std::memory_order_relaxed);
    }
}

} // namespace carve::plugins

#include "VocalModelKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace vocal = voice::vocal;

namespace
{
    constexpr juce::uint8 triggerHeader[] = { 0x7d, 0x43, 0x56 };   // non-commercial id, "CV"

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
      [] (float v) { return juce::String (vocal::getVowelPresetName (juce::roundToInt (v))); },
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

namespace
{
    using namespace kernels::layout;
    using K = VocalModelKernel;

    // Grouped by the part of the body each acts on, as on the prototype's
    // "voice design" panel: the body's size, the folds and the breath, the
    // throat, the nose, the mouth, then how it sings, and the microphone and
    // room after it. The character menu, the live lyric and what it sings
    // now are the editor's own (app/VocalModelEditor.h).
    constexpr Item vocalModelItems[] {
        section ("Body"),
            knob (K::tractLength, "Tract", Size::large),
            knob (K::fold, "Folds", Size::medium),
            knob (K::resonance, "Resonance", Size::medium),

        section ("Folds & Breath"),
            knob (K::breath, "Breath", Size::large),
            knob (K::press, "Press", Size::medium),
            knob (K::registerMix, "Register", Size::medium),
            knob (K::jitter, "Jitter", Size::small),
            knob (K::shimmer, "Shimmer", Size::small),

        section ("Throat"),
            knob (K::throat, "Width", Size::medium),
            knob (K::pharynx, "Length", Size::medium),
            knob (K::twang, "Twang", Size::medium),

        section ("Nose"),
            knob (K::nasal, "Nasal", Size::medium),

        pageRow(),

        section ("Mouth"),
            choice (K::vowelPreset, "Original|Standard", "", NEEDS_TRANS ("The vowels' shapes")),
            knob (K::clarity, "Clarity", Size::medium),

        section ("Singing"),
            knob (K::strength, "Expression", Size::large),
            knob (K::speed, "Speed", Size::medium),
            knob (K::vibrato, "Vibrato", Size::medium),
            knob (K::vibratoRate, "Vib Rate", Size::small),
            knob (K::drift, "Drift", Size::small),

        section ("Mic & Room"),
            knob (K::brightness, "Bright", Size::medium),
            knob (K::body, "Body", Size::small),
            knob (K::ring, "Ring", Size::small),
            knob (K::air, "Air", Size::small),
            knob (K::reverb, "Room", Size::medium),
            knob (K::volume, "Volume", Size::large),
    };

    static_assert (vocal::numVowelPresets == 2, "the Mouth menu names each vowel preset");
} // namespace

const kernels::layout::EditorLayout VocalModelKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "vocal-model", .parameters = parameters, .items = vocalModelItems
};

VocalModelKernel::Shared::Shared()
    : table (new std::atomic<const Plan*>[(size_t) maxPlans])
{
    for (int i = 0; i < maxPlans; ++i)
        table[(size_t) i].store (nullptr, std::memory_order_relaxed);

    // A Plan is no standard-layout type (its head is a base beside the
    // vector), so where the head sits is measured on one.
    const Plan probe;
    const auto headOffset = (size_t) (reinterpret_cast<const char*> (static_cast<const PlanHead*> (&probe))
                                      - reinterpret_cast<const char*> (&probe));
    nativeTable = { table.get(), (size_t) maxPlans, headOffset, &liveLyric };
}

// A replaced lyric is freed only after this long: the audio thread reads one
// for as long as a key takes to look a mora up.
static constexpr double liveLyricGraceMs = 5000.0;

void VocalModelKernel::Shared::setLiveLyric (const std::vector<vocal::Mora>& moras, double nowMs)
{
    auto lyric = std::make_shared<LiveLyric>();
    lyric->serial = ++lyricSerial;
    lyric->count = (std::int32_t) std::min (moras.size(), lyric->moras.size());
    std::copy_n (moras.begin(), lyric->count, lyric->moras.begin());

    liveLyric.store (lyric.get(), std::memory_order_release);
    if (currentLyric != nullptr)
        retiredLyrics.emplace_back (std::move (currentLyric), nowMs);
    currentLyric = std::move (lyric);
}

void VocalModelKernel::Shared::collectLiveLyrics (double nowMs)
{
    std::erase_if (retiredLyrics, [nowMs] (const auto& r) { return nowMs - r.second > liveLyricGraceMs; });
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

} // namespace carve::plugins

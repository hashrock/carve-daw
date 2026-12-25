#include "Delay.h"

namespace carve::kernels::delay
{

namespace
{
    struct SyncDivision
    {
        const char* name;
        double beats;
    };

    // Index 0 is Free; the rest are in order of length, so the Sync knob
    // sweeps from the fastest repeat to the slowest.
    const SyncDivision syncDivisions[]
    {
        { "Free",  0.0        },
        { "1/16",  0.25       },
        { "1/8T",  1.0 / 3.0  },
        { "1/8",   0.5        },
        { "1/4T",  2.0 / 3.0  },
        { "1/8.",  0.75       },
        { "1/4",   1.0        },
        { "1/4.",  1.5        },
        { "1/2",   2.0        },
    };

    constexpr int numSyncDivisions = (int) (sizeof (syncDivisions) / sizeof (syncDivisions[0]));

    juce::String percentText (float v)          { return juce::String (juce::roundToInt (v)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue(); }

    juce::String hzText (float v)
    {
        return v < 1000.0f ? juce::String (v, v < 10.0f ? 2 : 0) + " Hz"
                           : juce::String (v * 0.001f, 2) + " kHz";
    }

    float hzValue (const juce::String& s)
    {
        const auto v = s.getFloatValue();
        return s.containsIgnoreCase ("k") ? v * 1000.0f : v;
    }

    juce::String msText (float v)
    {
        return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " ms"
                           : juce::String (v * 0.001f, 2) + " s";
    }

    float msValue (const juce::String& s)
    {
        const auto v = s.getFloatValue();
        return s.containsIgnoreCase ("ms") ? v : v * 1000.0f;
    }

    juce::String dbText (float v)               { return juce::String (v, 1) + " dB"; }
    float plainValue (const juce::String& s)    { return s.getFloatValue(); }
} // namespace

const char* Delay::getSyncDivisionName (int index)  { return syncDivisions[juce::jlimit (0, numSyncDivisions - 1, index)].name; }
double Delay::getSyncDivisionBeats (int index)      { return syncDivisions[juce::jlimit (0, numSyncDivisions - 1, index)].beats; }

// The ids, properties, ranges and defaults are the ones songs already hold:
// an eighth-note delay with a third of it coming back, rolled off top and
// bottom, the setting a delay is reached for nine times out of ten.
const std::array<ParameterInfo, 12> Delay::parameters {{
    // Stepped, and named rather than numbered: the value string is what the
    // editor's row shows, so the slider reads "1/8." instead of "5".
    { "sync", "sync", NEEDS_TRANS ("Sync"), 0.0f, (float) (numSyncDivisions - 1), 1.0f, 1.0f, 3.0f,
      [] (float v)               { return juce::String (getSyncDivisionName (juce::roundToInt (v))); },
      [] (const juce::String& s)
      {
          for (int i = 0; i < numSyncDivisions; ++i)
              if (s.trim().equalsIgnoreCase (getSyncDivisionName (i)))
                  return (float) i;

          return 0.0f;
      } },
    { "time", "timeMs", NEEDS_TRANS ("Time"), 10.0f, 2000.0f, 0.0f, 0.35f, 375.0f, msText, msValue },
    { "offset", "offset", NEEDS_TRANS ("R Offset"), 50.0f, 150.0f, 0.0f, 1.0f, 100.0f, percentText, percentValue },
    { "feedback", "feedback", NEEDS_TRANS ("Feedback"), 0.0f, 100.0f, 0.0f, 1.0f, 35.0f, percentText, percentValue },
    { "pingPong", "pingPong", NEEDS_TRANS ("Ping-Pong"), 0.0f, 100.0f, 0.0f, 1.0f, 0.0f, percentText, percentValue },
    { "lowCut", "lowCut", NEEDS_TRANS ("Low Cut"), 20.0f, 2000.0f, 0.0f, 0.35f, 120.0f, hzText, hzValue },
    { "highCut", "highCut", NEEDS_TRANS ("High Cut"), 200.0f, 20000.0f, 0.0f, 0.3f, 6000.0f, hzText, hzValue },
    { "modRate", "modRate", NEEDS_TRANS ("Mod Rate"), 0.02f, 8.0f, 0.0f, 0.4f, 0.6f,
      [] (float v) { return juce::String (v, 2) + " Hz"; }, plainValue },
    { "modDepth", "modDepth", NEEDS_TRANS ("Mod Depth"), 0.0f, 100.0f, 0.0f, 1.0f, 0.0f, percentText, percentValue },
    { "width", "width", NEEDS_TRANS ("Width"), 0.0f, 100.0f, 0.0f, 1.0f, 100.0f, percentText, percentValue },
    { "mix", "mix", NEEDS_TRANS ("Mix"), 0.0f, 100.0f, 0.0f, 1.0f, 25.0f, percentText, percentValue },
    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
}};

namespace
{
    using namespace layout;

    // Where the repeats land, what happens to them on the way round, the
    // wobble, then how much of it is heard.
    constexpr Item delayItems[] {
        section ("Time", 0, true),
            choice (Delay::sync, "Free|1/16|1/8T|1/8|1/4T|1/8.|1/4|1/4.|1/2", "",
                    NEEDS_TRANS ("Lock the time to a note length of the song's tempo, or Free to use the Time knob")),
            knob (Delay::timeMs, "Time", Size::large), knob (Delay::offset, "R Offset", Size::medium),
        section ("Feedback", 0, true),
            knob (Delay::feedback, "Feedback", Size::large), knob (Delay::pingPong, "Ping-Pong", Size::medium),
            row(),
            knob (Delay::lowCut, "Low Cut", Size::small), knob (Delay::highCut, "High Cut", Size::small),
        section ("Modulation", 0, true),
            knob (Delay::modRate, "Mod Rate", Size::medium), knob (Delay::modDepth, "Mod Depth", Size::medium),
        section ("Output", 0, true),
            knob (Delay::mix, "Mix", Size::large),
            row(),
            knob (Delay::width, "Width", Size::small), knob (Delay::outputDb, "Output", Size::small),
    };
} // namespace

const layout::EditorLayout Delay::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "delay", .parameters = parameters, .items = delayItems
};

} // namespace carve::kernels::delay

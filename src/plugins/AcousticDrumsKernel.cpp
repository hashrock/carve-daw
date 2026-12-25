#include "AcousticDrumsKernel.h"

#include <mutex>

#include "InstrumentData.h"

// The decoder is kept as the prototype wrote it (see the note at its top),
// warnings and all.
#if defined (__clang__)
 #pragma clang diagnostic push
 #pragma clang diagnostic ignored "-Weverything"
#elif defined (__GNUC__)
 #pragma GCC diagnostic push
 #pragma GCC diagnostic ignored "-Wconversion"
 #pragma GCC diagnostic ignored "-Wsign-conversion"
 #pragma GCC diagnostic ignored "-Wshadow"
#elif defined(_MSC_VER)
 #pragma warning(push)
 #pragma warning(disable : 4458)   // a local named like a member, which carve_strict_warnings makes an error
#endif
#include "CtdDecoder.h"
#if defined (__clang__)
 #pragma clang diagnostic pop
#elif defined (__GNUC__)
 #pragma GCC diagnostic pop
#elif defined(_MSC_VER)
 #pragma warning(pop)
#endif

namespace carve::plugins
{

namespace
{
    using Group = AcousticDrumsKernel::Group;

    const std::array<AcousticDrumsKernel::Pad, AcousticDrumsKernel::numPads> pads {{
        { "kick",    "Kick",           "Kick",   { 36, 35 }, 1.0f,  Group::kickSnare },
        { "snare",   "Snare",          "Snare",  { 38, 0 },  0.8f,  Group::kickSnare },
        { "rim",     "Rimshot",        "Rim",    { 40, 0 },  0.8f,  Group::kickSnare },
        { "xstick",  "Cross Stick",    "X-Stk",  { 37, 0 },  0.5f,  Group::kickSnare },

        { "hhc",     "Closed Hat",     "CH",     { 42, 0 },  0.35f, Group::hats },
        { "hhp",     "Pedal Hat",      "Pedal",  { 44, 0 },  0.25f, Group::hats },
        { "hhh",     "Half-Open Hat",  "Half",   { 52, 0 },  0.4f,  Group::hats },
        { "hho",     "Open Hat",       "OH",     { 46, 0 },  0.45f, Group::hats },
        { "hhs",     "Hat Splash",     "Splash", { 55, 0 },  0.4f,  Group::hats },

        { "htom",    "High Tom",       "HT",     { 50, 0 },  0.8f,  Group::toms },
        { "mtom",    "Mid Tom",        "MT",     { 48, 47 }, 0.8f,  Group::toms },
        { "ltom",    "Low Tom",        "LT",     { 45, 0 },  0.85f, Group::toms },
        { "ftom",    "Floor Tom",      "FT",     { 43, 41 }, 0.9f,  Group::toms },

        { "crash",   "Crash",          "Crash",  { 49, 57 }, 0.6f,  Group::cymbals },
        { "ride",    "Ride",           "Ride",   { 51, 59 }, 0.4f,  Group::cymbals },
        { "bell",    "Ride Bell",      "Bell",   { 53, 0 },  0.45f, Group::cymbals },

        { "cowbell", "Cowbell",        "Cowbl",  { 56, 0 },  0.45f, Group::percussion },
        { "tamb",    "Tambourine",     "Tamb",   { 54, 0 },  0.4f,  Group::percussion },
        { "shaker",  "Shaker",         "Shakr",  { 70, 82 }, 0.35f, Group::percussion },
        { "claves",  "Claves",         "Clave",  { 75, 0 },  0.45f, Group::percussion },
        { "wbhi",    "Woodblock Hi",   "WB Hi",  { 76, 0 },  0.45f, Group::percussion },
        { "wblo",    "Woodblock Lo",   "WB Lo",  { 77, 0 },  0.45f, Group::percussion },
        { "bongoh",  "Bongo Hi",       "Bng Hi", { 60, 0 },  0.6f,  Group::percussion },
        { "bongol",  "Bongo Lo",       "Bng Lo", { 61, 0 },  0.6f,  Group::percussion },
        { "conga",   "Conga",          "Conga",  { 63, 62 }, 0.65f, Group::percussion },
        { "tumba",   "Tumba",          "Tumba",  { 64, 0 },  0.65f, Group::percussion },
        { "timbh",   "Timbale Hi",     "Tmb Hi", { 65, 0 },  0.6f,  Group::percussion },
        { "timbl",   "Timbale Lo",     "Tmb Lo", { 66, 0 },  0.6f,  Group::percussion },
    }};

    using P = AcousticDrumsKernel::Param;

    const std::array<AcousticDrumsKernel::ParamSpec, AcousticDrumsKernel::numParams> paramSpecs {{
        { "level",  "Level",  -30.0f, 6.0f,  0.0f, "dB" },
        { "tune",   "Tune",   -12.0f, 12.0f, 0.0f, "st" },
        { "decay",  "Decay",  0.25f,  4.0f,  1.0f, "x" },
        { "attack", "Attack", -30.0f, 12.0f, 0.0f, "dB" },
        { "body",   "Body",   -30.0f, 12.0f, 0.0f, "dB" },
        { "noise",  "Noise",  -30.0f, 12.0f, 0.0f, "dB" },
        { "tone",   "Tone",   -6.0f,  6.0f,  0.0f, "dB/oct" },
    }};

    // The kit is parsed once per process and never freed: every instance
    // plays the same data, and it is the data, not a copy, that the voices
    // read from.
    const ctd::Kit* loadKit()
    {
        static std::once_flag once;
        static std::unique_ptr<ctd::Kit> kit;

        std::call_once (once, []
        {
            const auto blob = findInstrumentData ("acoustic-drums.ctd");

            if (blob.data == nullptr)
                return;

            try
            {
                const auto* bytes = static_cast<const std::uint8_t*> (blob.data);
                kit = std::make_unique<ctd::Kit> (ctd::Kit::parse (std::vector<std::uint8_t> (bytes, bytes + blob.size)));
            }
            catch (const std::exception& e)
            {
                juce::Logger::writeToLog (juce::String ("Acoustic Drums: the kit did not load: ") + e.what());
                kit.reset();
            }
        });

        return kit.get();
    }

    const ctd::Alias* findAlias (const ctd::Kit& kit, const char* id)
    {
        for (const auto& alias : kit.aliases)
            if (alias.id == id)
                return &alias;

        return nullptr;
    }

    std::array<std::int8_t, 128> makeNoteMap()
    {
        std::array<std::int8_t, 128> map;
        map.fill (-1);

        for (int i = 0; i < AcousticDrumsKernel::numPads; ++i)
            for (auto note : pads[(size_t) i].notes)
                if (note > 0)
                    map[(size_t) note] = (std::int8_t) i;

        return map;
    }

    // Built when the program starts, after pads (above, in this file), not
    // as a function-local static in getPadForNote: the audio thread is the
    // first to ask, and the first call's guard takes a mutex.
    const std::array<std::int8_t, 128> noteMap = makeNoteMap();
} // namespace

//==============================================================================
const std::array<AcousticDrumsKernel::Pad, AcousticDrumsKernel::numPads>& AcousticDrumsKernel::getPads()
{
    return pads;
}

const char* AcousticDrumsKernel::getGroupName (Group group)
{
    switch (group)
    {
        case Group::kickSnare:  return "Kick & Snare";
        case Group::hats:       return "Hi-Hat";
        case Group::toms:       return "Toms";
        case Group::cymbals:    return "Cymbals";
        case Group::percussion: return "Percussion";
    }

    return "";
}

int AcousticDrumsKernel::getPadForNote (int note)
{
    return juce::isPositiveAndBelow (note, 128) ? noteMap[(size_t) note] : -1;
}

const AcousticDrumsKernel::ParamSpec& AcousticDrumsKernel::getParamSpec (Param p)
{
    return paramSpecs[(size_t) p];
}

juce::String AcousticDrumsKernel::formatValue (Param p, float v)
{
    auto signedText = [] (float x, int decimals)
    {
        return (x > 0.0f ? "+" : "") + juce::String (x, decimals);
    };

    switch (p)
    {
        case P::decay:  return juce::String::charToString (0x00d7) + juce::String (v, 2);
        case P::tune:   return signedText (v, 1) + " st";
        case P::tone:   return signedText (v, 1) + " dB/oct";
        case P::level:
        case P::attack:
        case P::body:
        case P::noise:  return v <= getParamSpec (p).minimum + 0.01f ? juce::String ("off") : signedText (v, 1) + " dB";
    }

    return {};
}

const ctd::Kit* AcousticDrumsKernel::getKit()
{
    return loadKit();
}

fx::BusCompressor::Settings AcousticDrumsKernel::makeCompressorSettings (std::span<const float> p)
{
    fx::BusCompressor::Settings s;
    s.thresholdDb = p[compThreshold];
    s.ratio = p[compRatio];
    s.attackMs = p[compAttack];
    s.releaseMs = p[compRelease];
    s.makeupDb = p[compMakeup];
    s.mix = p[compMix];
    return s;
}

ctd::RenderOptions AcousticDrumsKernel::makeRenderOptions (int pad, const PadValues& values)
{
    auto value = [&values, pad] (Param p) { return values[(size_t) pad][(size_t) p].load (std::memory_order_relaxed); };

    ctd::RenderOptions opts;
    opts.tune = value (P::tune);
    opts.decay = value (P::decay);
    opts.attack = value (P::attack);
    opts.modesGain = value (P::body);
    opts.noiseGain = value (P::noise);
    opts.tilt = value (P::tone);

    // A knob at the bottom of its travel is that part switched off, which
    // also saves synthesising it.
    opts.transient = opts.attack > paramSpecs[(size_t) P::attack].minimum + 0.01;
    opts.modes = opts.modesGain > paramSpecs[(size_t) P::body].minimum + 0.01;
    opts.noise = opts.noiseGain > paramSpecs[(size_t) P::noise].minimum + 0.01;

    // The two toms the kit has no recordings of are its other two, retuned.
    if (auto* kit = loadKit())
        if (auto* alias = findAlias (*kit, pads[(size_t) pad].id))
            opts = ctd::withAlias (*alias, opts);

    return opts;
}

} // namespace carve::plugins

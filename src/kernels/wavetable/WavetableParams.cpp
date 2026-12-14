#include "WavetableParams.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include <juce_audio_formats/juce_audio_formats.h>

namespace carve::kernels::wt
{

namespace
{
    // In Param order.
    const ParamDef defs[] =
    {
        { "aPos",       "A Position",     0.0f, 1.0f, 2.0f / 3.0f, Unit::percent },
        { "aSemi",      "A Semitones",  -36.0f, 36.0f, 0.0f, Unit::semitones, 0.0f, 1.0f },
        { "aFine",      "A Fine",      -100.0f, 100.0f, 0.0f, Unit::cents },
        { "aLevel",     "A Level",        0.0f, 1.0f, 0.75f, Unit::gain },
        { "aPan",       "A Pan",         -1.0f, 1.0f, 0.0f, Unit::pan },
        { "aDetune",    "A Detune",       0.0f, 1.0f, 0.25f, Unit::percent },
        { "aBlend",     "A Blend",        0.0f, 1.0f, 0.75f, Unit::percent },
        { "aWidth",     "A Width",        0.0f, 1.0f, 1.0f, Unit::percent },
        { "aPhase",     "A Phase",        0.0f, 1.0f, 0.0f, Unit::percent },
        { "aRand",      "A Random Phase", 0.0f, 1.0f, 1.0f, Unit::percent },
        { "aWarpAmt",   "A Warp",         0.0f, 1.0f, 0.0f, Unit::percent },

        { "bPos",       "B Position",     0.0f, 1.0f, 0.0f, Unit::percent },
        { "bSemi",      "B Semitones",  -36.0f, 36.0f, 0.0f, Unit::semitones, 0.0f, 1.0f },
        { "bFine",      "B Fine",      -100.0f, 100.0f, 0.0f, Unit::cents },
        { "bLevel",     "B Level",        0.0f, 1.0f, 0.75f, Unit::gain },
        { "bPan",       "B Pan",         -1.0f, 1.0f, 0.0f, Unit::pan },
        { "bDetune",    "B Detune",       0.0f, 1.0f, 0.25f, Unit::percent },
        { "bBlend",     "B Blend",        0.0f, 1.0f, 0.75f, Unit::percent },
        { "bWidth",     "B Width",        0.0f, 1.0f, 1.0f, Unit::percent },
        { "bPhase",     "B Phase",        0.0f, 1.0f, 0.0f, Unit::percent },
        { "bRand",      "B Random Phase", 0.0f, 1.0f, 1.0f, Unit::percent },
        { "bWarpAmt",   "B Warp",         0.0f, 1.0f, 0.0f, Unit::percent },

        { "subLevel",   "Sub Level",      0.0f, 1.0f, 0.6f, Unit::gain },
        { "noiseLevel", "Noise Level",    0.0f, 1.0f, 0.25f, Unit::gain },
        { "noiseColour","Noise Colour",   0.0f, 1.0f, 0.5f, Unit::percent },

        { "cutoff",     "Cutoff",        20.0f, 20000.0f, 2000.0f, Unit::hz, 1000.0f },
        { "resonance",  "Resonance",      0.0f, 1.0f, 0.1f, Unit::percent },
        { "drive",      "Filter Drive",   0.0f, 1.0f, 0.0f, Unit::percent },
        { "keyTrack",   "Key Track",      0.0f, 1.0f, 0.0f, Unit::percent },
        { "filterEnv",  "Filter Env",    -1.0f, 1.0f, 0.0f, Unit::bipolar },

        { "ampA",       "Amp Attack",     0.0f, 10.0f, 0.001f, Unit::seconds, 0.5f },
        { "ampD",       "Amp Decay",      0.0f, 10.0f, 0.5f, Unit::seconds, 0.5f },
        { "ampS",       "Amp Sustain",    0.0f, 1.0f, 1.0f, Unit::percent },
        { "ampR",       "Amp Release",    0.0f, 10.0f, 0.05f, Unit::seconds, 0.5f },
        { "env2A",      "Env 2 Attack",   0.0f, 10.0f, 0.001f, Unit::seconds, 0.5f },
        { "env2D",      "Env 2 Decay",    0.0f, 10.0f, 0.6f, Unit::seconds, 0.5f },
        { "env2S",      "Env 2 Sustain",  0.0f, 1.0f, 0.0f, Unit::percent },
        { "env2R",      "Env 2 Release",  0.0f, 10.0f, 0.3f, Unit::seconds, 0.5f },
        { "env3A",      "Env 3 Attack",   0.0f, 10.0f, 0.001f, Unit::seconds, 0.5f },
        { "env3D",      "Env 3 Decay",    0.0f, 10.0f, 0.6f, Unit::seconds, 0.5f },
        { "env3S",      "Env 3 Sustain",  0.0f, 1.0f, 0.0f, Unit::percent },
        { "env3R",      "Env 3 Release",  0.0f, 10.0f, 0.3f, Unit::seconds, 0.5f },

        { "lfo1Rate",   "LFO 1 Rate",     0.01f, 30.0f, 2.0f, Unit::hz, 2.0f },
        { "lfo2Rate",   "LFO 2 Rate",     0.01f, 30.0f, 0.5f, Unit::hz, 2.0f },

        { "m1Amt",      "Mod 1 Amount",  -1.0f, 1.0f, 0.0f, Unit::bipolar },
        { "m2Amt",      "Mod 2 Amount",  -1.0f, 1.0f, 0.0f, Unit::bipolar },
        { "m3Amt",      "Mod 3 Amount",  -1.0f, 1.0f, 0.0f, Unit::bipolar },
        { "m4Amt",      "Mod 4 Amount",  -1.0f, 1.0f, 0.0f, Unit::bipolar },
        { "m5Amt",      "Mod 5 Amount",  -1.0f, 1.0f, 0.0f, Unit::bipolar },
        { "m6Amt",      "Mod 6 Amount",  -1.0f, 1.0f, 0.0f, Unit::bipolar },
        { "m7Amt",      "Mod 7 Amount",  -1.0f, 1.0f, 0.0f, Unit::bipolar },
        { "m8Amt",      "Mod 8 Amount",  -1.0f, 1.0f, 0.0f, Unit::bipolar },

        { "glide",      "Glide",          0.0f, 2.0f, 0.0f, Unit::seconds, 0.3f },
        { "velocity",   "Velocity",       0.0f, 1.0f, 0.5f, Unit::percent },
        { "volume",     "Volume",         0.0f, 4.0f, 0.5f, Unit::gain, 1.0f },
    };

    static_assert (std::size (defs) == (size_t) numParams);

    // An imported table as the song keeps it: 16-bit frames, gzipped, in base64.
    juce::String encodeFrames (std::span<const float> frames)
    {
        juce::MemoryOutputStream compressed;

        {
            juce::GZIPCompressorOutputStream zip (compressed, 9);

            for (auto x : frames)
                zip.writeShort ((short) juce::jlimit (-32767, 32767, juce::roundToInt (x * 32767.0f)));
        }

        return compressed.getMemoryBlock().toBase64Encoding();
    }

    std::vector<std::int16_t> decodeSamples (const juce::String& text)
    {
        juce::MemoryBlock block;

        if (! block.fromBase64Encoding (text))
            return {};

        juce::MemoryInputStream input (block, false);
        juce::GZIPDecompressorInputStream unzip (input);
        juce::MemoryOutputStream raw;
        raw.writeFromInputStream (unzip, (juce::int64) maxFrames * frameSize * 2);

        const auto count = raw.getDataSize() / 2;
        std::vector<std::int16_t> out (count);
        juce::MemoryInputStream samples (raw.getData(), raw.getDataSize(), false);

        for (auto& x : out)
            x = samples.readShort();

        return out;
    }

    std::vector<float> decodeFrames (const juce::String& text)
    {
        const auto samples = decodeSamples (text);
        std::vector<float> frames (samples.size());

        for (size_t i = 0; i < samples.size(); ++i)
            frames[i] = (float) samples[i] / 32767.0f;

        return frames;
    }
} // namespace

//==============================================================================
const ParamDef& getParamDef (Param p)
{
    return defs[(size_t) juce::jlimit (0, numParams - 1, (int) p)];
}

juce::NormalisableRange<float> getParamRange (Param p)
{
    const auto& def = getParamDef (p);
    juce::NormalisableRange<float> range (def.minimum, def.maximum, def.interval);

    if (def.centre > 0.0f)
        range.setSkewForCentre (def.centre);

    return range;
}

juce::String paramValueToText (Unit unit, float v)
{
    auto signedText = [] (float x, int decimals) { return (x > 0.0f ? "+" : "") + juce::String (x, decimals); };

    switch (unit)
    {
        case Unit::percent:    return juce::String (juce::roundToInt (v * 100.0f)) + "%";
        case Unit::bipolar:    return signedText ((float) juce::roundToInt (v * 100.0f), 0) + "%";
        case Unit::semitones:  return signedText ((float) juce::roundToInt (v), 0) + " st";
        case Unit::cents:      return signedText ((float) juce::roundToInt (v), 0) + " ct";
        case Unit::seconds:    return v < 1.0f ? juce::String (v * 1000.0f, v < 0.01f ? 1 : 0) + " ms" : juce::String (v, 2) + " s";
        case Unit::hz:         return v < 1000.0f ? juce::String (v, v < 10.0f ? 2 : 0) + " Hz" : juce::String (v / 1000.0f, 2) + " kHz";
        case Unit::gain:       return v <= 0.0f ? juce::String ("-inf dB") : juce::String (juce::Decibels::gainToDecibels (v), 1) + " dB";
        case Unit::pan:
        {
            const int p = juce::roundToInt (v * 100.0f);
            return p == 0 ? juce::String ("C") : (p < 0 ? "L" : "R") + juce::String (std::abs (p));
        }
    }

    return juce::String (v);
}

float paramValueFromText (Unit unit, const juce::String& text)
{
    const auto t = text.trim();
    const auto number = t.retainCharacters ("0123456789.-+").getFloatValue();

    switch (unit)
    {
        case Unit::percent:
        case Unit::bipolar:    return number * 0.01f;
        case Unit::seconds:    return t.endsWithIgnoreCase ("ms") ? number * 0.001f : number;
        case Unit::hz:         return t.endsWithIgnoreCase ("khz") ? number * 1000.0f : number;
        case Unit::gain:       return t.startsWithIgnoreCase ("-inf") ? 0.0f : juce::Decibels::decibelsToGain (number);
        case Unit::pan:        return t.startsWithIgnoreCase ("L") ? -number * 0.01f : t.startsWithIgnoreCase ("R") ? number * 0.01f : number;
        case Unit::semitones:
        case Unit::cents:      return number;
    }

    return number;
}

ParamValues getDefaultParamValues()
{
    ParamValues values {};

    for (int i = 0; i < numParams; ++i)
        values[(size_t) i] = defs[i].defaultValue;

    return values;
}

ParamValues readParamValues (const juce::ValueTree& state)
{
    ParamValues values {};

    for (int i = 0; i < numParams; ++i)
        values[(size_t) i] = (float) state.getProperty (defs[i].id, defs[i].defaultValue);

    return values;
}

//==============================================================================
Choices readChoices (const juce::ValueTree& state)
{
    Choices c;
    auto get = [&state] (const juce::Identifier& id, auto fallback)
    {
        return (decltype (fallback)) state.getProperty (id, fallback);
    };

    for (int o = 0; o < 2; ++o)
    {
        const auto i = (size_t) o;
        c.oscOn[i] = get (ids::oscOn (o), c.oscOn[i]);
        c.table[i] = get (ids::oscTable (o), c.table[i]);
        c.voices[i] = get (ids::oscVoices (o), c.voices[i]);
        c.warp[i] = get (ids::oscWarp (o), c.warp[i]);
        c.lfoShape[i] = get (ids::lfoShape (o), c.lfoShape[i]);
        c.lfoSync[i] = get (ids::lfoSync (o), c.lfoSync[i]);
        c.lfoRetrigger[i] = get (ids::lfoRetrigger (o), c.lfoRetrigger[i]);
    }

    c.subOn = get (ids::subOn, c.subOn);
    c.subShape = get (ids::subShape, c.subShape);
    c.subOctave = get (ids::subOctave, c.subOctave);
    c.noiseOn = get (ids::noiseOn, c.noiseOn);
    c.filterType = get (ids::filterType, c.filterType);
    c.polyphony = get (ids::polyphony, c.polyphony);
    c.legato = get (ids::legato, c.legato);
    c.bendRange = get (ids::bendRange, c.bendRange);

    for (int i = 0; i < numModSlots; ++i)
    {
        c.modSource[(size_t) i] = get (ids::modSource (i), c.modSource[(size_t) i]);
        c.modDest[(size_t) i] = get (ids::modDest (i), c.modDest[(size_t) i]);
    }

    return c;
}

juce::StringArray getLfoSyncNames()
{
    return { "Hz", "4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32", "1/4 T", "1/8 T", "1/16 T", "1/4 D", "1/8 D" };
}

double getLfoSyncBeats (int index)
{
    const double beats[] { 0.0, 16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.125, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0, 1.5, 0.75 };
    return juce::isPositiveAndBelow (index, (int) std::size (beats)) ? beats[index] : 0.0;
}

Settings makeSettings (const ParamValues& values, const Choices& c, double bpm)
{
    Settings s;
    auto value = [&values] (Param p) { return values[(size_t) p]; };

    for (int o = 0; o < 2; ++o)
    {
        auto& os = s.osc[(size_t) o];
        const auto i = (size_t) o;
        auto p = [o] (Param ofA) { return oscParam (o, ofA); };

        os.on = c.oscOn[i];
        os.position = value (p (aPosition));
        os.semitones = std::round (value (p (aSemitones)));
        os.cents = value (p (aCents));
        os.level = value (p (aLevel));
        os.pan = value (p (aPan));
        os.voices = juce::jlimit (1, maxUnison, c.voices[i]);
        os.detune = value (p (aDetune));
        os.blend = value (p (aBlend));
        os.width = value (p (aWidth));
        os.phase = value (p (aPhase));
        os.randomPhase = value (p (aRandomPhase));
        os.warp = (Warp) juce::jlimit (0, numWarps - 1, c.warp[i]);
        os.warpAmount = value (p (aWarpAmount));
    }

    s.subOn = c.subOn;
    s.subShape = juce::jlimit (0, 3, c.subShape);
    s.subOctave = juce::jlimit (-2, 0, c.subOctave);
    s.subLevel = value (subLevel);

    s.noiseOn = c.noiseOn;
    s.noiseLevel = value (noiseLevel);
    s.noiseColour = value (noiseColour);

    s.filter = (FilterType) juce::jlimit (0, numFilterTypes - 1, c.filterType);
    s.cutoff = value (cutoff);
    s.resonance = value (resonance);
    s.drive = value (drive);
    s.keyTrack = value (keyTrack);
    s.envAmount = value (filterEnv);

    auto env = [&value] (Param attack) -> EnvSettings
    {
        return { value (attack), value ((Param) (attack + 1)), value ((Param) (attack + 2)), value ((Param) (attack + 3)) };
    };

    s.amp = env (ampAttack);
    s.env2 = env (env2Attack);
    s.env3 = env (env3Attack);

    for (int i = 0; i < 2; ++i)
    {
        auto& lfo = s.lfo[(size_t) i];
        lfo.shape = (LfoShape) juce::jlimit (0, numLfoShapes - 1, c.lfoShape[(size_t) i]);
        lfo.retrigger = c.lfoRetrigger[(size_t) i];

        const double beats = getLfoSyncBeats (c.lfoSync[(size_t) i]);
        lfo.rateHz = beats > 0.0 ? (float) (bpm / 60.0 / beats) : value (i == 0 ? lfo1Rate : lfo2Rate);
    }

    for (int i = 0; i < numModSlots; ++i)
    {
        auto& slot = s.mod[(size_t) i];
        slot.source = juce::jlimit (0, numModSources - 1, c.modSource[(size_t) i]);
        slot.dest = juce::jlimit (0, numModDests - 1, c.modDest[(size_t) i]);
        slot.amount = value ((Param) (mod1Amount + i));
    }

    s.polyphony = juce::jlimit (1, maxPolyphony, c.polyphony);
    s.legato = c.legato;
    s.glide = value (glide);
    s.bendRange = (float) juce::jlimit (0, 24, c.bendRange);
    s.velocity = value (velocity);
    s.volume = value (volume);
    return s;
}

//==============================================================================
std::vector<float> loadImportedFrames (const juce::ValueTree& state, int osc)
{
    if (auto child = state.getChildWithName (ids::importedTable (osc)); child.isValid())
        if (auto frames = decodeFrames (child["data"].toString()); frames.size() >= (size_t) frameSize)
            return frames;

    return {};
}

std::vector<std::int16_t> loadImportedSamples (const juce::ValueTree& state, int osc)
{
    // The same test as loadImportedFrames: a frame at least.
    if (auto child = state.getChildWithName (ids::importedTable (osc)); child.isValid())
        if (auto samples = decodeSamples (child["data"].toString()); samples.size() >= (size_t) frameSize)
            return samples;

    return {};
}

std::shared_ptr<const Table> loadTable (const juce::ValueTree& state, int osc)
{
    if (const auto frames = loadImportedFrames (state, osc); ! frames.empty())
        if (auto table = Table::build (state.getChildWithName (ids::importedTable (osc))["name"].toString(), frames))
            return table;

    const int index = (int) state.getProperty (ids::oscTable (osc), osc == 0 ? defaultTableA : defaultTableB);
    return getFactoryTable (juce::jlimit (0, getNumFactoryTables() - 1, index));
}

juce::String importTable (juce::ValueTree& state, int osc, const juce::File& file, juce::UndoManager* undo)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

    if (reader == nullptr)
        return TRANS ("Could not read the file as audio.");

    const auto length = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) maxFrames * 4096);

    if (length < 8)
        return TRANS ("The file is too short to be a wavetable.");

    juce::AudioBuffer<float> buffer ((int) reader->numChannels, length);
    reader->read (&buffer, 0, length, 0, true, true);

    std::vector<float> mono ((size_t) length, 0.0f);

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < length; ++i)
            mono[(size_t) i] += buffer.getSample (ch, i) / (float) buffer.getNumChannels();

    const auto frames = framesFromAudio (mono.data(), length);

    if (frames.empty())
        return TRANS ("No single cycles found in the file.");

    const auto table = Table::build (file.getFileNameWithoutExtension(), frames);

    juce::ValueTree child (ids::importedTable (osc));
    child.setProperty ("name", file.getFileNameWithoutExtension(), nullptr);
    child.setProperty ("data", encodeFrames (table->raw), nullptr);

    if (auto existing = state.getChildWithName (ids::importedTable (osc)); existing.isValid())
        state.removeChild (existing, undo);

    state.appendChild (child, undo);
    return {};
}

void selectFactoryTable (juce::ValueTree& state, int osc, int index, juce::UndoManager* undo)
{
    if (auto child = state.getChildWithName (ids::importedTable (osc)); child.isValid())
        state.removeChild (child, undo);

    state.setProperty (ids::oscTable (osc), juce::jlimit (0, getNumFactoryTables() - 1, index), undo);
}

} // namespace carve::kernels::wt

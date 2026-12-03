#include "WavetablePlugin.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <iterator>

namespace carve::plugins
{

const char* WavetablePlugin::xmlTypeName = "carveWavetable";

namespace
{
    enum class Unit { percent, bipolar, semitones, cents, seconds, hz, gain, pan };

    struct Def
    {
        const char* id;
        const char* name;
        float minimum, maximum, defaultValue;
        Unit unit;
        float centre = 0.0f;     // a skew putting this value at the middle of the knob
        float interval = 0.0f;
    };

    // In WavetablePlugin::Param order.
    const Def defs[] =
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

    static_assert (std::size (defs) == (size_t) WavetablePlugin::numParams);

    juce::String toText (Unit unit, float v)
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

    float fromText (Unit unit, const juce::String& text)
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

    // An imported table as the song keeps it: 16-bit frames, gzipped, in base64.
    juce::String encodeFrames (const std::vector<float>& frames)
    {
        juce::MemoryOutputStream compressed;

        {
            juce::GZIPCompressorOutputStream zip (compressed, 9);

            for (auto x : frames)
                zip.writeShort ((short) juce::jlimit (-32767, 32767, juce::roundToInt (x * 32767.0f)));
        }

        return compressed.getMemoryBlock().toBase64Encoding();
    }

    std::vector<float> decodeFrames (const juce::String& text)
    {
        juce::MemoryBlock block;

        if (! block.fromBase64Encoding (text))
            return {};

        juce::MemoryInputStream input (block, false);
        juce::GZIPDecompressorInputStream unzip (input);
        juce::MemoryOutputStream raw;
        raw.writeFromInputStream (unzip, (juce::int64) wt::maxFrames * wt::frameSize * 2);

        const auto count = raw.getDataSize() / 2;
        std::vector<float> frames (count);
        juce::MemoryInputStream samples (raw.getData(), raw.getDataSize(), false);

        for (auto& x : frames)
            x = (float) samples.readShort() / 32767.0f;

        return frames;
    }
} // namespace

//==============================================================================
juce::StringArray WavetablePlugin::getLfoSyncNames()
{
    return { "Hz", "4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32", "1/4 T", "1/8 T", "1/16 T", "1/4 D", "1/8 D" };
}

double WavetablePlugin::getLfoSyncBeats (int index)
{
    const double beats[] { 0.0, 16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.125, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0, 1.5, 0.75 };
    return juce::isPositiveAndBelow (index, (int) std::size (beats)) ? beats[index] : 0.0;
}

WavetablePlugin::WavetablePlugin (te::PluginCreationInfo info) : te::Plugin (info)
{
    auto um = getUndoManager();

    for (int o = 0; o < 2; ++o)
    {
        oscOnValue[o].referTo (state, oscOn (o), um, o == 0);
        tableValue[o].referTo (state, oscTable (o), um, o == 0 ? defaultTableA : defaultTableB);
        voicesValue[o].referTo (state, oscVoices (o), um, 1);
        warpValue[o].referTo (state, oscWarp (o), um, 0);
        lfoShapeValue[o].referTo (state, lfoShape (o), um, 0);
        lfoSyncValue[o].referTo (state, lfoSync (o), um, 0);
        lfoRetriggerValue[o].referTo (state, lfoRetrigger (o), um, true);
    }

    subOnValue.referTo (state, "subOn", um, false);
    subShapeValue.referTo (state, "subShape", um, 0);
    subOctaveValue.referTo (state, "subOctave", um, -1);
    noiseOnValue.referTo (state, "noiseOn", um, false);
    filterTypeValue.referTo (state, "filterType", um, 0);
    polyphonyValue.referTo (state, "polyphony", um, 8);
    legatoValue.referTo (state, "legato", um, false);
    bendRangeValue.referTo (state, "bendRange", um, 2);

    for (int i = 0; i < wt::numModSlots; ++i)
    {
        modSourceValue[i].referTo (state, modSource (i), um, 0);
        modDestValue[i].referTo (state, modDest (i), um, 0);
    }

    for (const auto& def : defs)
    {
        auto& value = *values.emplace_back (std::make_unique<juce::CachedValue<float>>());
        value.referTo (state, def.id, um, def.defaultValue);

        juce::NormalisableRange<float> range (def.minimum, def.maximum, def.interval);

        if (def.centre > 0.0f)
            range.setSkewForCentre (def.centre);

        const auto unit = def.unit;
        auto* parameter = addParam (def.id, TRANS (def.name), range,
                                    [unit] (float v) { return toText (unit, v); },
                                    [unit] (const juce::String& s) { return fromText (unit, s); });
        parameter->attachToCurrentValue (value);
        params.push_back (parameter);
    }

    reloadTable (0);
    reloadTable (1);
}

WavetablePlugin::~WavetablePlugin()
{
    notifyListenersOfDeletion();

    for (auto parameter : getAutomatableParameters())
        parameter->detachFromCurrentValue();
}

void WavetablePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    for (auto& value : values)
        te::copyPropertiesToCachedValues (v, *value);

    for (int o = 0; o < 2; ++o)
        te::copyPropertiesToCachedValues (v, oscOnValue[o], tableValue[o], voicesValue[o], warpValue[o],
                                          lfoShapeValue[o], lfoSyncValue[o], lfoRetriggerValue[o]);

    te::copyPropertiesToCachedValues (v, subOnValue, subShapeValue, subOctaveValue, noiseOnValue, filterTypeValue,
                                      polyphonyValue, legatoValue, bendRangeValue);

    for (int i = 0; i < wt::numModSlots; ++i)
        te::copyPropertiesToCachedValues (v, modSourceValue[i], modDestValue[i]);

    for (int o = 0; o < 2; ++o)
    {
        const auto type = importedTable (o);
        auto mine = state.getChildWithName (type);
        auto theirs = v.getChildWithName (type);

        if (mine.isValid())
            state.removeChild (mine, nullptr);

        if (theirs.isValid())
            state.appendChild (theirs.createCopy(), nullptr);
    }

    for (auto parameter : getAutomatableParameters())
        parameter->updateFromAttachedValue();

    reloadTable (0);
    reloadTable (1);
}

//==============================================================================
std::shared_ptr<const wt::Table> WavetablePlugin::getTable (int osc) const
{
    const juce::SpinLock::ScopedLockType sl (publishLock);
    return published[(size_t) (osc & 1)];
}

void WavetablePlugin::publish (int osc, std::shared_ptr<const wt::Table> table)
{
    std::shared_ptr<const wt::Table> old;

    {
        const juce::SpinLock::ScopedLockType sl (publishLock);
        old = std::exchange (published[(size_t) osc], std::move (table));
    }

    const auto now = juce::Time::getMillisecondCounter();

    if (old != nullptr)
        retired.emplace_back (std::move (old), now);

    // Gone once nobody else -- the audio thread included -- holds one.
    retired.erase (std::remove_if (retired.begin(), retired.end(), [now] (const auto& r)
    {
        return r.first.use_count() == 1 && now - r.second > 500;
    }), retired.end());
}

void WavetablePlugin::reloadTable (int osc)
{
    std::shared_ptr<const wt::Table> table;

    if (auto child = state.getChildWithName (importedTable (osc)); child.isValid())
    {
        const auto frames = decodeFrames (child["data"].toString());

        if (frames.size() >= (size_t) wt::frameSize)
            table = wt::Table::build (child["name"].toString(), frames);
    }

    if (table == nullptr)
    {
        // Straight from the tree: the CachedValue may not have heard yet.
        const int index = (int) state.getProperty (oscTable (osc), osc == 0 ? defaultTableA : defaultTableB);
        table = wt::getFactoryTable (juce::jlimit (0, wt::getNumFactoryTables() - 1, index));
    }

    if (table != getTable (osc))
        publish (osc, std::move (table));
}

void WavetablePlugin::selectFactoryTable (int osc, int index)
{
    auto um = getUndoManager();

    if (auto child = state.getChildWithName (importedTable (osc)); child.isValid())
        state.removeChild (child, um);

    state.setProperty (oscTable (osc), juce::jlimit (0, wt::getNumFactoryTables() - 1, index), um);
    reloadTable (osc);
}

juce::String WavetablePlugin::importTable (int osc, const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

    if (reader == nullptr)
        return TRANS ("Could not read the file as audio.");

    const auto length = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) wt::maxFrames * 4096);

    if (length < 8)
        return TRANS ("The file is too short to be a wavetable.");

    juce::AudioBuffer<float> buffer ((int) reader->numChannels, length);
    reader->read (&buffer, 0, length, 0, true, true);

    std::vector<float> mono ((size_t) length, 0.0f);

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < length; ++i)
            mono[(size_t) i] += buffer.getSample (ch, i) / (float) buffer.getNumChannels();

    const auto frames = wt::framesFromAudio (mono.data(), length);

    if (frames.empty())
        return TRANS ("No single cycles found in the file.");

    const auto table = wt::Table::build (file.getFileNameWithoutExtension(), frames);

    juce::ValueTree child (importedTable (osc));
    child.setProperty ("name", file.getFileNameWithoutExtension(), nullptr);
    child.setProperty ("data", encodeFrames (table->raw), nullptr);

    auto um = getUndoManager();

    if (auto existing = state.getChildWithName (importedTable (osc)); existing.isValid())
        state.removeChild (existing, um);

    state.appendChild (child, um);
    reloadTable (osc);
    return {};
}

void WavetablePlugin::valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id)
{
    te::Plugin::valueTreePropertyChanged (v, id);

    if (v == state)
        for (int o = 0; o < 2; ++o)
            if (id == oscTable (o))
                reloadTable (o);
}

void WavetablePlugin::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child)
{
    te::Plugin::valueTreeChildAdded (parent, child);

    if (parent == state)
        for (int o = 0; o < 2; ++o)
            if (child.hasType (importedTable (o)))
                reloadTable (o);
}

void WavetablePlugin::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int index)
{
    te::Plugin::valueTreeChildRemoved (parent, child, index);

    if (parent == state)
        for (int o = 0; o < 2; ++o)
            if (child.hasType (importedTable (o)))
                reloadTable (o);
}

//==============================================================================
wt::Settings WavetablePlugin::readSettings (double bpm) const
{
    wt::Settings s;
    auto value = [this] (Param p) { return params[(size_t) p]->getCurrentValue(); };

    for (int o = 0; o < 2; ++o)
    {
        auto& os = s.osc[(size_t) o];
        auto p = [o] (Param ofA) { return oscParam (o, ofA); };

        os.on = oscOnValue[o].get();
        os.position = value (p (aPosition));
        os.semitones = std::round (value (p (aSemitones)));
        os.cents = value (p (aCents));
        os.level = value (p (aLevel));
        os.pan = value (p (aPan));
        os.voices = juce::jlimit (1, wt::maxUnison, voicesValue[o].get());
        os.detune = value (p (aDetune));
        os.blend = value (p (aBlend));
        os.width = value (p (aWidth));
        os.phase = value (p (aPhase));
        os.randomPhase = value (p (aRandomPhase));
        os.warp = (wt::Warp) juce::jlimit (0, wt::numWarps - 1, warpValue[o].get());
        os.warpAmount = value (p (aWarpAmount));
    }

    s.subOn = subOnValue.get();
    s.subShape = juce::jlimit (0, 3, subShapeValue.get());
    s.subOctave = juce::jlimit (-2, 0, subOctaveValue.get());
    s.subLevel = value (subLevel);

    s.noiseOn = noiseOnValue.get();
    s.noiseLevel = value (noiseLevel);
    s.noiseColour = value (noiseColour);

    s.filter = (wt::FilterType) juce::jlimit (0, wt::numFilterTypes - 1, filterTypeValue.get());
    s.cutoff = value (cutoff);
    s.resonance = value (resonance);
    s.drive = value (drive);
    s.keyTrack = value (keyTrack);
    s.envAmount = value (filterEnv);

    auto env = [&value] (Param attack) -> wt::EnvSettings
    {
        return { value (attack), value ((Param) (attack + 1)), value ((Param) (attack + 2)), value ((Param) (attack + 3)) };
    };

    s.amp = env (ampAttack);
    s.env2 = env (env2Attack);
    s.env3 = env (env3Attack);

    for (int i = 0; i < 2; ++i)
    {
        auto& lfo = s.lfo[(size_t) i];
        lfo.shape = (wt::LfoShape) juce::jlimit (0, wt::numLfoShapes - 1, lfoShapeValue[i].get());
        lfo.retrigger = lfoRetriggerValue[i].get();

        const double beats = getLfoSyncBeats (lfoSyncValue[i].get());
        lfo.rateHz = beats > 0.0 ? (float) (bpm / 60.0 / beats) : value (i == 0 ? lfo1Rate : lfo2Rate);
    }

    for (int i = 0; i < wt::numModSlots; ++i)
    {
        auto& slot = s.mod[(size_t) i];
        slot.source = juce::jlimit (0, wt::numModSources - 1, modSourceValue[i].get());
        slot.dest = juce::jlimit (0, wt::numModDests - 1, modDestValue[i].get());
        slot.amount = value ((Param) (mod1Amount + i));
    }

    s.polyphony = juce::jlimit (1, wt::maxPolyphony, polyphonyValue.get());
    s.legato = legatoValue.get();
    s.glide = value (glide);
    s.bendRange = (float) juce::jlimit (0, 24, bendRangeValue.get());
    s.velocity = value (velocity);
    s.volume = value (volume);
    return s;
}

void WavetablePlugin::initialise (const te::PluginInitialisationInfo& info)
{
    synth.prepare (info.sampleRate);

    const juce::SpinLock::ScopedLockType sl (publishLock);
    live = published;
}

void WavetablePlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr)
        return;

    SCOPED_REALTIME_CHECK
    const juce::ScopedNoDenormals noDenormals;

    auto& buffer = *fc.destBuffer;
    const int numChannels = buffer.getNumChannels();

    if (numChannels == 0)
        return;

    buffer.clear (fc.bufferStartSample, fc.bufferNumSamples);

    {
        const juce::SpinLock::ScopedTryLockType sl (publishLock);

        if (sl.isLocked())
            for (size_t o = 0; o < 2; ++o)
                if (live[o] != published[o])
                    live[o] = published[o];
    }

    synth.setTables (live[0].get(), live[1].get());

    double bpm = 120.0;

    if (lfoSyncValue[0].get() > 0 || lfoSyncValue[1].get() > 0)
    {
        tempoPosition.set (fc.editTime.getStart());
        bpm = juce::jmax (1.0, tempoPosition.getTempo());
    }

    const auto settings = readSettings (bpm);
    synth.setSettings (settings);

    if (fc.bufferForMidiMessages != nullptr && fc.bufferForMidiMessages->isAllNotesOff)
        synth.allNotesOff();

    auto* left = buffer.getWritePointer (0, fc.bufferStartSample);
    auto* right = numChannels > 1 ? buffer.getWritePointer (1, fc.bufferStartSample) : nullptr;

    auto renderTo = [&] (int from, int to)
    {
        if (to <= from)
            return;

        if (right != nullptr)
        {
            synth.process (left + from, right + from, to - from);
            return;
        }

        float l[256], r[256];

        while (from < to)
        {
            const int n = juce::jmin (256, to - from);
            std::fill_n (l, n, 0.0f);
            std::fill_n (r, n, 0.0f);
            synth.process (l, r, n);

            for (int i = 0; i < n; ++i)
                left[from + i] += 0.5f * (l[i] + r[i]);

            from += n;
        }
    };

    int pos = 0;

    if (fc.bufferForMidiMessages != nullptr)
    {
        for (const auto& m : *fc.bufferForMidiMessages)
        {
            const int at = juce::jlimit (0, fc.bufferNumSamples, juce::roundToInt (m.getTimeStamp() * sampleRate));

            if (at > pos)
            {
                renderTo (pos, at);
                pos = at;
            }

            if (m.isNoteOn())
            {
                sustained.reset ((size_t) m.getNoteNumber());
                synth.noteOn (m.getNoteNumber(), m.getFloatVelocity());
            }
            else if (m.isNoteOff())
            {
                if (sustainDown)
                    sustained.set ((size_t) m.getNoteNumber());
                else
                    synth.noteOff (m.getNoteNumber());
            }
            else if (m.isPitchWheel())
            {
                synth.setPitchBend ((float) (m.getPitchWheelValue() - 8192) / 8192.0f);
            }
            else if (m.isControllerOfType (1))
            {
                synth.setModWheel ((float) m.getControllerValue() / 127.0f);
            }
            else if (m.isSustainPedalOn())
            {
                sustainDown = true;
            }
            else if (m.isSustainPedalOff())
            {
                sustainDown = false;

                for (int n = 0; n < 128; ++n)
                    if (sustained.test ((size_t) n))
                        synth.noteOff (n);

                sustained.reset();
            }
            else if (m.isAllNotesOff() || m.isAllSoundOff())
            {
                synth.allNotesOff();
                sustained.reset();
                sustainDown = false;
            }
        }
    }

    renderTo (pos, fc.bufferNumSamples);

    const float gain = settings.volume;

    for (int ch = 0; ch < juce::jmin (2, numChannels); ++ch)
        buffer.applyGain (ch, fc.bufferStartSample, fc.bufferNumSamples, gain);

    for (int ch = 2; ch < numChannels; ++ch)
        buffer.clear (ch, fc.bufferStartSample, fc.bufferNumSamples);
}

} // namespace carve::plugins

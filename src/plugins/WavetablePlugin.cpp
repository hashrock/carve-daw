#include "WavetablePlugin.h"
#include "base/RealtimeScope.h"

namespace carve::plugins
{

const char* WavetablePlugin::xmlTypeName = "carveWavetable";

WavetablePlugin::WavetablePlugin (te::PluginCreationInfo info) : te::Plugin (info)
{
    auto um = getUndoManager();
    const wt::Choices defaults;

    for (int o = 0; o < 2; ++o)
    {
        const auto i = (size_t) o;
        oscOnValue[o].referTo (state, wt::ids::oscOn (o), um, defaults.oscOn[i]);
        tableValue[o].referTo (state, wt::ids::oscTable (o), um, defaults.table[i]);
        voicesValue[o].referTo (state, wt::ids::oscVoices (o), um, defaults.voices[i]);
        warpValue[o].referTo (state, wt::ids::oscWarp (o), um, defaults.warp[i]);
        lfoShapeValue[o].referTo (state, wt::ids::lfoShape (o), um, defaults.lfoShape[i]);
        lfoSyncValue[o].referTo (state, wt::ids::lfoSync (o), um, defaults.lfoSync[i]);
        lfoRetriggerValue[o].referTo (state, wt::ids::lfoRetrigger (o), um, defaults.lfoRetrigger[i]);
    }

    subOnValue.referTo (state, wt::ids::subOn, um, defaults.subOn);
    subShapeValue.referTo (state, wt::ids::subShape, um, defaults.subShape);
    subOctaveValue.referTo (state, wt::ids::subOctave, um, defaults.subOctave);
    noiseOnValue.referTo (state, wt::ids::noiseOn, um, defaults.noiseOn);
    filterTypeValue.referTo (state, wt::ids::filterType, um, defaults.filterType);
    polyphonyValue.referTo (state, wt::ids::polyphony, um, defaults.polyphony);
    legatoValue.referTo (state, wt::ids::legato, um, defaults.legato);
    bendRangeValue.referTo (state, wt::ids::bendRange, um, defaults.bendRange);

    for (int i = 0; i < wt::numModSlots; ++i)
    {
        modSourceValue[i].referTo (state, wt::ids::modSource (i), um, defaults.modSource[(size_t) i]);
        modDestValue[i].referTo (state, wt::ids::modDest (i), um, defaults.modDest[(size_t) i]);
    }

    for (int p = 0; p < wt::numParams; ++p)
    {
        const auto& def = wt::getParamDef ((wt::Param) p);
        auto& value = *values.emplace_back (std::make_unique<juce::CachedValue<float>>());
        value.referTo (state, def.id, um, def.defaultValue);

        const auto unit = def.unit;
        auto* parameter = addParam (def.id, TRANS (def.name), wt::getParamRange ((wt::Param) p),
                                    [unit] (float v) { return wt::paramValueToText (unit, v); },
                                    [unit] (const juce::String& s) { return wt::paramValueFromText (unit, s); });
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
        const auto type = wt::ids::importedTable (o);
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
void WavetablePlugin::reloadTable (int osc)
{
    // Straight from the tree: the CachedValues may not have heard yet.
   #ifdef CARVE_RUST_WAVETABLE
    // Only carve-core builds the table; `tables` gets a view of its frames
    // for the editor, so no table is built or held twice.
    auto loaded = wt::rust::loadTable (state, osc);

    if (loaded.synth.get() != rustTables.get (osc).get())
    {
        rustTables.publish (osc, std::move (loaded.synth));
        tables.publish (osc, std::move (loaded.view));
    }
   #else
    auto table = wt::loadTable (state, osc);

    if (table != tables.get (osc))
        tables.publish (osc, std::move (table));
   #endif
}

void WavetablePlugin::selectFactoryTable (int osc, int index)
{
    wt::selectFactoryTable (state, osc, index, getUndoManager());
    reloadTable (osc);
}

juce::String WavetablePlugin::importTable (int osc, const juce::File& file)
{
    auto error = wt::importTable (state, osc, file, getUndoManager());
    reloadTable (osc);
    return error;
}

void WavetablePlugin::valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id)
{
    te::Plugin::valueTreePropertyChanged (v, id);

    if (v == state)
        for (int o = 0; o < 2; ++o)
            if (id == wt::ids::oscTable (o))
                reloadTable (o);
}

void WavetablePlugin::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child)
{
    te::Plugin::valueTreeChildAdded (parent, child);

    if (parent == state)
        for (int o = 0; o < 2; ++o)
            if (child.hasType (wt::ids::importedTable (o)))
                reloadTable (o);
}

void WavetablePlugin::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int index)
{
    te::Plugin::valueTreeChildRemoved (parent, child, index);

    if (parent == state)
        for (int o = 0; o < 2; ++o)
            if (child.hasType (wt::ids::importedTable (o)))
                reloadTable (o);
}

//==============================================================================
wt::Choices WavetablePlugin::readChoices() const
{
    // From the CachedValues, not the tree: this runs on the audio thread.
    wt::Choices c;

    for (int o = 0; o < 2; ++o)
    {
        const auto i = (size_t) o;
        c.oscOn[i] = oscOnValue[o].get();
        c.table[i] = tableValue[o].get();
        c.voices[i] = voicesValue[o].get();
        c.warp[i] = warpValue[o].get();
        c.lfoShape[i] = lfoShapeValue[o].get();
        c.lfoSync[i] = lfoSyncValue[o].get();
        c.lfoRetrigger[i] = lfoRetriggerValue[o].get();
    }

    c.subOn = subOnValue.get();
    c.subShape = subShapeValue.get();
    c.subOctave = subOctaveValue.get();
    c.noiseOn = noiseOnValue.get();
    c.filterType = filterTypeValue.get();
    c.polyphony = polyphonyValue.get();
    c.legato = legatoValue.get();
    c.bendRange = bendRangeValue.get();

    for (int i = 0; i < wt::numModSlots; ++i)
    {
        c.modSource[(size_t) i] = modSourceValue[i].get();
        c.modDest[(size_t) i] = modDestValue[i].get();
    }

    return c;
}

void WavetablePlugin::initialise (const te::PluginInitialisationInfo& info)
{
    kernel.prepare (info.sampleRate);
   #ifdef CARVE_RUST_WAVETABLE
    rustTables.pickUpNow();
   #else
    tables.pickUpNow();
   #endif
}

void WavetablePlugin::reset()
{
    kernel.reset (sampleRate);
}

void WavetablePlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    CARVE_REALTIME_SCOPE;

    if (fc.destBuffer == nullptr)
        return;

    SCOPED_REALTIME_CHECK
    const juce::ScopedNoDenormals noDenormals;

    auto& buffer = *fc.destBuffer;
    const int numChannels = buffer.getNumChannels();

    if (numChannels == 0)
        return;

   #ifdef CARVE_RUST_WAVETABLE
    const auto [tableA, tableB] = rustTables.pickUp();
   #else
    const auto [tableA, tableB] = tables.pickUp();
   #endif
    kernel.setTables (tableA, tableB);

    const auto choices = readChoices();
    double bpm = 120.0;

    if (choices.lfoSync[0] > 0 || choices.lfoSync[1] > 0)
    {
        tempoPosition.set (fc.editTime.getStart());
        bpm = juce::jmax (1.0, tempoPosition.getTempo());
    }

    wt::ParamValues paramValues;

    for (size_t p = 0; p < paramValues.size(); ++p)
        paramValues[p] = params[p]->getCurrentValue();

    kernel.setSettings (wt::makeSettings (paramValues, choices, bpm));

    if (fc.bufferForMidiMessages != nullptr && fc.bufferForMidiMessages->isAllNotesOff)
        kernel.allNotesOff();

    auto* left = buffer.getWritePointer (0, fc.bufferStartSample);
    auto* right = numChannels > 1 ? buffer.getWritePointer (1, fc.bufferStartSample) : nullptr;

    auto renderTo = [&] (int from, int to)
    {
        if (to > from)
            kernel.render (left + from, right != nullptr ? right + from : nullptr, to - from);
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

            kernel.handle (m);
        }
    }

    renderTo (pos, fc.bufferNumSamples);

    for (int ch = 2; ch < numChannels; ++ch)
        buffer.clear (ch, fc.bufferStartSample, fc.bufferNumSamples);
}

} // namespace carve::plugins

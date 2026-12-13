#include "WavetableKernel.h"

namespace carve::kernels::wt
{

namespace
{
    template <Unit unit>
    juce::String toText (float v)  { return paramValueToText (unit, v); }

    template <Unit unit>
    float fromText (const juce::String& s)  { return paramValueFromText (unit, s); }

    template <Unit unit>
    constexpr std::pair<juce::String (*) (float), float (*) (const juce::String&)> textFor()
    {
        return { &toText<unit>, &fromText<unit> };
    }

    std::pair<juce::String (*) (float), float (*) (const juce::String&)> textFunctions (Unit unit)
    {
        switch (unit)
        {
            case Unit::percent:    return textFor<Unit::percent>();
            case Unit::bipolar:    return textFor<Unit::bipolar>();
            case Unit::semitones:  return textFor<Unit::semitones>();
            case Unit::cents:      return textFor<Unit::cents>();
            case Unit::seconds:    return textFor<Unit::seconds>();
            case Unit::hz:         return textFor<Unit::hz>();
            case Unit::gain:       return textFor<Unit::gain>();
            case Unit::pan:        return textFor<Unit::pan>();
        }

        return textFor<Unit::percent>();
    }

    // The parameters as WavetableParams defines them: the same ids (the
    // PLUGIN element's properties and automation's names), ranges and skews.
    std::array<ParameterInfo, numParams> makeParameters()
    {
        std::array<ParameterInfo, numParams> table {};

        for (int p = 0; p < numParams; ++p)
        {
            const auto& def = getParamDef ((Param) p);
            const auto range = getParamRange ((Param) p);
            const auto [to, from] = textFunctions (def.unit);
            table[(size_t) p] = { def.id, def.id, def.name, range.start, range.end, range.interval, range.skew,
                                  def.defaultValue, to, from };
        }

        return table;
    }
}

const std::array<ParameterInfo, numParams> WavetableKernel::parameters = makeParameters();

const layout::EditorLayout WavetableKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "wavetable", .parameters = parameters, .items = {}
};

void WavetableKernel::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    engine.prepare (spec.sampleRate);
}

void WavetableKernel::process (const ProcessBlock& block) noexcept
{
    const juce::ScopedNoDenormals noDenormals;

    if (block.numChannels == 0)
        return;

    engine.setTables (shared.tables[0].pickUp(), shared.tables[1].pickUp());

    const Choices fallback;
    const auto* published = shared.choices.pickUp();
    const auto& choices = published != nullptr ? *published : fallback;

    // The tempo only for a synced LFO, as the plugin had it.
    const double bpm = choices.lfoSync[0] > 0 || choices.lfoSync[1] > 0 ? block.bpm : 120.0;

    ParamValues values;
    for (size_t p = 0; p < values.size(); ++p)
        values[p] = block.parameters[p];

    engine.setSettings (makeSettings (values, choices, bpm));

    if (block.allNotesOff)
        engine.allNotesOff();

    auto* left = block.channels[0];
    auto* right = block.numChannels > 1 ? block.channels[1] : nullptr;

    auto renderTo = [&] (int from, int to)
    {
        if (to > from)
            engine.render (left + from, right != nullptr ? right + from : nullptr, to - from);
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

        engine.handle (m);
    }

    renderTo (pos, block.numSamples);

    for (int ch = 2; ch < block.numChannels; ++ch)
        juce::FloatVectorOperations::clear (block.channels[ch], block.numSamples);

    shared.voiceCount.store (engine.getVoiceCount(), std::memory_order_relaxed);
    for (int o = 0; o < 2; ++o)
        shared.livePosition[(size_t) o].store (engine.getLivePosition (o), std::memory_order_relaxed);
}

} // namespace carve::kernels::wt

#pragma once

#include <juce_core/juce_core.h>

#include "playground/StandInParameter.h"
#include "plugins/InstrumentFx.h"

namespace carve::playground
{

// What the bus compressor's panel (app/InstrumentFxPanels.h, a template on
// its plugin type) reads of a plugin, with a phrase of drums in its history.
struct FakeCompressor
{
    static plugins::ParameterPtr param (const char* id, juce::NormalisableRange<float> range, float value,
                                        float defaultValue, const char* unit = "")
    {
        return standInParameter (id, range, value, defaultValue, unit);
    }

    FakeCompressor (bool on, float threshold, float ratio, float level)
        : compThreshold (param ("threshold", { -60.0f, 0.0f }, threshold, -18.0f, "dB")),
          compRatio (param ("ratio", { 1.0f, 20.0f }, ratio, 4.0f, ": 1")),
          compAttack (param ("attack", { 0.1f, 100.0f }, 10.0f, 10.0f, "ms")),
          compRelease (param ("release", { 10.0f, 1000.0f }, 120.0f, 120.0f, "ms")),
          compMakeup (param ("makeup", { 0.0f, 24.0f }, 3.0f, 0.0f, "dB")),
          compMix (param ("mix", { 0.0f, 1.0f }, 1.0f, 1.0f)),
          compressorOn (on)
    {
        // Hits every eighth of the history, decaying between.
        for (int i = 0; i < plugins::fx::LevelHistory::size; ++i)
        {
            const auto input = level - 0.25f * (float) (i % 64);
            const auto over = juce::jmax (0.0f, input - threshold);
            history.push (input, on ? over * (1.0f - 1.0f / ratio) : 0.0f);
        }
    }

    bool isCompressorOn() const     { return compressorOn; }
    void setCompressorOn (bool on)  { compressorOn = on; }
    float getGainReductionDb() const  { return compressorOn ? 6.5f : 0.0f; }
    const plugins::fx::LevelHistory& getCompressorHistory() const  { return history; }

    plugins::fx::BusCompressor::Settings getCompressorSettings() const
    {
        plugins::fx::BusCompressor::Settings s;
        s.thresholdDb = compThreshold->getCurrentValue();
        s.ratio = compRatio->getCurrentValue();
        s.attackMs = compAttack->getCurrentValue();
        s.releaseMs = compRelease->getCurrentValue();
        s.makeupDb = compMakeup->getCurrentValue();
        s.mix = compMix->getCurrentValue();
        return s;
    }

    plugins::ParameterPtr compThreshold, compRatio, compAttack, compRelease, compMakeup, compMix;
    bool compressorOn;
    plugins::fx::LevelHistory history;
};

} // namespace carve::playground

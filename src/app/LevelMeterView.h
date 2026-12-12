#pragma once

#include <functional>
#include <optional>
#include <utility>

#include <tracktion_engine/tracktion_engine.h>

namespace te = tracktion;

namespace carve::app
{

namespace meter
{
    constexpr float minDb = -60.0f;
    constexpr float maxDb = 6.0f;

    // dB per timer tick. At 30Hz this is a ~20dB/second fall-off, slow enough
    // to read a transient but fast enough to look live.
    constexpr float decayDb = 0.7f;

    inline float dbToProportion (float db)
    {
        return juce::jlimit (0.0f, 1.0f, (db - minDb) / (maxDb - minDb));
    }
} // namespace meter

// Where meters read when another engine than tracktion plays the song
// (carve-core's playback): the loudest sample (a gain) on each side of a
// generator's track (by its id), a bus ("group:" or "return:", then its id)
// or "master" since `reader` last asked; nothing for silence. Empty while
// tracktion plays: its LevelMeasurers have the levels.
using PeakSource = std::function<std::optional<std::pair<float, float>> (const juce::String& id, const void* reader)>;

//==============================================================================
// A stereo peak meter reading one LevelMeasurer: a pair of bars, upright in a
// mixer strip or lying down in the transport bar.
//
// Owns the LevelMeasurer::Client, which has to be registered with the measurer
// for levels to be measured at all (LevelMeasurer::processBuffer bails out when
// it has no clients). The measurer it watches is passed in on every tick rather
// than cached: a track's meter plugin is destroyed and rebuilt by EditSync when
// the generator's instrument changes, and the master's measurer lives in the
// playback context, which comes and goes with the transport.
class LevelMeterView : public juce::Component
{
public:
    enum class Orientation { vertical, horizontal };

    explicit LevelMeterView (Orientation o = Orientation::vertical) : orientation (o)
    {
        setInterceptsMouseClicks (false, false);
    }

    ~LevelMeterView() override  { attach (nullptr); }

    // The bar's colour in place of the usual green (transparent for that):
    // the master meter says, in its colour, that a reference is playing.
    void setTint (juce::Colour c)
    {
        if (c != tint)
        {
            tint = c;
            repaint();
        }
    }

    void update (te::LevelMeasurer* wanted)
    {
        attach (wanted);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto peak = measurer != nullptr ? client.getAndClearAudioLevel (channel).dB
                                                  : -100.0f;
            levelDb[channel] = std::max (peak, levelDb[channel] - meter::decayDb);
        }

        repaint();
    }

    // The same, from `source` (non-empty) in place of a measurer.
    void update (const PeakSource& source, const juce::String& id)
    {
        attach (nullptr);
        const auto peaks = source (id, this).value_or (std::pair { 0.0f, 0.0f });
        const float gains[numChannels] { peaks.first, peaks.second };

        for (int channel = 0; channel < numChannels; ++channel)
            levelDb[channel] = std::max (juce::Decibels::gainToDecibels (gains[channel], -100.0f),
                                         levelDb[channel] - meter::decayDb);

        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();

        g.setColour (juce::Colour (0xff1c1c20));
        g.fillRect (area);

        const bool upright = orientation == Orientation::vertical;
        const auto channelSpan = (upright ? area.getWidth() : area.getHeight()) / (float) numChannels;

        // The last few dB under 0 in amber, so the bar warns before it
        // clips rather than only once it has: below that the usual green (or
        // the tint), and past 0 the whole bar goes red as before.
        const auto warnProportion = meter::dbToProportion (warnDb);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto proportion = meter::dbToProportion (levelDb[channel]);
            const bool clipping = levelDb[channel] > 0.0f;
            const auto body = clipping ? juce::Colour (juce::Colours::orangered)
                                       : (tint.isTransparent() ? juce::Colour (0xff4fc27a) : tint);

            // The bar from its zero end: [0, low) in the body colour, [low,
            // proportion) in amber while it is in the warning range.
            const auto low = clipping ? proportion : juce::jmin (proportion, warnProportion);

            auto fill = [&] (float from, float to, juce::Colour colour)
            {
                if (to <= from)
                    return;

                g.setColour (colour);

                if (upright)
                {
                    const auto bar = area.withWidth (channelSpan)
                                         .translated (channelSpan * (float) channel, 0.0f)
                                         .reduced (1.0f, 0.0f);
                    g.fillRect (bar.withTop (bar.getBottom() - bar.getHeight() * to)
                                   .withBottom (bar.getBottom() - bar.getHeight() * from));
                }
                else
                {
                    const auto bar = area.withHeight (channelSpan)
                                         .translated (0.0f, channelSpan * (float) channel)
                                         .reduced (0.0f, 1.0f);
                    g.fillRect (bar.withLeft (bar.getX() + bar.getWidth() * from)
                                   .withRight (bar.getX() + bar.getWidth() * to));
                }
            };

            fill (0.0f, low, body);
            fill (low, proportion, juce::Colour (0xffe0a24f));
        }

        // 0dB mark
        g.setColour (juce::Colour (0xff707078));
        const auto zero = meter::dbToProportion (0.0f);

        if (upright)
            g.drawHorizontalLine ((int) (area.getBottom() - area.getHeight() * zero), area.getX(), area.getRight());
        else
            g.drawVerticalLine ((int) (area.getX() + area.getWidth() * zero), area.getY(), area.getBottom());
    }

private:
    // Where the amber starts: close enough to 0 dB that a mix sitting there
    // has little headroom left.
    static constexpr float warnDb = -6.0f;

    juce::Colour tint;
    static constexpr int numChannels = 2;

    void attach (te::LevelMeasurer* wanted)
    {
        if (wanted == measurer.get())
            return;

        if (auto* m = measurer.get())
            m->removeClient (client);

        measurer = wanted;

        if (wanted != nullptr)
            wanted->addClient (client);
    }

    Orientation orientation;

    // WeakReference: the measurer can be destroyed under us.
    juce::WeakReference<te::LevelMeasurer> measurer;
    te::LevelMeasurer::Client client;
    float levelDb[numChannels] { -100.0f, -100.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LevelMeterView)
};

} // namespace carve::app

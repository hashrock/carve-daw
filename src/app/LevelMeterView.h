#pragma once

#include <functional>
#include <optional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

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

// Where meters read: carve-core's playback, which gives the loudest sample
// (a gain) on each side of a generator's track (by its id), a bus ("group:"
// or "return:", then its id) or "master" since `reader` last asked; nothing
// for silence. Empty when nothing plays (no audio device): every meter
// falls silent.
using PeakSource = std::function<std::optional<std::pair<float, float>> (const juce::String& id, const void* reader)>;

//==============================================================================
// A stereo peak meter: a pair of bars, upright in a mixer strip or lying down
// in the transport bar. Its owner hands it the levels on every display tick
// (update), and it falls back by meter::decayDb a tick from its last peak.
class LevelMeterView : public juce::Component
{
public:
    enum class Orientation { vertical, horizontal };

    explicit LevelMeterView (Orientation o = Orientation::vertical) : orientation (o)
    {
        setInterceptsMouseClicks (false, false);
    }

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

    // The peaks `source` has for `id` since this meter last asked; with an
    // empty source, silence.
    void update (const PeakSource& source, const juce::String& id)
    {
        const auto peaks = source ? source (id, this).value_or (std::pair { 0.0f, 0.0f })
                                  : std::pair { 0.0f, 0.0f };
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

    Orientation orientation;
    float levelDb[numChannels] { -100.0f, -100.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LevelMeterView)
};

} // namespace carve::app

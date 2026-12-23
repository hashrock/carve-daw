#pragma once

#include <functional>
#include <optional>
#include <utility>

#include <juce_audio_basics/juce_audio_basics.h>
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
    // What a meter is at before it has heard anything.
    constexpr float silentDb = -100.0f;

    // Where the amber starts: close enough to 0 dB that a mix sitting there
    // has little headroom left.
    constexpr float warnDb = -6.0f;

    // The level after one more tick, given the peak since the last: up at
    // once, down by decayDb.
    inline float fall (float db, float gain)
    {
        return std::max (juce::Decibels::gainToDecibels (gain, silentDb), db - decayDb);
    }

    // What a level looks like on a bar `length` long, to the half pixel of a
    // Retina screen: two levels with the same look need no repaint between
    // them.
    inline std::pair<int, bool> lookOf (float db, int length)
    {
        return { juce::roundToInt (dbToProportion (db) * (float) length * 2.0f), db > 0.0f };
    }

    // The parts of a bar at `db`, from its zero end, as proportions of its
    // length. The last few dB under 0 are amber, so the bar warns before it
    // clips rather than only once it has: below that the usual green (or the
    // tint), and past 0 the whole bar goes red.
    template <typename Fill>
    void forEachPart (float db, juce::Colour tint, Fill&& fill)
    {
        const auto proportion = dbToProportion (db);
        const bool clipping = db > 0.0f;
        const auto low = clipping ? proportion : juce::jmin (proportion, dbToProportion (warnDb));

        if (low > 0.0f)
            fill (0.0f, low, clipping ? juce::Colour (juce::Colours::orangered)
                                      : (tint.isTransparent() ? juce::Colour (0xff4fc27a) : tint));

        if (proportion > low)
            fill (low, proportion, juce::Colour (0xffe0a24f));
    }

    inline void paintUpright (juce::Graphics& g, juce::Rectangle<float> bar, float db, juce::Colour tint)
    {
        forEachPart (db, tint, [&] (float from, float to, juce::Colour colour)
        {
            g.setColour (colour);
            g.fillRect (bar.withTop (bar.getBottom() - bar.getHeight() * to)
                           .withBottom (bar.getBottom() - bar.getHeight() * from));
        });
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

        const auto length = orientation == Orientation::vertical ? getHeight() : getWidth();
        bool looksDifferent = false;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto before = meter::lookOf (levelDb[channel], length);
            levelDb[channel] = meter::fall (levelDb[channel], gains[channel]);
            looksDifferent = looksDifferent || meter::lookOf (levelDb[channel], length) != before;
        }

        // On the Mac every separate repaint in a window is joined into one
        // rectangle round them all, so a silent meter asking for its own few
        // pixels thirty times a second made everything between it and the
        // next one paint too.
        if (looksDifferent)
            repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();

        g.setColour (juce::Colour (0xff1c1c20));
        g.fillRect (area);

        const bool upright = orientation == Orientation::vertical;
        const auto channelSpan = (upright ? area.getWidth() : area.getHeight()) / (float) numChannels;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto offset = channelSpan * (float) channel;

            if (upright)
            {
                meter::paintUpright (g, area.withWidth (channelSpan).translated (offset, 0.0f).reduced (1.0f, 0.0f),
                                     levelDb[channel], tint);
                continue;
            }

            const auto bar = area.withHeight (channelSpan).translated (0.0f, offset).reduced (0.0f, 1.0f);
            meter::forEachPart (levelDb[channel], tint, [&] (float from, float to, juce::Colour colour)
            {
                g.setColour (colour);
                g.fillRect (bar.withLeft (bar.getX() + bar.getWidth() * from)
                               .withRight (bar.getX() + bar.getWidth() * to));
            });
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
    juce::Colour tint;
    static constexpr int numChannels = 2;

    Orientation orientation;
    float levelDb[numChannels] { meter::silentDb, meter::silentDb };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LevelMeterView)
};

} // namespace carve::app

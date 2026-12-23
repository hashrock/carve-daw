#pragma once

#include <algorithm>
#include <map>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "LevelMeterView.h"

namespace carve::app
{

// The thin meters down the right of the playlist's row names, against the
// clips, one component for all of them. Each is the louder side of its track, falling as the
// mixer's do.
//
// It is opaque and paints the name cells' ground under itself, so a meter
// moving repaints these few pixels and never the playlist behind them, which
// walks every clip to paint anything. A meter that would look the same is
// not repainted at all: a stopped song costs nothing.
class RowMeters : public juce::Component
{
public:
    static constexpr int width = 6;

    // A row as the playlist lays it out, in this component's coordinates.
    struct Row
    {
        juce::String generatorId;
        int top = 0;
        int cellHeight = 0;    // the name's cell, its top line included
        int laneHeight = 0;    // the open automation lane under it
        juce::Colour cell;
        bool hasMeter = true;  // false: it makes no sound

        bool operator== (const Row&) const = default;
    };

    RowMeters()
    {
        setInterceptsMouseClicks (false, false);
        setOpaque (true);
    }

    void setRows (std::vector<Row> newRows, juce::Colour newGround)
    {
        if (newRows == rows && newGround == ground)
            return;

        rows = std::move (newRows);
        ground = newGround;

        std::erase_if (levels, [this] (const auto& entry)
        {
            return std::none_of (rows.begin(), rows.end(), [&] (const Row& row) { return row.generatorId == entry.first; });
        });

        repaint();
    }

    // Once a display tick. Every row is read, scrolled out of sight or not,
    // so a peak from back then never shows when it comes into view.
    void update (const PeakSource& source)
    {
        juce::Rectangle<int> changed;

        for (const auto& row : rows)
        {
            if (! row.hasMeter)
                continue;

            const auto peaks = source ? source (row.generatorId, this).value_or (std::pair { 0.0f, 0.0f })
                                      : std::pair { 0.0f, 0.0f };
            auto& db = levels.try_emplace (row.generatorId, meter::silentDb).first->second;
            const auto bar = barOf (row);
            const auto before = meter::lookOf (db, bar.getHeight());
            db = meter::fall (db, juce::jmax (peaks.first, peaks.second));

            if (meter::lookOf (db, bar.getHeight()) != before)
                changed = changed.isEmpty() ? bar : changed.getUnion (bar);
        }

        // One rectangle for them all, a few pixels wide: a rectangle a row
        // made the window's clip a dozen pieces, and everything drawn in it,
        // the playlist behind the playhead included, was cut by each of them.
        // Thirty tracks playing took half as much processor again.
        if (! changed.isEmpty())
            repaint (changed);
    }

    float getLevelDb (const juce::String& generatorId) const
    {
        const auto found = levels.find (generatorId);
        return found != levels.end() ? found->second : meter::silentDb;
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (ground);
        const auto clip = g.getClipBounds();

        for (const auto& row : rows)
        {
            if (row.top > clip.getBottom() || row.top + row.cellHeight + row.laneHeight < clip.getY())
                continue;

            g.setColour (juce::Colour (0xff3a3a40));
            g.fillRect (0, row.top, getWidth(), 1);
            g.setColour (row.cell);
            g.fillRect (0, row.top + 1, getWidth() - cellGap, row.cellHeight - 1);

            if (row.laneHeight > 0)
            {
                g.setColour (juce::Colour (0xff26262c));
                g.fillRect (0, row.top + row.cellHeight + 1, getWidth() - cellGap, row.laneHeight - 1);
            }

            if (! row.hasMeter)
                continue;

            const auto bar = barOf (row);
            g.setColour (juce::Colour (0xff1c1c20));
            g.fillRect (bar);
            meter::paintUpright (g, bar.toFloat(), getLevelDb (row.generatorId), {});
        }
    }

private:
    static constexpr int cellGap = 2;   // between a name's cell and the clips

    juce::Rectangle<int> barOf (const Row& row) const
    {
        return { 0, row.top + 3, getWidth() - 1, row.cellHeight - 5 };
    }

    std::vector<Row> rows;
    juce::Colour ground;
    std::map<juce::String, float> levels;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RowMeters)
};

} // namespace carve::app

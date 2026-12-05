#pragma once

#include <cmath>
#include <functional>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "InstrumentGraphs.h"
#include "plugins/DuckerDsp.h"

namespace te = tracktion;

namespace carve::app
{

// The Ducker's picture: the level of what it sits on after one kick note, from
// the note (left) onwards -- down to the depth over the attack, held there,
// and back up over the release along the curve. It is drawn with the DSP's
// own function (ducker::gainAfterTrigger), so the shape is the sound.
//
// Three handles: the bottom of the dip (drag across for the attack, up or
// down for the depth), the end of the release (across: the release time, or
// with Sync on the nearest note value), and the middle of the release (up or
// down: the curve). The time axis is a square-root scale, so a 3 ms attack
// and a 600 ms release are both something a mouse can get hold of. Faint
// lines mark one and two beats after the note -- where the next kick lands in
// a four-to-the-floor -- so it is plain whether the level is back by then.
//
// While the song plays, a dot rides the curve at the time since the last
// kick note.
//
// Holds parameters rather than the plugin, so the playground can show it
// with stand-ins (src/playground/fakes); DuckerGraph::forPlugin in
// EffectGraphs.cpp fills the source in from the real one.
class DuckerGraph : public graphs::HandleGraph,
                    private juce::Timer
{
public:
    struct Source
    {
        te::AutomatableParameter::Ptr depth, attack, hold, release, sync, curve;

        // False once the plugin is gone: the graph stops touching it.
        std::function<bool()> isAlive = [] { return true; };

        // The length of a beat now, for a synced release and the beat marks.
        std::function<double()> secondsPerBeat = [] { return 0.5; };

        // The kick it follows, empty for none.
        std::function<juce::String()> triggerName = [] { return juce::String(); };

        // Since the last kick note while playing, negative otherwise.
        std::function<double()> secondsSinceTrigger = [] { return -1.0; };
    };

    explicit DuckerGraph (Source s) : source (std::move (s))
    {
        setTooltip (TRANS ("Drag the bottom of the dip for depth and attack, the end for the release, the middle for the curve"));
        startTimerHz (30);
    }

    static constexpr int preferredHeight = 150;

    plugins::ducker::Settings getSettings() const
    {
        plugins::ducker::Settings s;

        if (! alive())
            return s;

        s.depth = juce::jlimit (0.0, 1.0, (double) source.depth->getCurrentValue() * 0.01);
        s.attackMs = source.attack->getCurrentValue();
        s.holdMs = source.hold->getCurrentValue();
        s.releaseMs = source.release->getCurrentValue();
        s.sync = plugins::ducker::clampSync (juce::roundToInt (source.sync->getCurrentValue()));
        s.curve = source.curve->getCurrentValue();
        return s;
    }

protected:
    juce::Rectangle<float> getPlotArea() const override
    {
        return getLocalBounds().toFloat().reduced (6.0f, 4.0f).withTrimmedBottom (14.0f);
    }

    void paintPlot (juce::Graphics& g, juce::Rectangle<float> plot) override
    {
        const auto s = getSettings();
        const auto beat = beatSeconds();

        // Labels at the right-hand and bottom ends, away from the dip, which
        // is at the left and (once the level is back) along the top.
        for (auto level : { 0.25, 0.5, 0.75 })
            graphs::drawGuide (g, { plot.getRight() - 40.0f, yFor (level), plot.getX(), yFor (level) },
                               level == 0.5 ? "-6 dB" : juce::String());

        for (int b = 1; b <= 4 && b * beat < span(); ++b)
            graphs::drawGuide (g, { xFor (b * beat), plot.getBottom() - 15.0f, xFor (b * beat), plot.getY() },
                               b == 1 ? TRANS ("1 beat") : juce::String (b));

        const bool passing = s.depth <= 0.0 || source.triggerName().isEmpty();
        const auto colour = juce::Colour (graphs::colours::accent).withAlpha (passing ? 0.45f : 1.0f);

        juce::Path curve, reduction;
        reduction.startNewSubPath (plot.getX(), yFor (1.0));

        for (float x = plot.getX(); x <= plot.getRight() + 0.5f; x += 1.0f)
        {
            const auto gain = plugins::ducker::gainAfterTrigger (s, secondsFor (x), beat);
            const auto y = yFor (gain);

            if (x <= plot.getX()) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
            reduction.lineTo (x, y);
        }

        reduction.lineTo (plot.getRight(), yFor (1.0));
        reduction.closeSubPath();

        g.setColour (colour.withMultipliedAlpha (0.22f));
        g.fillPath (reduction);
        g.setColour (colour);
        g.strokePath (curve, juce::PathStrokeType (2.0f));

        // The kick itself, at the left edge.
        g.setColour (juce::Colour (graphs::colours::rose).withAlpha (0.8f));
        g.drawVerticalLine ((int) plot.getX() + 1, plot.getY(), plot.getBottom());

        if (const auto age = source.secondsSinceTrigger(); alive() && age >= 0.0 && age < span())
        {
            const auto point = juce::Point<float> (xFor (age), yFor (plugins::ducker::gainAfterTrigger (s, age, beat)));
            g.setColour (juce::Colour (graphs::colours::text));
            g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (point));
        }
    }

    void paintOverlay (juce::Graphics& g, juce::Rectangle<float> plot) override
    {
        g.setFont (uiFont (fonts::small));
        g.setColour (juce::Colour (graphs::colours::faint));

        for (double ms : { 10.0, 100.0, 500.0, 1000.0 })
            if (ms * 0.001 < span())
                g.drawText (ms < 1000.0 ? juce::String ((int) ms) + " ms" : "1 s",
                            juce::Rectangle<float> (50.0f, 12.0f).withCentre ({ xFor (ms * 0.001), plot.getBottom() + 8.0f }),
                            juce::Justification::centred);

        // The picker above says which kick; only its absence needs saying
        // here, where the curve is drawn faint because it is not being heard.
        if (source.triggerName().isEmpty())
        {
            const auto text = TRANS ("No Kick Designer chosen: the sound passes through");
            const auto font = juce::Font (uiFont (fonts::small));
            const auto width = juce::jmin (plot.getWidth() - 16.0f, (float) juce::GlyphArrangement::getStringWidthInt (font, text) + 12.0f);
            const auto box = juce::Rectangle<float> (width, 18.0f).withCentre (plot.getCentre().translated (0.0f, plot.getHeight() * 0.15f));

            g.setColour (juce::Colour (graphs::colours::background).withAlpha (0.9f));
            g.fillRoundedRectangle (box, 3.0f);
            g.setColour (juce::Colour (graphs::colours::dimText));
            g.setFont (font);
            g.drawFittedText (text, box.toNearestInt(), juce::Justification::centred, 1, 0.8f);
        }
    }

    std::vector<Handle> getHandles() override
    {
        if (! alive())
            return {};

        const auto s = getSettings();
        const auto beat = beatSeconds();
        const auto attack = s.attackMs * 0.001, hold = s.holdMs * 0.001;
        const auto release = plugins::ducker::releaseSeconds (s, beat);
        const auto middle = attack + hold + release * 0.5;

        const auto releaseText = s.sync > 0 ? juce::String (plugins::ducker::releaseDivisions[s.sync].name)
                                            : milliseconds (s.releaseMs);

        return { { { xFor (attack), yFor (1.0 - s.depth) }, juce::Colour (graphs::colours::accent),
                   TRANS ("Depth / attack"), juce::String (juce::roundToInt (s.depth * 100.0)) + "%  " + milliseconds (s.attackMs) },
                 { { xFor (attack + hold + release), yFor (1.0) }, juce::Colour (graphs::colours::teal),
                   TRANS ("Release time"), releaseText },
                 { { xFor (middle), yFor (plugins::ducker::gainAfterTrigger (s, middle, beat)) },
                   juce::Colour (graphs::colours::violet), TRANS ("Release curve"), juce::String (s.curve, 2) } };
    }

    void beginDrag (int handle) override
    {
        if (! alive())
            return;

        for (auto& p : parametersFor (handle))
            p->parameterChangeGestureBegin();
    }

    void dragHandle (int handle, juce::Point<float> position, juce::Point<float>) override
    {
        if (! alive())
            return;

        const auto s = getSettings();
        const auto t = secondsFor (position.x);

        if (handle == 0)
        {
            set (*source.attack, (float) (t * 1000.0));
            set (*source.depth, (float) std::round ((1.0 - levelFor (position.y)) * 100.0));
        }
        else if (handle == 1)
        {
            const auto release = t - (s.attackMs + s.holdMs) * 0.001;

            if (s.sync > 0)
            {
                // The note value nearest the drag, on the same square-root
                // scale the axis uses so the steps feel even.
                int best = 1;
                double bestDistance = 1.0e9;

                for (int i = 1; i < plugins::ducker::numReleaseDivisions; ++i)
                {
                    const auto length = plugins::ducker::releaseDivisions[i].beats * beatSeconds();
                    const auto distance = std::abs (std::sqrt (juce::jmax (0.0, release)) - std::sqrt (length));

                    if (distance < bestDistance)
                    {
                        bestDistance = distance;
                        best = i;
                    }
                }

                set (*source.sync, (float) best);
            }
            else
            {
                set (*source.release, (float) std::round (release * 1000.0));
            }
        }
        else
        {
            // The handle sits at the middle of the release, where the level
            // has come back recovery(0.5) = 0.5^(4^curve) of the way. Up
            // brings it back sooner, which is a lower curve.
            const auto bottom = 1.0 - s.depth;
            const auto wanted = s.depth > 0.0 ? juce::jlimit (0.01, 0.99, (levelFor (position.y) - bottom) / s.depth) : 0.5;
            const auto curve = std::log (std::log (wanted) / std::log (0.5)) / std::log (4.0);
            set (*source.curve, (float) (std::round (juce::jlimit (-1.0, 1.0, curve) * 100.0) / 100.0));
        }
    }

    void endDrag (int handle) override
    {
        if (! alive())
            return;

        for (auto& p : parametersFor (handle))
            p->parameterChangeGestureEnd();
    }

    void resetHandle (int handle) override
    {
        if (! alive())
            return;

        for (auto& p : parametersFor (handle))
            if (const auto d = p->getDefaultValue())
            {
                p->parameterChangeGestureBegin();
                p->setParameter (*d, juce::sendNotification);
                p->parameterChangeGestureEnd();
            }
    }

private:
    void timerCallback() override
    {
        if (! alive())
        {
            setEnabled (false);
            stopTimer();
        }

        repaint();
    }

    bool alive() const  { return source.depth != nullptr && source.isAlive(); }

    double beatSeconds() const
    {
        const auto b = source.secondsPerBeat();
        return b > 0.0 ? b : 0.5;
    }

    // What the plot covers: 1.2 seconds, or the whole shape if it is longer
    // (a synced half-note release at a slow tempo).
    double span() const
    {
        const auto s = getSettings();
        const auto total = (s.attackMs + s.holdMs) * 0.001 + plugins::ducker::releaseSeconds (s, beatSeconds());
        return juce::jmax (1.2, total * 1.1);
    }

    float xFor (double seconds) const
    {
        const auto plot = getPlotArea();
        const auto proportion = std::sqrt (juce::jlimit (0.0, 1.0, seconds / span()));
        return plot.getX() + (float) proportion * plot.getWidth();
    }

    double secondsFor (float x) const
    {
        const auto plot = getPlotArea();
        const auto proportion = juce::jlimit (0.0, 1.0, (double) ((x - plot.getX()) / plot.getWidth()));
        return proportion * proportion * span();
    }

    float yFor (double level) const
    {
        const auto plot = getPlotArea().reduced (0.0f, 6.0f);
        return juce::jmap ((float) juce::jlimit (0.0, 1.0, level), plot.getBottom(), plot.getY());
    }

    double levelFor (float y) const
    {
        const auto plot = getPlotArea().reduced (0.0f, 6.0f);
        return juce::jlimit (0.0, 1.0, (double) juce::jmap (y, plot.getBottom(), plot.getY(), 0.0f, 1.0f));
    }

    std::vector<te::AutomatableParameter::Ptr> parametersFor (int handle) const
    {
        if (handle == 0) return { source.attack, source.depth };
        if (handle == 1) return { source.release, source.sync };
        return { source.curve };
    }

    static void set (te::AutomatableParameter& p, float value)
    {
        const auto range = p.getValueRange();
        p.setParameter (juce::jlimit (range.getStart(), range.getEnd(), value), juce::sendNotification);
    }

    static juce::String milliseconds (double ms)
    {
        return juce::String (ms, ms < 10.0 ? 1 : 0) + " ms";
    }

    Source source;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DuckerGraph)
};

} // namespace carve::app

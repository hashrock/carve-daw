#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "Palette.h"
#include "TouchMetrics.h"

namespace carve::app
{

// What the app is busy with, in the corner of the playlist: a line for each
// piece of work still going (notes being synthesised, a MIDI file being
// built, samples being read), with how far it has got. It is there only while
// something is, and takes no clicks, so it never stands between the user and
// the song -- the work it reports on does not stop them either.
//
// It asks rather than being told: each source is polled a few times a
// second and says what it is doing now, or nothing. Work that comes and goes
// faster than showAfterMs (a note re-synthesised after an edit) is never
// shown, so editing does not make it flicker.
class ActivityIndicator : public juce::Component,
                          private juce::Timer
{
public:
    struct Activity
    {
        juce::String text;
        float progress = -1.0f;   // 0..1, or below 0 when there is no telling
    };

    using Source = std::function<std::optional<Activity>()>;

    // A name to go into a line, cut short: a long song name would push the
    // words that say what is happening to it off the end, and in Japanese
    // those come after it.
    static juce::String shortName (const juce::String& name, int maxChars = 24)
    {
        if (name.length() <= maxChars)
            return name;

        return name.substring (0, maxChars - 1).trimEnd() + juce::String::charToString (0x2026);
    }

    static constexpr double showAfterMs = 500.0;

    ActivityIndicator()
    {
        setInterceptsMouseClicks (false, false);
        startTimerHz (10);
    }

    // `showAfter`: how long the source has to stay busy before its line
    // appears (the playground shows its at once).
    void addSource (Source source, double showAfter = showAfterMs)
    {
        sources.push_back ({ std::move (source), {}, 0.0, showAfter });
    }

    // For work that holds the message thread, during which nothing can be
    // drawn (opening a song, reading a voicebank): says `text` first, and
    // only runs `workToRun` once that has had the chance to reach the screen.
    void runAfterShowing (const juce::String& text, std::function<void()> workToRun)
    {
        blocking = text;
        update();

        // A frame or two: the repaint asked for above is drawn by the
        // system's next pass, not by the call.
        juce::Timer::callAfterDelay (50, [safe = juce::Component::SafePointer (this), work = std::move (workToRun)]
        {
            work();

            // Not straight away: what the work set going may hold the thread
            // again on the next turn of the loop (a voicebank is read by the
            // sync that a change to the song posts), and the line should
            // stay up through that too. A timer's message comes after it.
            juce::Timer::callAfterDelay (1, [safe]
            {
                if (safe != nullptr)
                {
                    safe->blocking.clear();
                    safe->update();
                }
            });
        });
    }

    // Where to sit: the bottom right of `area`, `rightInset` in from its edge
    // (clear of a button that is already there).
    void setArea (juce::Rectangle<int> area, int rightInset)
    {
        parentArea = area;
        parentRightInset = rightInset;
        layOut();
    }

    void paint (juce::Graphics& g) override
    {
        const auto box = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (juce::Colour (0xf02a2a30));
        g.fillRoundedRectangle (box, 6.0f);
        g.setColour (juce::Colour (palette::buttonEdge));
        g.drawRoundedRectangle (box, 6.0f, 1.0f);

        auto area = getLocalBounds().reduced (padding, padding / 2);

        for (const auto& activity : shown)
        {
            auto row = area.removeFromTop (rowHeight);
            const bool hasBar = activity.progress >= 0.0f;
            // Without a bar the text has the row to itself, centred in it.
            const auto barArea = hasBar ? row.removeFromBottom (barHeight + 3).withTrimmedBottom (3).toFloat()
                                        : juce::Rectangle<float>();

            g.setColour (juce::Colour (palette::buttonText));
            g.setFont (uiFont (fonts::small));
            g.drawFittedText (activity.text, row, juce::Justification::centredLeft, 1, 1.0f);

            if (hasBar)
            {
                g.setColour (juce::Colour (palette::buttonEdge));
                g.fillRoundedRectangle (barArea, barHeight / 2.0f);
                g.setColour (juce::Colour (palette::buttonText).withAlpha (0.8f));
                g.fillRoundedRectangle (barArea.withWidth (barArea.getWidth() * juce::jlimit (0.0f, 1.0f, activity.progress)),
                                        barHeight / 2.0f);
            }
        }
    }

    // What is on show now: for tests and the playground.
    const std::vector<Activity>& getShown() const  { return shown; }

    // Polls the sources now rather than at the next tick.
    void update()
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        std::vector<Activity> next;

        if (blocking.isNotEmpty())
            next.push_back ({ blocking, -1.0f });

        for (auto& source : sources)
        {
            source.current = source.poll ? source.poll() : std::nullopt;

            if (! source.current)
            {
                source.busySince = 0.0;
                continue;
            }

            if (source.busySince == 0.0)
                source.busySince = now;

            if (now - source.busySince >= source.showAfter)
                next.push_back (*source.current);
        }

        const bool changed = next.size() != shown.size()
                             || ! std::equal (next.begin(), next.end(), shown.begin(), [] (const auto& a, const auto& b)
                                              { return a.text == b.text && std::abs (a.progress - b.progress) < 0.001f; });

        if (! changed)
            return;

        const bool layoutChanged = next.size() != shown.size();
        shown = std::move (next);
        setVisible (! shown.empty());

        if (layoutChanged)
            layOut();

        repaint();
    }

private:
    static constexpr int padding = 12;
    static constexpr int barHeight = 3;
    static constexpr int rowHeight = forTouch (26, 30);
    static constexpr int width = forTouch (260, 300);

    struct PolledSource
    {
        Source poll;
        std::optional<Activity> current;
        double busySince;   // 0: not busy
        double showAfter;
    };

    void timerCallback() override  { update(); }

    void layOut()
    {
        if (parentArea.isEmpty() || shown.empty())
            return;

        const auto w = juce::jmin (width, parentArea.getWidth() - 24);
        const auto h = (int) shown.size() * rowHeight + padding;
        setBounds (parentArea.getRight() - parentRightInset - 12 - w, parentArea.getBottom() - 12 - h, w, h);
    }

    std::vector<PolledSource> sources;
    std::vector<Activity> shown;
    juce::String blocking;
    juce::Rectangle<int> parentArea;
    int parentRightInset = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ActivityIndicator)
};

// How far through a run of work the app is when all it can see is how much
// is left: the most there has been since it was last zero is taken as the
// whole. So 54 notes sent to the singers and 12 of them left reads as 42 of 54.
struct RemainingWork
{
    // Returns done and total, or nothing when nothing is left.
    std::optional<std::pair<int, int>> update (int remaining)
    {
        if (remaining <= 0)
        {
            most = 0;
            return std::nullopt;
        }

        most = juce::jmax (most, remaining);
        return std::pair { most - remaining, most };
    }

    int most = 0;
};

} // namespace carve::app

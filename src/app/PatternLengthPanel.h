#pragma once

#include <cmath>
#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "TimelineView.h"
#include "TouchMetrics.h"

namespace carve::app
{

// A pattern's length by presses rather than by the ruler's handle, which on a
// phone is seldom on screen and has no room to be dragged into: a bar less or
// more, half or twice. In a call-out from the handle, or from the pattern's
// menu; it stays up, so one can be pressed again.
class PatternLengthPanel : public juce::Component
{
public:
    enum class Step { less, more, half, twice };

    // What a press makes of a length in bars. Always whole bars, at least one:
    // a length between two goes to the next one that way. Never past the
    // limit, though one that is there already (an import's) is not cut to it.
    static double stepped (double bars, Step step)
    {
        constexpr double hair = 1.0e-6;   // beats over beats-per-bar is seldom exact
        const auto wanted = step == Step::less ? std::ceil (bars - hair) - 1.0
                          : step == Step::more ? std::floor (bars + hair) + 1.0
                          : step == Step::half ? std::ceil (bars / 2.0 - hair)
                                               : std::ceil (bars * 2.0 - hair);
        return juce::jlimit (1.0, juce::jmax (maxEditableBars, std::ceil (bars - hair)), wanted);
    }

    // getBars: nothing (0) once there is no pattern to change.
    PatternLengthPanel (std::function<double()> getBarsNow, std::function<void (double)> setBarsTo)
        : getBars (std::move (getBarsNow)), setBars (std::move (setBarsTo))
    {
        length.setJustificationType (juce::Justification::centred);
        length.setFont (uiFont (fonts::title, juce::Font::bold));
        addAndMakeVisible (length);

        const std::pair<juce::TextButton*, Step> steps[] { { &lessButton, Step::less }, { &moreButton, Step::more },
                                                           { &halfButton, Step::half }, { &twiceButton, Step::twice } };
        for (const auto& [button, step] : steps)
        {
            button->onClick = [this, s = step]
            {
                if (const auto bars = getBars(); bars > 0.0)
                    setBars (stepped (bars, s));

                refresh();
            };
            addAndMakeVisible (*button);
        }

        setSize (240, 2 * touchTarget::minimum + gap);
        refresh();
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto top = area.removeFromTop (touchTarget::minimum);
        lessButton.setBounds (top.removeFromLeft (64));
        moreButton.setBounds (top.removeFromRight (64));
        length.setBounds (top);

        area.removeFromTop (gap);
        halfButton.setBounds (area.removeFromLeft ((area.getWidth() - gap) / 2));
        area.removeFromLeft (gap);
        twiceButton.setBounds (area);
    }

private:
    void refresh()
    {
        const auto bars = getBars();
        const auto text = std::abs (bars - std::round (bars)) < 1.0e-6 ? juce::String (juce::roundToInt (bars)) : juce::String (bars, 2);
        length.setText ((text == "1" ? TRANS ("<n> bar") : TRANS ("<n> bars")).replace ("<n>", text), juce::dontSendNotification);

        for (auto* b : { &lessButton, &halfButton })
            b->setEnabled (bars > 1.0);

        for (auto* b : { &moreButton, &twiceButton })
            b->setEnabled (bars > 0.0 && bars < maxEditableBars);
    }

    static constexpr int gap = 8;

    std::function<double()> getBars;
    std::function<void (double)> setBars;
    juce::Label length;
    juce::TextButton lessButton { "-1" }, moreButton { "+1" }, halfButton { TRANS ("Half") }, twiceButton { TRANS ("Double") };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PatternLengthPanel)
};

} // namespace carve::app

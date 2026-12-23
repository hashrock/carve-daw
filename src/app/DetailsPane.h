#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "IconButton.h"
#include "TouchUi.h"

namespace carve::app
{

// The pane at the playlist's right: the selected clip's settings, or the
// selected track's strip while no clip is, under a header with the button
// that puts it away. The header is the pane's rather than each panel's, so
// the button stays where it is as the selection changes.
class DetailsPane : public juce::Component
{
public:
    // Neither owned; both outlive this.
    DetailsPane (juce::Component& clipPanel, juce::Component& trackPanel);

    enum class Shows { clip, track };
    void show (Shows);

    std::function<void()> onPutAway;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int headerHeight = forTouch (26, 44);

private:
    juce::Component& clip;
    juce::Component& track;
    juce::Label title;
    IconButton putAwayButton { "", Icon::putAwayRight };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DetailsPane)
};

} // namespace carve::app

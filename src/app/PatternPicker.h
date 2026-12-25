#pragma once

#include <functional>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "IconButton.h"
#include "TouchUi.h"
#include "model/SongModel.h"

namespace carve::app
{

// The pattern picker: which of the generator's patterns is being edited, and
// the gestures that make more of them.
//
// Patterns are named things now rather than cells of a fixed A1..D9 grid, so
// the list is as long as the user has made it and every entry says what it is.
// What the grid was actually good for -- reaching another pattern, or a copy
// of this one, without stopping to think -- is kept by the two buttons: New
// and Clone both name their result themselves and select it on the spot, so
// neither ever opens a dialog.
class PatternPicker : public juce::Component
{
public:
    PatternPicker();

    std::function<void (const juce::String& patternId)> onPatternPicked;
    std::function<void()> onNewPattern;
    std::function<void()> onClonePattern;
    std::function<void (juce::Rectangle<int> screenArea)> onPatternMenu;   // screen coords

    // A finger's button on a touch screen; the toolbar is that tall there too.
    static constexpr int buttonSize = forTouch (26, touchTarget::button);
    static constexpr int preferredHeight = buttonSize;

    void setFromGenerator (const std::optional<model::Generator>& generator,
                           const juce::String& selectedPatternId);

    // It sits at the head of the piano roll's toolbar, at this width.
    static constexpr int preferredWidth = 190 + 4 + 3 * buttonSize;

    // A phone's: Clone is in the menu (GeneratorController::showPatternMenu),
    // for the list to have its room, and there is one gap between all things.
    void setCompact (bool shouldBeCompact);

    void resized() override;

private:
    int listGap = 4;
    juce::ComboBox patterns;
    IconButton newButton { "", Icon::plus }, cloneButton { "", Icon::clone },
               menuButton { "", Icon::menu };
    juce::StringArray patternIds;   // parallel to the combo's items

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PatternPicker)
};

} // namespace carve::app

#include "PatternPicker.h"

#include "KeyNames.h"
#include "PhoneLayout.h"

namespace carve::app
{

PatternPicker::PatternPicker()
{
    patterns.setTextWhenNothingSelected ("(no pattern)");
    patterns.onChange = [this]
    {
        const int index = patterns.getSelectedItemIndex();

        if (index >= 0 && index < patternIds.size() && onPatternPicked)
            onPatternPicked (patternIds[index]);
    };

    newButton.onClick   = [this] { if (onNewPattern) onNewPattern(); };
    cloneButton.onClick = [this] { if (onClonePattern) onClonePattern(); };

    newButton.setTooltip (TRANS ("New pattern"));
    cloneButton.setTooltip (keynames::forPlatform (TRANS ("Clone this pattern (<clonePattern>)")));
    menuButton.setTooltip (TRANS ("Rename, delete, copy, transpose, MIDI in/out"));

    menuButton.onClick = [this]
    {
        if (onPatternMenu)
            onPatternMenu (localAreaToGlobal (menuButton.getBounds()));
    };

    newButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    cloneButton.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    menuButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    for (auto* child : std::initializer_list<juce::Component*> { &patterns, &newButton, &cloneButton, &menuButton })
    {
        child->setWantsKeyboardFocus (false);
        addAndMakeVisible (child);
    }
}

void PatternPicker::setFromGenerator (const std::optional<model::Generator>& generator,
                       const juce::String& selectedPatternId)
{
    patternIds.clear();
    patterns.clear (juce::dontSendNotification);

    // An audio generator's clips are the files placed on it, a visual
    // sampler's the pictures: neither has patterns, so there is nothing
    // here to pick or to make.
    const bool hasPatterns = generator.has_value() && generator->playsPatterns();

    if (hasPatterns)
    {
        const auto list = generator->getPatterns();

        for (int i = 0; i < (int) list.size(); ++i)
        {
            const auto name = list[(size_t) i].getName();

            patternIds.add (list[(size_t) i].getId());
            patterns.addItem (name.isNotEmpty() ? name : "(unnamed)", i + 1);
        }

        if (const int index = patternIds.indexOf (selectedPatternId); index >= 0)
            patterns.setSelectedItemIndex (index, juce::dontSendNotification);
    }

    patterns.setEnabled (hasPatterns);
    newButton.setEnabled (hasPatterns);

    // Nothing selected means nothing to copy or to act on, which is the
    // state a song with no generators at all opens in.
    const bool hasSelection = hasPatterns && patterns.getSelectedItemIndex() >= 0;
    cloneButton.setEnabled (hasSelection);
    menuButton.setEnabled (hasSelection);
}

void PatternPicker::setCompact (bool shouldBeCompact)
{
    listGap = shouldBeCompact ? PhoneLayout::gap : 4;
    cloneButton.setVisible (! shouldBeCompact);
    resized();
}

void PatternPicker::resized()
{
    auto area = getLocalBounds();

    // The buttons keep their width and the list takes the rest, so Clone
    // never moves out from under the pointer.
    menuButton.setBounds (area.removeFromRight (buttonSize));

    if (cloneButton.isVisible())
        cloneButton.setBounds (area.removeFromRight (buttonSize));

    newButton.setBounds (area.removeFromRight (buttonSize));
    area.removeFromRight (listGap);
    patterns.setBounds (area);
}

} // namespace carve::app

#include "SoundButton.h"

#include <algorithm>

#include "Fonts.h"

namespace carve::app
{

SoundButton::SoundButton (const juce::String& nameOfButton, juce::String whenEmpty, const juce::String& tooltip)
    : juce::Button (nameOfButton), placeholder (std::move (whenEmpty))
{
    setTooltip (tooltip);
    setWantsKeyboardFocus (false);
}

void SoundButton::setSoundName (const juce::String& name)
{
    if (soundName != name)
    {
        soundName = name;
        repaint();
    }
}

juce::String SoundButton::nameFor (const juce::File& file, const std::vector<RecentMediaList::Item>& offered)
{
    if (file == juce::File())
        return {};

    const auto found = std::find_if (offered.begin(), offered.end(),
                                     [&file] (const auto& item) { return item.fromLibrary && item.file == file; });
    return found != offered.end() ? found->title : file.getFileNameWithoutExtension();
}

void SoundButton::showMenu (const std::vector<RecentMediaList::Item>& offered, const juce::File& current,
                            std::vector<Action> actions, std::function<void (const juce::File&)> onChosen)
{
    auto sounds = offered;
    const auto firstRecent = std::stable_partition (sounds.begin(), sounds.end(),
                                                    [] (const auto& item) { return item.fromLibrary; });
    const auto libraryCount = (size_t) std::distance (sounds.begin(), firstRecent);

    juce::PopupMenu menu;

    for (size_t i = 0; i < sounds.size(); ++i)
    {
        if (i == 0 && libraryCount > 0)
            menu.addSectionHeader (TRANS ("Sound Library"));

        if (i == libraryCount)
            menu.addSectionHeader (TRANS ("Recent"));

        menu.addItem ((int) i + 1, sounds[i].title, true, sounds[i].file == current);
    }

    if (! sounds.empty())
        menu.addSeparator();

    constexpr int firstAction = 10000;

    for (size_t i = 0; i < actions.size(); ++i)
        menu.addItem (firstAction + (int) i, actions[i].label);

    menu.showMenuAsync (menuOptions (juce::PopupMenu::Options().withTargetComponent (this)),
                        [safe = juce::Component::SafePointer (this), sounds, actions, onChosen] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        if (juce::isPositiveAndBelow (result - firstAction, (int) actions.size()))
            actions[(size_t) (result - firstAction)].run();
        else if (juce::isPositiveAndBelow (result - 1, (int) sounds.size()))
            onChosen (sounds[(size_t) (result - 1)].file);
    });
}

void SoundButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto area = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (juce::Colour (down ? 0xff34343c : highlighted ? 0xff303037 : 0xff2a2a31));
    g.fillRoundedRectangle (area, 6.0f);
    g.setColour (juce::Colour (highlighted ? 0xff5a5a66 : 0xff3a3a44));
    g.drawRoundedRectangle (area, 6.0f, 1.0f);

    auto inner = getLocalBounds().reduced (14, 0);
    auto caret = inner.removeFromRight (14).toFloat();
    juce::Path chevron;
    const auto c = caret.getCentre();
    chevron.startNewSubPath (c.x - 5.0f, c.y - 2.5f);
    chevron.lineTo (c.x, c.y + 2.5f);
    chevron.lineTo (c.x + 5.0f, c.y - 2.5f);
    g.setColour (juce::Colour (0xff9a9aa4));
    g.strokePath (chevron, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const bool none = soundName.isEmpty();
    g.setColour (none ? juce::Colour (0xff9a9aa4) : juce::Colour (0xfff0f0f4));
    g.setFont (uiFont (none ? fonts::title : 20.0f, none ? juce::Font::plain : juce::Font::bold));
    g.drawText (none ? placeholder : soundName, inner.withTrimmedRight (8),
                juce::Justification::centredLeft, true);
}

} // namespace carve::app

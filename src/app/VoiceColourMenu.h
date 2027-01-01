#pragma once

#include <functional>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

// The menu of a voicebank's voice colours (voice::Voicebank::getColours), from
// the sing bar for the notes selected and from the Inst tab for the part.
namespace carve::app::voiceColourMenu
{

// A colour's name as it is shown: the bank's own voice has none of its own.
inline juce::String describe (const juce::String& name)
{
    return name.isEmpty() ? TRANS ("Plain voice") : name;
}

// The name a colour is shown by, as the voicebank has it: its own voice, the
// first, for one it does not have, as it is then sung.
inline juce::String describeIn (const juce::StringArray& colours, const juce::String& name)
{
    return describe (colours.contains (name) ? name : colours[0]);
}

// Opens it under `button`. `chosen` is ticked; nothing is called once the
// button is gone.
inline void show (juce::Component& button, const juce::StringArray& colours, const std::optional<juce::String>& chosen,
                  juce::PopupMenu menu, std::function<void (const juce::String&)> onChosen)
{
    const auto ticked = chosen ? juce::jmax (0, colours.indexOf (*chosen)) : -1;

    for (int i = 0; i < colours.size(); ++i)
        menu.addItem (describe (colours[i]), true, i == ticked,
                      [safe = juce::Component::SafePointer (&button), onChosen, name = colours[i]]
                      {
                          if (safe != nullptr)
                              onChosen (name);
                      });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (button));
}

} // namespace carve::app::voiceColourMenu

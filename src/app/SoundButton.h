#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "RecentMediaList.h"

namespace carve::app
{

// What an instrument plays from -- a singer, an .sfz, an .sf2 -- by name,
// large, with a caret: the way to another one. The same button and the same
// menu in every such editor, full or empty, so a sound already downloaded is
// two clicks from any of them.
class SoundButton : public juce::Button
{
public:
    // A line under the sounds: a file chooser, the sound library's window.
    struct Action
    {
        juce::String label;
        std::function<void()> run;
    };

    // `whenEmpty` is shown, dimmed, while there is no sound.
    SoundButton (const juce::String& componentName, juce::String whenEmpty, const juce::String& tooltip);

    void setSoundName (const juce::String& name);

    // The sound library's under their own names, then the ones used lately,
    // `current` ticked, then the actions. Nothing is called once this button
    // is gone, so the callbacks may use the editor that holds it.
    void showMenu (const std::vector<RecentMediaList::Item>& offered, const juce::File& current,
                   std::vector<Action> actions, std::function<void (const juce::File&)> onChosen);

    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

    // What a file is called in the menu when it is the library's, where its
    // own name is only a file name; otherwise its name without the extension.
    static juce::String nameFor (const juce::File&, const std::vector<RecentMediaList::Item>& offered);

private:
    juce::String soundName, placeholder;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SoundButton)
};

} // namespace carve::app

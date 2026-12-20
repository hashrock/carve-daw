#pragma once

// The text box typed into over a note while its lyric is edited. A header of
// its own because two of the piano roll's .cpp files need the whole class:
// PianoRollSinging.cpp, which opens and drives it, and PianoRollComponent.cpp,
// whose destructor deletes the one a closing roll may still hold.

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "PianoRollComponent.h"

namespace carve::app
{

class PianoRollComponent::LyricEditor : public juce::TextEditor
{
public:
    std::function<void (int direction)> onTab;

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key.getKeyCode() == juce::KeyPress::tabKey)
        {
            if (onTab)
                onTab (key.getModifiers().isShiftDown() ? -1 : 1);

            return true;
        }

        return juce::TextEditor::keyPressed (key);
    }
};

} // namespace carve::app

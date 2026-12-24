#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Shortcuts.h"

namespace carve::app
{

// Settings > Editing: which key does what while dragging in the playlist and
// the piano roll, what a clip's edge resizes, and the keyboard shortcuts.
//
// Everything here writes straight through to Shortcuts.h, which keeps it and
// tells whoever shows a key. Nothing needs a restart.
//
// A shortcut is changed by clicking its key and pressing the new one. A key
// another command had in the same place is taken from it, and the line at the
// bottom says so: refusing would leave the user to find the other row first.
//
// On a touch screen the drag keys are not here: they are fixed there
// (SelectionModifiers.h), and the boxes would do nothing. The shortcuts are,
// for a keyboard connected to the iPad. Nothing can be typed without one, and
// the line at the bottom says that rather than asking whether there is one:
// a key that does arrive is always taken.
class EditingSettings : public juce::Component,
                        private shortcuts::Listener
{
public:
    EditingSettings();
    ~EditingSettings() override;

    static constexpr int preferredWidth = 560;
    static constexpr int preferredHeight = 620;

    // What clicking a row's key, and then pressing one, do.
    void startListening (shortcuts::Command);
    void assignKey (shortcuts::Command, const juce::KeyPress&);

    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;

private:
    class ListButton;
    class KeyButton;
    struct Row;

    void shortcutsChanged() override;
    void stopListening();
    void refresh();

    juce::Label dragHeading, keysHeading, notice;
    juce::Label dragLabels[3];
    juce::ComboBox dragBoxes[3];
    juce::ToggleButton edgeToggle;
    juce::TextButton restoreButton;

    juce::Component list;
    juce::Viewport viewport;
    std::vector<std::unique_ptr<Row>> rows;
    std::optional<shortcuts::Command> listening;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditingSettings)
};

} // namespace carve::app

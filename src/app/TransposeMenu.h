#pragma once

#include <functional>
#include <memory>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "PianoRollComponent.h"

namespace carve::app
{

// The Transpose submenu of the piano roll's "..." menu: an octave or a
// semitone either way, or a number typed in. It moves the selected notes, or
// the whole pattern with none selected, and its name says which. Notes that
// would leave the keyboard are not moved, nor are the others with them:
// `say` is told why.
class TransposeMenu
{
public:
    TransposeMenu (PianoRollComponent& pianoRoll, std::function<void (const juce::String&)> tell)
        : roll (pianoRoll), say (std::move (tell)) {}

    // The items act by themselves: whoever shows `menu` has no result of
    // theirs to handle. Their ids are firstItemId and up.
    void addTo (juce::PopupMenu& menu);

    static constexpr int firstItemId = 20;

    // Moves the notes, or says why not.
    void transpose (int semitones);

    // Opens the box below. The number goes to the pattern it was asked for:
    // one that was swapped for another meanwhile is left alone.
    void askForSemitones();
    juce::AlertWindow* getOpenWindow() const  { return window.get(); }

    // The box that asks for the number; it answers 1 to go ahead.
    static std::unique_ptr<juce::AlertWindow> createWindow (const PianoRollComponent::TransposeTarget&);

    // The number typed in it, or nothing where it is none, or out of range.
    static std::optional<int> readSemitones (const juce::String& typed);

    static constexpr int maxSemitones = 48;   // as a clip's

private:
    PianoRollComponent& roll;
    std::function<void (const juce::String&)> say;
    std::unique_ptr<juce::AlertWindow> window;

    JUCE_DECLARE_WEAK_REFERENCEABLE (TransposeMenu)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransposeMenu)
};

} // namespace carve::app

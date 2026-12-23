#include "TransposeMenu.h"

#include <cstdlib>
#include <optional>
#include <utility>

#include "Localisation.h"
#include "TouchMetrics.h"

namespace carve::app
{

namespace
{
// "Transpose (selected notes: 3)": what it would move, said before it does.
juce::String titleFor (const PianoRollComponent::TransposeTarget& target)
{
    if (target.numNotes == 0)
        return TRANS ("Transpose");

    return (target.isSelection ? TRANS ("Transpose (selected notes: <count>)") : TRANS ("Transpose (all notes: <count>)"))
               .replace ("<count>", juce::String (target.numNotes));
}
} // namespace

void TransposeMenu::addTo (juce::PopupMenu& menu)
{
    const auto target = roll.getTransposeTarget();
    juce::PopupMenu sub;
    int id = firstItemId;

    const auto add = [&] (const juce::String& text, std::function<void (TransposeMenu&)> action)
    {
        juce::PopupMenu::Item item (text);
        item.itemID = id++;
        item.action = [self = juce::WeakReference<TransposeMenu> (this), action = std::move (action)]
        {
            if (self != nullptr)
                action (*self);
        };
        sub.addItem (std::move (item));
    };

    add (TRANS ("An octave higher"), [] (TransposeMenu& m) { m.transpose (12); });
    add (TRANS ("An octave lower"), [] (TransposeMenu& m) { m.transpose (-12); });
    add (TRANS ("A semitone higher"), [] (TransposeMenu& m) { m.transpose (1); });
    add (TRANS ("A semitone lower"), [] (TransposeMenu& m) { m.transpose (-1); });
    add (TRANS ("Transpose..."), [] (TransposeMenu& m) { m.askForSemitones(); });

    menu.addSubMenu (titleFor (target), sub, target.numNotes > 0);
}

void TransposeMenu::transpose (int semitones)
{
    const auto target = roll.getTransposeTarget();

    if (target.numNotes == 0 || roll.transpose (semitones))
        return;

    const bool up = semitones > 0;
    const auto edge = up ? target.highestPitch : target.lowestPitch;
    const auto room = up ? model::Note::highestMidiNote - edge : edge - model::Note::lowestMidiNote;

    // Named as the roll's own keyboard names it, where middle C is C4.
    say ((up ? TRANS ("Not transposed: the highest note is <note>, so it can go up <count> semitones at most")
             : TRANS ("Not transposed: the lowest note is <note>, so it can go down <count> semitones at most"))
             .replace ("<note>", juce::MidiMessage::getMidiNoteName (edge, true, true, 4))
             .replace ("<count>", juce::String (room)));
}

std::optional<int> TransposeMenu::readSemitones (const juce::String& typed)
{
    const auto text = typed.trim();
    const auto digits = text.startsWithChar ('+') || text.startsWithChar ('-') ? text.substring (1) : text;

    if (digits.isEmpty() || digits.length() > 3 || ! digits.containsOnly ("0123456789"))
        return std::nullopt;

    const auto semitones = text.startsWithChar ('-') ? -digits.getIntValue() : digits.getIntValue();
    return std::abs (semitones) <= maxSemitones ? std::optional (semitones) : std::nullopt;
}

std::unique_ptr<juce::AlertWindow> TransposeMenu::createWindow (const PianoRollComponent::TransposeTarget& target)
{
    auto box = std::make_unique<juce::AlertWindow> (titleFor (target), juce::String(), juce::MessageBoxIconType::NoIcon);
    box->addTextEditor ("semitones", "0", TRANS ("Semitones, -48 to +48 (12 is an octave)"));
    box->addButton (TRANS ("Transpose"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    box->addButton (TRANS ("Cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    keepAboveOtherWindows (*box);

    // Nothing to press while what is typed is no number it can use.
    auto* editor = box->getTextEditor ("semitones");
    editor->setInputRestrictions (3, "+-0123456789");
    editor->onTextChange = [editor, go = box->getButton (0)] { go->setEnabled (readSemitones (editor->getText()).has_value()); };
    return box;
}

void TransposeMenu::askForSemitones()
{
    const auto asked = roll.getTransposeTarget();
    window = createWindow (asked);

    window->enterModalState (true, juce::ModalCallbackFunction::create (
        [self = juce::WeakReference<TransposeMenu> (this), pattern = asked.inPattern] (int result)
    {
        if (self == nullptr)
            return;

        const auto semitones = result == 1 ? readSemitones (self->window->getTextEditorContents ("semitones")) : std::nullopt;

        // Deferred: the window is what is running this callback.
        juce::MessageManager::callAsync ([self]
        {
            if (self != nullptr)
                self->window.reset();
        });

        if (semitones && self->roll.getTransposeTarget().inPattern == pattern)
            self->transpose (*semitones);
    }));
}

} // namespace carve::app

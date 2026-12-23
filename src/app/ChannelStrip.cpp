#include "ChannelStrip.h"

namespace carve::app::mixerstrip
{

juce::String groupNameFor (const model::Song& song, const model::Generator& generator)
{
    if (const auto group = song.findGroup (generator.getGroupId()))
        return group->getName();

    return {};
}

void styleRemoveKey (juce::TextButton& button)
{
    FaderLookAndFeel::setKeyKind (button, FaderLookAndFeel::KeyKind::remove);
    button.setColour (juce::TextButton::textColourOffId, juce::Colour (0xff8a8a94));
}

static juce::String formatDb (float db)
{
    if (db <= -100.0f)
        return "-inf";
    return juce::String (db, 1);
}

void makeLevelTypeable (juce::Label& label, juce::Slider& fader, juce::UndoManager& undoManager)
{
    label.setEditable (true, true, false);
    label.setTooltip (TRANS ("Click to type a level in dB"));

    label.onEditorShow = [&label]
    {
        if (auto* editor = label.getCurrentTextEditor())
        {
            editor->setJustification (juce::Justification::centred);
            editor->setText (label.getText().upToFirstOccurrenceOf (" dB", false, false), false);
            editor->selectAll();
        }
    };

    label.onTextChange = [&label, &fader, &undoManager]
    {
        const auto text = label.getText().trim();
        const bool silent = text.startsWithIgnoreCase ("-inf");

        if (silent || text.containsAnyOf ("0123456789"))
        {
            const auto db = silent ? -100.0f : text.retainCharacters ("0123456789.,-+").replaceCharacter (',', '.').getFloatValue();
            undoManager.beginNewTransaction();
            fader.setValue (dbToFaderPosition (db), juce::sendNotificationSync);
        }

        // Whatever was typed, the readout says what the fader is at now.
        label.setText (formatDb (faderPositionToDb ((float) fader.getValue())) + " dB",
                       juce::dontSendNotification);
    };
}

void showLevel (juce::Label& label, float db)
{
    if (! label.isBeingEdited())
        label.setText (formatDb (db) + " dB", juce::dontSendNotification);
}

static void assignToGroup (const model::Song& song, juce::UndoManager& undoManager,
                           const juce::String& generatorId, const juce::String& groupId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator || generator->getGroupId() == groupId)
        return;

    undoManager.beginNewTransaction();
    generator->setGroupId (groupId, &undoManager);
}

void showGroupMenu (juce::Component& owner, model::Song song, juce::UndoManager& undoManager, const juce::String& generatorId,
                    juce::Rectangle<int> screenArea)
{
    const auto generator = song.findGenerator (generatorId);

    if (! generator)
        return;

    const auto groups = song.getGroups();
    const auto current = generator->getGroupId();

    enum { noneId = 1, newGroupId = 2, firstGroupId = 100 };

    juce::PopupMenu menu;
    menu.addItem (noneId, TRANS ("No group (straight to the master)"), true, current.isEmpty());
    menu.addSeparator();

    for (int i = 0; i < (int) groups.size(); ++i)
        menu.addItem (firstGroupId + i, groups[(size_t) i].getName(), true,
                      groups[(size_t) i].getId() == current);

    menu.addSeparator();
    menu.addItem (newGroupId, TRANS ("New Group..."));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                        [safe = juce::Component::SafePointer (&owner), song, &undoManager, generatorId, groups] (int result) mutable
    {
        if (safe == nullptr || result == 0)
            return;

        if (result == noneId)
        {
            assignToGroup (song, undoManager, generatorId, {});
            return;
        }

        if (result == newGroupId)
        {
            undoManager.beginNewTransaction();

            // Made and joined in one transaction: a group is what putting a
            // track in one produces, so undo has to take both back.
            auto group = song.addGroup ("Group " + juce::String ((int) song.getGroups().size() + 1),
                                        &undoManager);

            if (auto joining = song.findGenerator (generatorId))
                joining->setGroupId (group.getId(), &undoManager);

            return;
        }

        const auto index = (size_t) (result - firstGroupId);

        if (index < groups.size())
            assignToGroup (song, undoManager, generatorId, groups[index].getId());
    });
}

} // namespace carve::app::mixerstrip

#include "EditingSettings.h"

#include "AccentColour.h"
#include "Fonts.h"
#include "KeyNames.h"
#include "TextFit.h"
#include "TouchMetrics.h"

namespace carve::app
{

namespace
{
    const juce::Colour backgroundColour { 0xff232327 };
    const juce::Colour textColour { 0xffd8d8dc };
    const juce::Colour dimTextColour { 0xff9a9aa4 };

    // The desktop's are a pointer's; the touch build's have a finger's height.
    constexpr int headingHeight = 28;
    constexpr int rowHeight = forTouch (28, touchTarget::minimum);
    constexpr int toggleHeight = forTouch (26, touchTarget::minimum);
    constexpr int restoreHeight = forTouch (26, touchTarget::button);
    constexpr int keyWidth = 150;

    constexpr selection::Job jobs[] = { selection::Job::copy, selection::Job::ignoreGrid, selection::Job::selectTool };
    constexpr selection::Key keys[] = { selection::Key::command, selection::Key::alt, selection::Key::shift };

    const char* const jobNames[] = { NEEDS_TRANS ("Duplicate while dragging"),
                                     NEEDS_TRANS ("Ignore the grid while held"),
                                     NEEDS_TRANS ("Select tool while held") };

    juce::String keyLabel (selection::Key key)
    {
        switch (key)
        {
            case selection::Key::command: return keynames::platformIsMac ? juce::String::fromUTF8 ("\xe2\x8c\x98 Command") : juce::String ("Ctrl");
            case selection::Key::alt:     return keynames::platformIsMac ? juce::String::fromUTF8 ("\xe2\x8c\xa5 Option") : juce::String ("Alt");
            case selection::Key::shift:   return keynames::platformIsMac ? juce::String::fromUTF8 ("\xe2\x87\xa7 Shift") : juce::String ("Shift");
        }

        return {};
    }

    const char* scopeName (shortcuts::Scope scope)
    {
        switch (scope)
        {
            case shortcuts::Scope::app:       return NEEDS_TRANS ("Everywhere");
            case shortcuts::Scope::grids:     return NEEDS_TRANS ("Playlist and Piano Roll");
            case shortcuts::Scope::playlist:  return NEEDS_TRANS ("Playlist");
            case shortcuts::Scope::pianoRoll: return NEEDS_TRANS ("Piano Roll");
        }

        return "";
    }

    juce::String nameOf (shortcuts::Command command)  { return TRANS (shortcuts::definitionOf (command).name); }
}

// A button in the list, which a finger scrolls by dragging it, buttons and
// all: the one under the finger goes along, so it is still under it at the
// end, and JUCE would call that a click.
class EditingSettings::ListButton : public juce::TextButton
{
public:
    explicit ListButton (const juce::Viewport& listViewport) : viewport (listViewport) {}

    void mouseDown (const juce::MouseEvent& e) override
    {
        pressedAt = viewport.getViewPosition();
        juce::TextButton::mouseDown (e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (viewport.getViewPosition() != pressedAt)
            setState (buttonNormal);

        juce::TextButton::mouseUp (e);
    }

private:
    const juce::Viewport& viewport;
    juce::Point<int> pressedAt;
};

// The key itself. It takes the keyboard while it waits for the new one, so
// nothing else -- a menu, the window -- acts on what is pressed.
class EditingSettings::KeyButton : public ListButton
{
public:
    KeyButton (EditingSettings& ownerToUse, shortcuts::Command commandToEdit)
        : ListButton (ownerToUse.viewport), owner (ownerToUse), command (commandToEdit)
    {
        setWantsKeyboardFocus (true);
        setAccentColour (*this, buttonOnColourId, palette::strongAccent);
        setAccentColour (*this, textColourOnId, palette::onStrongAccent);
        onClick = [this]
        {
            if (owner.listening == command)
                owner.stopListening();
            else
                owner.startListening (command);
        };
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (owner.listening != command)
            return ListButton::keyPressed (key);

        if (key.getKeyCode() == juce::KeyPress::escapeKey)
            owner.stopListening();
        else
            owner.assignKey (command, key);

        return true;
    }

    void focusLost (FocusChangeType cause) override
    {
        ListButton::focusLost (cause);

        if (owner.listening == command)
            owner.stopListening();
    }

private:
    EditingSettings& owner;
    shortcuts::Command command;
};

struct EditingSettings::Row
{
    Row (EditingSettings& owner, const shortcuts::Definition& definition)
        : command (definition.command), scope (definition.scope), key (owner, definition.command), remove (owner.viewport)
    {
        name.setText (TRANS (definition.name), juce::dontSendNotification);
        name.setFont (uiFont (fonts::normal));
        name.setColour (juce::Label::textColourId, textColour);
        name.setMinimumHorizontalScale (textFit::minimumScale);
        key.setTitle (TRANS (definition.name));

        remove.setButtonText (juce::String::fromUTF8 ("\xc3\x97"));   // notrans
        remove.setTitle (TRANS ("Remove the key"));
        remove.setWantsKeyboardFocus (false);
        remove.onClick = [this]
        {
            shortcuts::clear (command);
        };
    }

    shortcuts::Command command;
    shortcuts::Scope scope;
    juce::Label name;
    KeyButton key;
    ListButton remove;
    std::unique_ptr<juce::Label> heading;   // on the first row of its scope
};

EditingSettings::EditingSettings()
{
    auto styleHeading = [this] (juce::Label& label, const juce::String& text)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (uiFont (fonts::normal, juce::Font::bold));
        label.setColour (juce::Label::textColourId, textColour);
        addAndMakeVisible (label);
    };

    styleHeading (dragHeading, TRANS ("Keys while dragging"));
    styleHeading (keysHeading, TRANS ("Keyboard shortcuts"));
    dragHeading.setVisible (! isTouchUi);

    for (size_t i = 0; i < std::size (jobs); ++i)
    {
        dragLabels[i].setText (TRANS (jobNames[i]), juce::dontSendNotification);
        dragLabels[i].setFont (uiFont (fonts::normal));
        dragLabels[i].setColour (juce::Label::textColourId, textColour);
        addAndMakeVisible (dragLabels[i]);

        for (size_t k = 0; k < std::size (keys); ++k)
            dragBoxes[i].addItem (keyLabel (keys[k]), (int) k + 1);

        dragBoxes[i].setTitle (TRANS (jobNames[i]));
        dragBoxes[i].onChange = [this, i]
        {
            // The key's old job takes the one this had, so the three always
            // stay three different keys.
            auto wanted = selection::assignment();
            wanted.give (jobs[i], keys[dragBoxes[i].getSelectedId() - 1]);
            shortcuts::setKeyAssignment (wanted);
        };
        addAndMakeVisible (dragBoxes[i]);

        dragLabels[i].setVisible (! isTouchUi);
        dragBoxes[i].setVisible (! isTouchUi);
    }

    edgeToggle.setButtonText (TRANS ("Dragging a Clip's edge resizes only that Clip, not its Pattern"));
    edgeToggle.setColour (juce::ToggleButton::textColourId, textColour);
    edgeToggle.onClick = [this] { shortcuts::setEdgeResizesPattern (! edgeToggle.getToggleState()); };
    addAndMakeVisible (edgeToggle);

    std::optional<shortcuts::Scope> scope;

    for (const auto& definition : shortcuts::definitions())
    {
        auto row = std::make_unique<Row> (*this, definition);

        if (scope != definition.scope)
        {
            scope = definition.scope;
            row->heading = std::make_unique<juce::Label> (juce::String(), TRANS (scopeName (definition.scope)));
            row->heading->setFont (uiFont (fonts::small));
            row->heading->setColour (juce::Label::textColourId, dimTextColour);
            list.addAndMakeVisible (*row->heading);
        }

        for (auto* c : std::initializer_list<juce::Component*> { &row->name, &row->key, &row->remove })
            list.addAndMakeVisible (c);

        rows.push_back (std::move (row));
    }

    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    notice.setFont (uiFont (fonts::small));
    notice.setColour (juce::Label::textColourId, dimTextColour);
    notice.setMinimumHorizontalScale (textFit::minimumScale);
    notice.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (notice);

    restoreButton.setButtonText (TRANS ("Restore Defaults"));
    restoreButton.onClick = [this]
    {
        stopListening();
        shortcuts::restoreDefaults();
    };
    addAndMakeVisible (restoreButton);

    shortcuts::addListener (this);
    stopListening();
    setSize (preferredWidth, preferredHeight);
}

EditingSettings::~EditingSettings()
{
    shortcuts::removeListener (this);
    listening.reset();   // the buttons lose the focus as they go
    viewport.setViewedComponent (nullptr, false);
}

void EditingSettings::startListening (shortcuts::Command command)
{
    listening = command;
    refresh();
    notice.setText (isTouchUi ? TRANS ("Press the new key on the connected keyboard. Tap again to keep the old one.")
                              : TRANS ("Press the new key, or Esc to keep the old one."),
                    juce::dontSendNotification);

    for (auto& row : rows)
        if (row->command == command && row->key.isShowing())
            row->key.grabKeyboardFocus();
}

void EditingSettings::stopListening()
{
    listening.reset();
    refresh();
    notice.setText (isTouchUi ? TRANS ("To change a key, connect a keyboard and tap the key.")
                              : TRANS ("Click a key to change it."),
                    juce::dontSendNotification);
}

void EditingSettings::assignKey (shortcuts::Command command, const juce::KeyPress& key)
{
    const auto spelled = keynames::forPlatform (shortcuts::spell (key));
    const auto result = shortcuts::assign (command, key);

    if (! result.accepted)
    {
        // Still waiting: the next key pressed may be one that can be had.
        notice.setText (TRANS ("<key> cannot be changed. Press another key.").replace ("<key>", spelled),
                        juce::dontSendNotification);
        return;
    }

    stopListening();

    if (! result.lostTheirKey.empty())
        notice.setText (TRANS ("<key> was taken from \"<name>\", which has no key now.")
                            .replace ("<key>", spelled)
                            .replace ("<name>", nameOf (result.lostTheirKey.front())),
                        juce::dontSendNotification);
    else if (! result.alsoUsing.empty())
        notice.setText (TRANS ("<key> is also \"<name>\". In the Playlist and Piano Roll, their own command comes first.")
                            .replace ("<key>", spelled)
                            .replace ("<name>", nameOf (result.alsoUsing.front())),
                        juce::dontSendNotification);
}

void EditingSettings::shortcutsChanged()
{
    refresh();
}

void EditingSettings::refresh()
{
    for (size_t i = 0; i < std::size (jobs); ++i)
        for (size_t k = 0; k < std::size (keys); ++k)
            if (selection::assignment().keyFor (jobs[i]) == keys[k])
                dragBoxes[i].setSelectedId ((int) k + 1, juce::dontSendNotification);

    edgeToggle.setToggleState (! shortcuts::edgeResizesPattern(), juce::dontSendNotification);

    for (auto& row : rows)
    {
        const bool waiting = listening == row->command;
        const auto key = shortcuts::platformName (row->command);

        row->key.setToggleState (waiting, juce::dontSendNotification);
        row->key.setButtonText (waiting ? TRANS ("Press a key...") : key.isEmpty() ? TRANS ("None") : key);
        row->remove.setVisible (key.isNotEmpty());
    }
}

void EditingSettings::visibilityChanged()
{
    if (! isVisible() && listening)
        stopListening();
}

void EditingSettings::paint (juce::Graphics& g)
{
    g.fillAll (backgroundColour);
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine (edgeToggle.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);
}

void EditingSettings::resized()
{
    auto area = getLocalBounds().reduced (14, 12);

    if (! isTouchUi)
    {
        dragHeading.setBounds (area.removeFromTop (20));
        area.removeFromTop (4);

        for (size_t i = 0; i < std::size (jobs); ++i)
        {
            auto row = area.removeFromTop (rowHeight).reduced (0, 1);
            dragBoxes[i].setBounds (row.removeFromRight (keyWidth));
            row.removeFromRight (8);
            dragLabels[i].setBounds (row);
        }

        area.removeFromTop (4);
    }

    edgeToggle.setBounds (area.removeFromTop (toggleHeight));
    area.removeFromTop (21);

    keysHeading.setBounds (area.removeFromTop (20));
    area.removeFromTop (4);

    // Two lines: what a new key was taken from takes a sentence to say.
    auto bottom = area.removeFromBottom (juce::jmax (34, restoreHeight));
    const auto width = textFit::widthFor (restoreButton, 130, restoreHeight);
    restoreButton.setBounds (bottom.removeFromRight (width).withSizeKeepingCentre (width, restoreHeight));
    bottom.removeFromRight (8);
    notice.setBounds (bottom);
    area.removeFromBottom (8);

    viewport.setBounds (area);

    int height = 0;
    for (const auto& row : rows)
        height += rowHeight + (row->heading != nullptr ? headingHeight : 0);

    list.setSize (viewport.getWidth() - viewport.getScrollBarThickness(), height);
    auto listArea = list.getLocalBounds();

    for (auto& row : rows)
    {
        if (row->heading != nullptr)
            row->heading->setBounds (listArea.removeFromTop (headingHeight).withTrimmedTop (6));

        auto line = listArea.removeFromTop (rowHeight).reduced (0, 1);
        row->remove.setBounds (line.removeFromRight (rowHeight));
        line.removeFromRight (4);
        row->key.setBounds (line.removeFromRight (keyWidth));
        line.removeFromRight (8);
        row->name.setBounds (line.withTrimmedLeft (8));
    }
}

} // namespace carve::app

#include "Shortcuts.h"

#include <algorithm>

#include "KeyNames.h"
#include "Localisation.h"

namespace carve::app::shortcuts
{

namespace
{
    constexpr const char* settingPrefix = "shortcut.";
    constexpr const char* noKey = "none";
    constexpr const char* dragKeysSetting = "dragKeys";
    constexpr const char* edgeSetting = "clipEdgeResizesPattern";
    constexpr const char* scrollStepSetting = "scrollKeyStep";
    constexpr const char* scrollAccelerationSetting = "scrollKeyAcceleration";

    using Mods = juce::ModifierKeys;
    constexpr int cmd = Mods::commandModifier;
    constexpr int shift = Mods::shiftModifier;
    constexpr int alt = Mods::altModifier;

    struct State
    {
        std::vector<juce::KeyPress> keys;   // by definitions()' order
        bool edgeResizesPattern = true;
        KeyScrolling scrolling;
        juce::PropertiesFile* file = nullptr;
        juce::ListenerList<Listener> listeners;

        State()
        {
            for (const auto& definition : definitions())
                keys.push_back (definition.defaultKey);
        }
    };

    State& state()
    {
        static State current;
        return current;
    }

    juce::KeyPress& slot (Command command)  { return state().keys[(size_t) command]; }

    void changed()
    {
        state().listeners.call ([] (Listener& l) { l.shortcutsChanged(); });
    }

    // Only what differs from the default is kept, so a default that changes in
    // a later version reaches everyone who never touched that key.
    void store (Command command)
    {
        auto* file = state().file;

        if (file == nullptr)
            return;

        const auto& definition = definitionOf (command);
        const auto name = juce::String (settingPrefix) + definition.id;
        const auto key = slot (command);

        if (key == definition.defaultKey)
            file->removeValue (name);
        else
            file->setValue (name, key.isValid() ? key.getTextDescription() : juce::String (noKey));
    }

    // Just the keyboard's part of a press: the event's own carries the
    // character it typed, which an Alt or Shift changes.
    juce::KeyPress plain (const juce::KeyPress& key)
    {
        return { key.getKeyCode(), Mods (key.getModifiers().getRawFlags() & Mods::allKeyboardModifiers), 0 };
    }

    // The zoom keys as they ship are signs, and where a sign sits is the
    // layout's business: "=" is Shift+- on a Japanese keyboard, which is not
    // the key "=" with nothing held. So these two also answer to the sign that
    // was typed, wherever it is, unless that key was given to something else.
    bool typesZoomSign (const juce::KeyPress& key, Command command)
    {
        if ((command != Command::zoomIn && command != Command::zoomOut)
             || slot (command) != definitionOf (command).defaultKey
             || key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown() || key.getModifiers().isAltDown())
            return false;

        const auto typed = key.getTextCharacter();

        if (command == Command::zoomIn ? typed != '=' && typed != '+' : typed != '-')
            return false;

        const auto& keys = state().keys;
        return std::find (keys.begin(), keys.end(), plain (key)) == keys.end();
    }

    bool heardTogether (Scope a, Scope b)
    {
        if (a == b)
            return true;

        // The playlist and the roll never have the keyboard at once, and the
        // app hears only what they passed on.
        return a != Scope::app && b != Scope::app && (a == Scope::grids || b == Scope::grids);
    }

    // Only what differs from the default, as with the keys.
    void storeNumber (const char* name, int value, int defaultValue)
    {
        if (auto* file = state().file)
        {
            if (value == defaultValue)
                file->removeValue (name);
            else
                file->setValue (name, value);
        }
    }

    // A number we never wrote is the default.
    KeyScrolling scrollingFrom (const juce::PropertiesFile& file)
    {
        using Step = KeyScrolling::Step;
        using Acceleration = KeyScrolling::Acceleration;
        KeyScrolling read;

        for (const auto step : { Step::sixteenth, Step::eighth, Step::quarter, Step::half, Step::whole })
            if (file.getIntValue (scrollStepSetting) == (int) step)
                read.step = step;

        for (const auto acceleration : { Acceleration::none, Acceleration::gentle, Acceleration::strong })
            if (file.getIntValue (scrollAccelerationSetting) == (int) acceleration)
                read.acceleration = acceleration;

        return read;
    }

    const char* nameOf (selection::Key key)
    {
        switch (key)
        {
            case selection::Key::command: return "Cmd";
            case selection::Key::alt:     return "Alt";
            case selection::Key::shift:   return "Shift";
        }

        return "";
    }

    juce::String toSetting (const selection::KeyAssignment& a)
    {
        return juce::String (nameOf (a.copy)) + " " + nameOf (a.ignoreGrid) + " " + nameOf (a.selectTool);
    }

    selection::KeyAssignment assignmentFromSetting (const juce::String& text)
    {
        const auto words = juce::StringArray::fromTokens (text, false);
        constexpr selection::Job jobs[] = { selection::Job::copy, selection::Job::ignoreGrid, selection::Job::selectTool };
        selection::KeyAssignment result;

        if (words.size() == 3)
            for (int i = 0; i < 3; ++i)
                for (auto key : { selection::Key::command, selection::Key::alt, selection::Key::shift })
                    if (words[i] == nameOf (key))
                        result.give (jobs[i], key);

        // Anything but the three keys once each is not something we wrote.
        return toSetting (result) == text ? result : selection::KeyAssignment();
    }
} // namespace

const std::vector<Definition>& definitions()
{
    // In the enum's order (slot() indexes by it), which is the order the
    // settings list them in.
    static const std::vector<Definition> all
    {
        { Command::record,         "record",         NEEDS_TRANS ("Record"),                              Scope::app,       { 'r', cmd, 0 } },
        { Command::capture,        "capture",        NEEDS_TRANS ("Capture what was played"),             Scope::app,       { 'r', cmd | shift, 0 } },
        { Command::exportSong,     "exportSong",     NEEDS_TRANS ("Export"),                              Scope::app,       { 'e', cmd, 0 } },
        { Command::browser,        "browser",        NEEDS_TRANS ("Show or hide the browser"),            Scope::app,       { 'b', cmd, 0 } },
        { Command::typingKeyboard, "typingKeyboard", NEEDS_TRANS ("Play from the Computer Keyboard"),     Scope::app,       { 'k', cmd, 0 } },
        { Command::resetSound,     "resetSound",     NEEDS_TRANS ("Reset Sound"),                         Scope::app,       { '.', cmd, 0 } },
        { Command::analyzer,       "analyzer",       NEEDS_TRANS ("Mastering analyzer"),                  Scope::app,       { 'a', cmd | shift, 0 } },
        { Command::reference,      "reference",      NEEDS_TRANS ("Reference track on or off"),           Scope::app,       { '\\', Mods(), 0 } },
        { Command::mastering,      "mastering",      NEEDS_TRANS ("Mastering mode on or off"),            Scope::app,       { 'm', cmd | shift, 0 } },
        { Command::clonePattern,   "clonePattern",   NEEDS_TRANS ("Clone the Pattern"),                   Scope::app,       { 'd', cmd, 0 } },
        { Command::duplicate,      "duplicate",      NEEDS_TRANS ("Duplicate the selection"),             Scope::grids,     { 'd', cmd, 0 } },
        { Command::selectTool,     "selectTool",     NEEDS_TRANS ("Select tool"),                         Scope::grids,     { 'e', Mods(), 0 } },
        { Command::zoomIn,         "zoomIn",         NEEDS_TRANS ("Zoom in"),                             Scope::grids,     { '=', Mods(), 0 } },
        { Command::zoomOut,        "zoomOut",        NEEDS_TRANS ("Zoom out"),                            Scope::grids,     { '-', Mods(), 0 } },
        { Command::scrollLeft,     "scrollLeft",     NEEDS_TRANS ("Scroll left"),                         Scope::grids,     { juce::KeyPress::leftKey, alt, 0 } },
        { Command::scrollRight,    "scrollRight",    NEEDS_TRANS ("Scroll right"),                        Scope::grids,     { juce::KeyPress::rightKey, alt, 0 } },
        { Command::scrollUp,       "scrollUp",       NEEDS_TRANS ("Scroll up"),                           Scope::grids,     { juce::KeyPress::upKey, alt, 0 } },
        { Command::scrollDown,     "scrollDown",     NEEDS_TRANS ("Scroll down"),                         Scope::grids,     { juce::KeyPress::downKey, alt, 0 } },
        { Command::paintTool,      "paintTool",      NEEDS_TRANS ("Paint tool"),                          Scope::playlist,  { 'b', Mods(), 0 } },
        { Command::drawTool,       "drawTool",       NEEDS_TRANS ("Draw tool"),                           Scope::pianoRoll, { 'd', Mods(), 0 } },
        { Command::pitchTool,      "pitchTool",      NEEDS_TRANS ("Pitch tool (singers)"),                Scope::pianoRoll, { 'p', Mods(), 0 } },
        { Command::quantise,       "quantise",       NEEDS_TRANS ("Quantise"),                            Scope::pianoRoll, { 'q', Mods(), 0 } },
        { Command::lyrics,         "lyrics",         NEEDS_TRANS ("Type lyrics (singers)"),               Scope::pianoRoll, { 'l', cmd, 0 } },
        { Command::rowsTaller,     "rowsTaller",     NEEDS_TRANS ("Taller rows"),                         Scope::pianoRoll, { juce::KeyPress::upKey, alt | shift, 0 } },
        { Command::rowsShorter,    "rowsShorter",    NEEDS_TRANS ("Shorter rows"),                        Scope::pianoRoll, { juce::KeyPress::downKey, alt | shift, 0 } }
    };

    return all;
}

const Definition& definitionOf (Command command)  { return definitions()[(size_t) command]; }

juce::KeyPress keyFor (Command command)  { return slot (command); }

bool matches (const juce::KeyPress& key, Command command)
{
    const auto assigned = slot (command);
    return assigned.isValid() && (plain (key) == assigned || typesZoomSign (key, command));
}

bool isReserved (const juce::KeyPress& pressed)
{
    const auto key = plain (pressed);

    // With any modifier: several of these mean something with Shift or Cmd
    // too, to us or to the system.
    for (const auto code : { juce::KeyPress::spaceKey, juce::KeyPress::escapeKey, juce::KeyPress::returnKey,
                             juce::KeyPress::homeKey, juce::KeyPress::tabKey,
                             juce::KeyPress::deleteKey, juce::KeyPress::backspaceKey })
        if (key.getKeyCode() == code)
            return true;

    // The arrows move the selection, a longer way with Shift. With Alt they
    // are free, and scroll unless they are given to something else.
    for (const auto code : { juce::KeyPress::leftKey, juce::KeyPress::rightKey,
                             juce::KeyPress::upKey, juce::KeyPress::downKey })
        if (key.getKeyCode() == code && ! key.getModifiers().isAltDown())
            return true;

    for (const auto letter : { 'z', 's', 'c', 'x', 'v', 'a', 'y', ',', 'q', 'w', 'h' })
        if (key == juce::KeyPress (letter, cmd, 0))
            return true;

    return key == juce::KeyPress ('z', cmd | shift, 0) || key == juce::KeyPress ('s', cmd | shift, 0)
            || key == juce::KeyPress ('a', Mods::ctrlModifier, 0);
}

AssignResult assign (Command command, const juce::KeyPress& pressed)
{
    AssignResult result;
    const auto key = plain (pressed);

    if (! key.isValid() || isReserved (key))
        return result;

    result.accepted = true;

    for (const auto& other : definitions())
    {
        if (other.command == command || slot (other.command) != key)
            continue;

        if (heardTogether (other.scope, definitionOf (command).scope))
        {
            slot (other.command) = {};
            store (other.command);
            result.lostTheirKey.push_back (other.command);
        }
        else if (other.scope == Scope::app || definitionOf (command).scope == Scope::app)
        {
            result.alsoUsing.push_back (other.command);
        }
    }

    slot (command) = key;
    store (command);
    changed();
    return result;
}

void clear (Command command)
{
    slot (command) = {};
    store (command);
    changed();
}

//==============================================================================
void setKeyAssignment (const selection::KeyAssignment& wanted)
{
    if (isTouchUi)
        return;

    selection::assignment() = wanted;

    if (auto* file = state().file)
    {
        if (wanted == selection::KeyAssignment())
            file->removeValue (dragKeysSetting);
        else
            file->setValue (dragKeysSetting, toSetting (wanted));
    }

    changed();
}

bool edgeResizesPattern()  { return state().edgeResizesPattern; }

void setEdgeResizesPattern (bool shouldResizePattern)
{
    state().edgeResizesPattern = shouldResizePattern;

    if (auto* file = state().file)
    {
        if (shouldResizePattern)
            file->removeValue (edgeSetting);
        else
            file->setValue (edgeSetting, false);
    }

    changed();
}

KeyScrolling keyScrolling()  { return state().scrolling; }

void setKeyScrolling (const KeyScrolling& wanted)
{
    state().scrolling = wanted;
    storeNumber (scrollStepSetting, (int) wanted.step, (int) KeyScrolling().step);
    storeNumber (scrollAccelerationSetting, (int) wanted.acceleration, (int) KeyScrolling().acceleration);
    changed();
}

//==============================================================================
void restoreDefaults()
{
    for (const auto& definition : definitions())
    {
        slot (definition.command) = definition.defaultKey;
        store (definition.command);
    }

    setKeyAssignment ({});
    setEdgeResizesPattern (true);
    setKeyScrolling ({});
}

void attachTo (juce::PropertiesFile* file)
{
    state().file = file;

    if (file == nullptr)
        return;

    for (const auto& definition : definitions())
    {
        auto& key = slot (definition.command);
        key = definition.defaultKey;

        const auto stored = file->getValue (juce::String (settingPrefix) + definition.id);

        if (stored == noKey)
        {
            key = {};
        }
        else if (stored.isNotEmpty())
        {
            // A key that cannot be had, in a file edited by hand, would take
            // Space or undo away with no way to see why.
            const auto read = plain (juce::KeyPress::createFromDescription (stored));

            if (read.isValid() && ! isReserved (read))
                key = read;
        }
    }

    if (! isTouchUi)
        selection::assignment() = assignmentFromSetting (file->getValue (dragKeysSetting));

    state().edgeResizesPattern = file->getBoolValue (edgeSetting, true);
    state().scrolling = scrollingFrom (*file);
    changed();
}

void addListener (Listener* listener)     { state().listeners.add (listener); }
void removeListener (Listener* listener)  { state().listeners.remove (listener); }

//==============================================================================
juce::String spell (const juce::KeyPress& key)
{
    if (! key.isValid())
        return {};

    const auto mods = key.getModifiers();
    juce::String text;

    // Off the Mac Ctrl and Cmd are one flag, and only one of them is named.
    if (mods.isCtrlDown() && ! mods.isCommandDown())
        text << "Ctrl+";

    if (mods.isAltDown())      text << "Alt+";
    if (mods.isShiftDown())    text << "Shift+";
    if (mods.isCommandDown())  text << "Cmd+";

    // JUCE calls the arrows "cursor left", which is a long word on a key cap.
    const auto name = juce::KeyPress (key.getKeyCode()).getTextDescription().replace ("cursor ", "");
    return text + (name.length() > 1 ? name.substring (0, 1).toUpperCase() + name.substring (1) : name);
}

juce::String platformName (Command command)  { return keynames::forPlatform (spell (keyFor (command))); }

juce::String fill (const juce::String& text, bool* missing)
{
    if (! text.containsChar ('<'))
        return keynames::forPlatform (text);

    auto filled = text;
    const auto& drag = selection::assignment();

    filled = filled.replace ("<copyKey>", nameOf (drag.copy))
                   .replace ("<snapKey>", nameOf (drag.ignoreGrid))
                   .replace ("<selectKey>", nameOf (drag.selectTool));

    for (const auto& definition : definitions())
    {
        const auto marker = "<" + juce::String (definition.id) + ">";

        if (! filled.contains (marker))
            continue;

        const auto key = spell (keyFor (definition.command));

        if (key.isEmpty() && missing != nullptr)
            *missing = true;

        filled = filled.replace (marker, key.isEmpty() ? juce::String ("-") : key);
    }

    return keynames::forPlatform (filled);
}

} // namespace carve::app::shortcuts

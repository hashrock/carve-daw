#pragma once

#include <vector>

#include <juce_data_structures/juce_data_structures.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "KeyScroll.h"
#include "SelectionModifiers.h"

// The keys the user can change, and the little that goes with them: which
// modifier does what in a drag (SelectionModifiers.h) and what dragging a
// clip's edge resizes. Settings > Editing writes them, the app's settings file
// keeps them, and everything that reads a key or names one asks here.
//
// Not everything is a command. Space, Return, Esc, Delete and the arrows
// without Alt, and the keys every program shares (undo, copy, paste, save ...),
// are the same for everyone and are never handed to anything else: see
// isReserved.
//
// Message thread only.
namespace carve::app::shortcuts
{

enum class Command
{
    record, capture, exportSong, browser, typingKeyboard, resetSound, analyzer,
    reference, mastering, clonePattern,
    duplicate, selectTool, zoomIn, zoomOut,
    scrollLeft, scrollRight, scrollUp, scrollDown,
    paintTool,
    drawTool, pitchTool, quantise, lyrics, rowsTaller, rowsShorter
};

// Where a command works. The grids hear a key first and pass on what they do
// not use, so a key may mean one thing in a grid and another in the app; two
// commands that can be heard in the same place may not share one.
enum class Scope { app, grids, playlist, pianoRoll };

struct Definition
{
    Command command;
    const char* id;     // in the settings file and in fill()'s "<id>"
    const char* name;   // for TRANS
    Scope scope;
    juce::KeyPress defaultKey;
};

const std::vector<Definition>& definitions();
const Definition& definitionOf (Command);

// The key, or an invalid KeyPress for a command that has none.
juce::KeyPress keyFor (Command);
bool matches (const juce::KeyPress&, Command);

// A key no command may have.
bool isReserved (const juce::KeyPress&);

struct AssignResult
{
    bool accepted = false;              // false: the key is reserved
    std::vector<Command> lostTheirKey;  // had it in the same place, and now have none
    std::vector<Command> alsoUsing;     // have it elsewhere (a grid and the app)
};

AssignResult assign (Command, const juce::KeyPress&);
void clear (Command);

//==============================================================================
// The drags. The key assignment itself is read through SelectionModifiers.h.

void setKeyAssignment (const selection::KeyAssignment&);

// Whether dragging a pattern clip's right edge changes the pattern, and so
// every clip that plays it, or only that clip. With the copy key held it does
// the other.
bool edgeResizesPattern();
void setEdgeResizesPattern (bool);

inline bool edgeDragResizesPattern (const juce::ModifierKeys& mods)
{
    return edgeResizesPattern() != selection::isDuplicateModifier (mods);
}

// How far the scroll keys go, and whether they speed up.
KeyScrolling keyScrolling();
void setKeyScrolling (const KeyScrolling&);

//==============================================================================
// All of the above, back to how the app ships.
void restoreDefaults();

// Reads the settings, and keeps the file to write later changes to. Until
// this is called (a test, the playground) nothing is read or written. nullptr
// lets go of the file.
void attachTo (juce::PropertiesFile*);

struct Listener
{
    virtual ~Listener() = default;
    virtual void shortcutsChanged() = 0;
};

void addListener (Listener*);
void removeListener (Listener*);

//==============================================================================
// The key as the app's strings write one, "Shift+Cmd+R" (KeyNames.h turns that
// into the platform's own); empty for no key.
juce::String spell (const juce::KeyPress&);

// What a menu shows beside its item.
juce::String platformName (Command);

// Puts the current keys into a (translated) text: "<record>" is the key of the
// command with that id, and "<copyKey>", "<snapKey>" and "<selectKey>" the
// modifiers of the drags. The result is spelled the platform's way. A command
// with no key leaves a dash and, when given, sets missing.
juce::String fill (const juce::String& text, bool* missing = nullptr);

// A button whose tooltip names a key, as it is when the tooltip is asked for.
template <typename ButtonType>
class WithKeyInTooltip : public ButtonType
{
public:
    using ButtonType::ButtonType;
    juce::String getTooltip() override  { return fill (ButtonType::getTooltip()); }
};

} // namespace carve::app::shortcuts

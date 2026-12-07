#pragma once

#include <juce_data_structures/juce_data_structures.h>

// Undo for keyboard nudges. Each arrow press moves the selection one step, and
// holding the key repeats it a dozen times a second: a step of undo per press
// would make undoing one held arrow a matter of holding Cmd+Z just as long.
// So presses that follow each other closely join one transaction, and anything
// in between -- another edit, an undo, a pause -- starts a fresh one.
namespace carve::app
{

class NudgeTransactions
{
public:
    // How long after one press the next still counts as the same nudge: a
    // key's auto-repeat, or a few quick taps.
    static constexpr juce::uint32 windowMs = 700;

    explicit NudgeTransactions (juce::String transactionName)
        : name (std::move (transactionName))
    {
    }

    // Call before each nudge writes anything. nowMs is
    // juce::Time::getMillisecondCounter(), passed in so it can be tested.
    void begin (juce::UndoManager& undoManager, juce::uint32 nowMs)
    {
        // The transaction to join has to be the one the last nudge made and
        // still be the newest: a redo waiting means an undo came in between,
        // and joining then would append to whatever is now on top. Another
        // edit since then has a transaction of its own, under its own name.
        const bool joins = hasLast && nowMs - lastMs < windowMs
                           && ! undoManager.canRedo()
                           && undoManager.getCurrentTransactionName() == name;

        if (! joins)
            undoManager.beginNewTransaction (name);

        hasLast = true;
        lastMs = nowMs;
    }

private:
    juce::String name;
    juce::uint32 lastMs = 0;
    bool hasLast = false;
};

} // namespace carve::app

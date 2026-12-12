#pragma once

#include <functional>
#include <memory>
#include <optional>

#include <juce_data_structures/juce_data_structures.h>

#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// One of a Carve plugin's parameters as the windows, presets and characters
// edit it: a property of the plugin's PLUGIN tree in the song model, written
// through the song's UndoManager. This is what replaces te::AutomatableParameter
// everywhere outside the tracktion shell (KernelPlugin), so a knob is a model
// edit -- undoable, and seen by isSameDocument at once -- and nothing a window
// holds is tracktion's.
//
// Until the sync binds the plugin to its model tree (ModelBound), or where
// there is no song (the renderer, the tests, the playground), it edits the
// plugin's own tree without undo: what the shell's parameter did before.
//
// The value a window shows while tracktion plays automation is the live one,
// if the owner hands a reader for it (setLiveValue); what it writes is always
// the stored base value. Message thread only.
class Parameter : public std::enable_shared_from_this<Parameter>
{
public:
    // One of a plugin type's parameters (its kernel's table), stored in `ownState`
    // until the sync binds it to the song's tree.
    Parameter (const kernels::ParameterInfo& info, juce::ValueTree ownState)
        : property (info.property), paramID (info.id),
          valueRange (info.start, info.end, info.interval, info.skew),
          name (TRANS (info.name)), defaultValue (info.defaultValue),
          toText (info.toText), fromText (info.fromText), own (std::move (ownState))
    {
    }

    // One with nothing behind it but a tree: what the playground's stories
    // hand to the knobs and rows.
    Parameter (const juce::String& id, const juce::String& displayName, juce::NormalisableRange<float> range,
               std::optional<float> defaultValueIn, std::function<juce::String (float)> valueToText,
               juce::ValueTree ownState)
        : property (id), paramID (id), valueRange (range), name (displayName), defaultValue (defaultValueIn),
          toText (std::move (valueToText)), own (std::move (ownState))
    {
    }

    const juce::Identifier property;
    const juce::String paramID;
    const juce::NormalisableRange<float> valueRange;

    // Where the value lives from now on: the model's tree for this plugin and
    // the song's UndoManager; an invalid tree goes back to the plugin's own.
    void bindTo (juce::ValueTree modelState, juce::UndoManager* um)
    {
        bound = std::move (modelState);
        undoManager = bound.isValid() ? um : nullptr;
    }

    bool isBound() const  { return bound.isValid(); }

    // The value playing now, where it can differ from the stored one
    // (tracktion's automation): the shell hands a reader for it.
    void setLiveValue (std::function<float()> reader)  { live = std::move (reader); }

    // Called after a write to the plugin's own tree (unbound): the shell has
    // its engine parameter catch up. Once bound, the sync does that when the
    // song's tree changes.
    void setOnOwnWrite (std::function<void()> callback)  { onOwnWrite = std::move (callback); }

    juce::ValueTree getTarget() const  { return bound.isValid() ? bound : own; }
    juce::UndoManager* getUndoManager() const  { return undoManager; }

    juce::String getParameterName() const  { return name; }
    juce::Range<float> getValueRange() const  { return valueRange.getRange(); }
    std::optional<float> getDefaultValue() const  { return defaultValue; }

    // What is stored: the value a knob was set to.
    float getCurrentBaseValue() const
    {
        if (const auto* stored = getTarget().getPropertyPointer (property))
            return static_cast<float> (*stored);
        return defaultValue.value_or (valueRange.start);
    }

    // What plays now: the live value while there is a reader for it, else the stored.
    float getCurrentValue() const  { return live != nullptr ? live() : getCurrentBaseValue(); }

    float getCurrentNormalisedValue() const  { return valueRange.convertTo0to1 (getCurrentValue()); }

    // As AutomatableParameter::setParameter: clipped to the range. Outside a
    // gesture each write is its own undo step.
    void setParameter (float value, juce::NotificationType = juce::sendNotification)
    {
        if (undoManager != nullptr && gestures == 0)
            undoManager->beginNewTransaction (name);
        write (value);
    }

    // A write that joins whatever undo step is open: several parameters set
    // as one (a preset, a character) after the caller began the transaction.
    void setValueInCurrentTransaction (float value)  { write (value); }

    void setNormalisedParameter (float value, juce::NotificationType nt = juce::sendNotification)
    {
        setParameter (valueRange.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, value)), nt);
    }

    juce::String valueToString (float value) const
    {
        return toText != nullptr ? toText (value) : juce::String (value, 3);
    }

    float stringToValue (const juce::String& text) const
    {
        return fromText != nullptr ? fromText (text) : text.getFloatValue();
    }

    juce::String getCurrentValueAsString() const           { return valueToString (getCurrentValue()); }
    juce::String getCurrentValueAsStringWithLabel() const  { return getCurrentValueAsString(); }

    // A drag: everything between begin and end is one undo step.
    void parameterChangeGestureBegin()
    {
        if (gestures++ == 0 && undoManager != nullptr)
            undoManager->beginNewTransaction (name);
    }

    void parameterChangeGestureEnd()
    {
        if (gestures > 0)
            --gestures;
    }

private:
    void write (float value)
    {
        auto target = getTarget();
        const juce::var clipped (valueRange.getRange().clipValue (value));

        if (const auto* stored = target.getPropertyPointer (property); stored != nullptr && *stored == clipped)
            return;

        target.setProperty (property, clipped, undoManager);

        if (! bound.isValid() && onOwnWrite != nullptr)
            onOwnWrite();
    }

    const juce::String name;
    const std::optional<float> defaultValue;
    const std::function<juce::String (float)> toText;
    const std::function<float (const juce::String&)> fromText;

    juce::ValueTree own, bound;
    juce::UndoManager* undoManager = nullptr;
    std::function<float()> live;
    std::function<void()> onOwnWrite;
    int gestures = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Parameter)
};

// What a plugin's named parameter members hold.
using ParameterPtr = std::shared_ptr<Parameter>;

// A Carve plugin whose state the sync can point at the song model: its
// parameters (Parameter) and the windows' other edits then write the model's
// PLUGIN tree, and the sync copies that tree's changes into the plugin.
// Implemented by the tracktion shell (KernelPlugin); found from a te::Plugin
// by dynamic_cast, so nothing that edits a plugin needs to know the shell.
class ModelBound
{
public:
    virtual ~ModelBound() = default;

    virtual void bindModelState (juce::ValueTree modelState, juce::UndoManager*) = 0;

    // Where an edit of this plugin's state goes, and through which
    // UndoManager: the model's tree once bound, the plugin's own before.
    virtual juce::ValueTree getEditState() const = 0;
    virtual juce::UndoManager* getEditUndoManager() const = 0;

    virtual size_t getNumParameters() const = 0;
    virtual Parameter& getParameter (size_t index) = 0;

    Parameter* findParameter (const juce::String& id)
    {
        for (size_t i = 0; i < getNumParameters(); ++i)
            if (getParameter (i).paramID == id)
                return &getParameter (i);
        return nullptr;
    }
};

} // namespace carve::plugins

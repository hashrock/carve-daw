#pragma once

#include <functional>
#include <memory>
#include <optional>

#include <juce_data_structures/juce_data_structures.h>

#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// Begins a new undo step for an edit by `who` (a knob, a switch) unless the
// step open now is already its: the last write was `who`'s, under the same
// name, no more than a short pause ago, and nothing else has begun a step
// since. So a mouse wheel's or the arrow keys' run of nudges on one knob is
// one undo, as a drag is. Message thread only.
inline void beginEditStep (juce::UndoManager& um, const void* who, const juce::String& name)
{
    struct Last
    {
        const juce::UndoManager* um = nullptr;
        const void* who = nullptr;
        juce::uint32 ms = 0;
    };
    static Last last;
    static constexpr juce::uint32 pauseMs = 700;

    const auto now = juce::Time::getMillisecondCounter();
    const bool same = last.um == &um && last.who == who && now - last.ms <= pauseMs
                      && um.getNumActionsInCurrentTransaction() > 0 && um.getCurrentTransactionName() == name;

    if (! same)
        um.beginNewTransaction (name);

    last = { &um, who, now };
}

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
    // gesture a run of writes with no pause between (a wheel, the arrow keys)
    // is one undo step.
    void setParameter (float value, juce::NotificationType = juce::sendNotification)
    {
        if (undoManager != nullptr && gestures == 0)
            beginEditStep (*undoManager, this, name);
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

    // `modelKey`: the plugin's id in the model (LiveShared::instrumentKey,
    // effectKey), by which what it shares is found.
    virtual void bindModelState (juce::ValueTree modelState, juce::UndoManager*, const juce::String& modelKey) = 0;

    // Where an edit of this plugin's state goes, and through which
    // UndoManager: the model's tree once bound, the plugin's own before.
    virtual juce::ValueTree getEditState() const = 0;
    virtual juce::UndoManager* getEditUndoManager() const = 0;

    virtual size_t getNumParameters() const = 0;
    virtual Parameter& getParameter (size_t index) = 0;

    // One of the settings that are not knobs (a switch, a menu, a pad's
    // values, a kick's patch), written where its knobs are: into the model's
    // tree through the song's UndoManager once bound. A run of writes by the
    // same control with no pause (`who`), or anything between
    // beginSettingGesture and endSettingGesture (a slider's drag), is one
    // undo step. Writes nothing when the value is there already.
    void writeSetting (const juce::Identifier& property, const juce::var& value, const juce::String& undoName,
                       const void* who = nullptr)
    {
        auto target = getEditState();
        if (const auto* stored = target.getPropertyPointer (property); stored != nullptr && *stored == value)
            return;

        beginSettingStep (undoName, who != nullptr ? who : this);
        target.setProperty (property, value, getEditUndoManager());
    }

    // As writeSetting, for a change of the tree's children (a table imported).
    void beginSettingStep (const juce::String& undoName, const void* who = nullptr)
    {
        if (auto* um = getEditUndoManager(); um != nullptr && settingGestures == 0)
            beginEditStep (*um, who != nullptr ? who : this, undoName);
    }

    void beginSettingGesture (const juce::String& undoName)
    {
        if (settingGestures++ == 0)
            if (auto* um = getEditUndoManager())
                um->beginNewTransaction (undoName);
    }

    void endSettingGesture()
    {
        if (settingGestures > 0)
            --settingGestures;
    }

    Parameter* findParameter (const juce::String& id)
    {
        for (size_t i = 0; i < getNumParameters(); ++i)
            if (getParameter (i).paramID == id)
                return &getParameter (i);
        return nullptr;
    }

private:
    int settingGestures = 0;
};

} // namespace carve::plugins

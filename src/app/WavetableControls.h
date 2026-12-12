#pragma once

#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Knobs.h"
#include "kernels/wavetable/WavetableDsp.h"
#include "kernels/wavetable/WavetableParams.h"

namespace carve::app
{

// What the Wavetable editor edits, without saying where it lives: in the
// song, as a te::Plugin (WavetablePluginControls.h), or in a host of its own
// with no engine at all (src/devhost). The editor is written against this
// alone, so it builds and runs without tracktion.
class WavetableControls
{
public:
    virtual ~WavetableControls() = default;

    // False once what it edits is gone (EditSync deleted the plugin under an
    // open editor). Nothing else is called after that.
    virtual bool isAlive() const = 0;

    virtual std::shared_ptr<KnobParameter> getParameter (kernels::wt::Param) = 0;

    // The current value of a parameter, in its own units, after automation.
    virtual float getParameterValue (kernels::wt::Param) const = 0;

    // The state the choices are properties of (kernels::wt::ids).
    virtual juce::ValueTree getState() = 0;
    // What edits of that tree go through: the song's, for a plugin in it.
    virtual juce::UndoManager* getUndoManager()  { return nullptr; }

    // Tables. Message thread.
    virtual std::shared_ptr<const kernels::wt::Table> getTable (int osc) const = 0;
    virtual bool hasImportedTable (int osc) const = 0;
    virtual juce::String importTable (int osc, const juce::File&) = 0;   // the error, or empty
    virtual void selectFactoryTable (int osc, int index) = 0;

    // Where the newest sounding note reads the table; -1 with nothing sounding.
    virtual float getLivePosition (int osc) const = 0;

    // The bar across the top for presets, at its height; null for none.
    virtual std::unique_ptr<juce::Component> createPresetBar()  { return {}; }
};

} // namespace carve::app

#pragma once

#include <optional>

#include <tracktion_engine/tracktion_engine.h>

#include "InstrumentEditor.h"
#include "PresetManager.h"

namespace te = tracktion;

namespace carve::app
{

//==============================================================================
// What every built-in editor did for itself, once each:
//
//   - holds its plugin by SafeSelectable, since EditSync deletes the plugin
//     with its track (a replaced instrument, an undo of the generator's
//     creation) while the window is still up;
//   - polls it on a timer, and once it has gone disables itself and stops
//     polling: the window is about to be closed or retargeted, and nothing
//     may touch the plugin until it is;
//   - optionally shows the preset bar across its top;
//   - fills its background.
//
// The editor overrides refreshFromPlugin, which is only ever called with the
// plugin alive, and calls startPolling at the end of its constructor at
// whatever rate its display needs. poll() refreshes on the spot, for an
// editor that wants its first look before the first tick.
template <typename PluginT>
class InstrumentEditorBase : public InstrumentEditor,
                             private juce::Timer
{
public:
    // The plugin, or null once EditSync has deleted it.
    PluginT* getPlugin() const  { return dynamic_cast<PluginT*> (plugin.get()); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (background);
    }

protected:
    enum class Presets { none, bar };

    static constexpr juce::uint32 defaultBackground = 0xff232327;

    InstrumentEditorBase (PluginT& pluginToEdit, Presets presets,
                          juce::Colour backgroundColour = juce::Colour (defaultBackground))
        : plugin (&pluginToEdit), background (backgroundColour)
    {
        if (presets == Presets::bar)
        {
            presetBar.emplace (pluginToEdit);
            addAndMakeVisible (*presetBar);
        }
    }

    bool isPluginAlive() const  { return plugin != nullptr; }

    void startPolling (int hz)  { startTimerHz (hz); }

    void poll()
    {
        if (auto* p = getPlugin())
        {
            refreshFromPlugin (*p);
            return;
        }

        // EditSync deleted the plugin under us; the window is about to be
        // closed, so stop touching anything until it is.
        setEnabled (false);
        stopTimer();
    }

    virtual void refreshFromPlugin (PluginT&) = 0;

    // The preset bar's strip off the top of area, for resized(). Nothing
    // for an editor without one.
    void layOutPresetBar (juce::Rectangle<int>& area)
    {
        if (presetBar)
            presetBar->setBounds (area.removeFromTop (PresetBar::height));
    }

private:
    void timerCallback() final  { poll(); }

    te::SafeSelectable<te::Plugin> plugin;
    std::optional<PresetBar> presetBar;
    juce::Colour background;
};

} // namespace carve::app

#pragma once

#include <memory>
#include <optional>

#include "InstrumentEditor.h"
#include "PresetManager.h"
#include "plugins/PluginTarget.h"

namespace carve::app
{

//==============================================================================
// What every built-in editor did for itself, once each:
//
//   - edits its plugin by its model id and its tree in the song (a target,
//     plugins/PluginTarget.h), which it owns: no plugin of the engine's is
//     held, so nothing it holds can be deleted under it;
//   - polls it on a timer, and once the plugin has left the song (its
//     generator deleted while the window is up) disables itself and stops
//     polling: the window is about to be closed or retargeted;
//   - optionally shows the preset bar across its top;
//   - fills its background.
//
// The editor overrides refreshFromPlugin, which is only ever called with the
// plugin in the song, and calls startPolling at the end of its constructor
// at whatever rate its display needs. poll() refreshes on the spot, for an
// editor that wants its first look before the first tick.
template <typename TargetT>
class InstrumentEditorBase : public InstrumentEditor,
                             private juce::Timer
{
public:
    // What the editor edits, or null once the plugin has left the song.
    TargetT* getPlugin() const  { return target->isInSong() ? target.get() : nullptr; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (background);
    }

protected:
    enum class Presets { none, bar };

    static constexpr juce::uint32 defaultBackground = 0xff232327;

    InstrumentEditorBase (plugins::PluginRef ref, Presets presets,
                          juce::Colour backgroundColour = juce::Colour (defaultBackground))
        : target (std::make_unique<TargetT> (std::move (ref))), background (backgroundColour)
    {
        if (presets == Presets::bar)
        {
            presetBar.emplace (*target);
            addAndMakeVisible (*presetBar);
        }
    }

    // The target, for a constructor to build its controls on.
    TargetT& edited() const  { return *target; }

    bool isPluginAlive() const  { return target->isInSong(); }

    void startPolling (int hz)  { startTimerHz (hz); }

    void poll()
    {
        if (auto* p = getPlugin())
        {
            refreshFromPlugin (*p);
            return;
        }

        setEnabled (false);
        stopTimer();
    }

    virtual void refreshFromPlugin (TargetT&) = 0;

    // The preset bar's strip off the top of `area`, if there is one.
    void layOutPresetBar (juce::Rectangle<int>& area)
    {
        if (presetBar)
            presetBar->setBounds (area.removeFromTop (PresetBar::height));
    }

private:
    void timerCallback() final  { poll(); }

    // Before the preset bar, which edits it.
    std::unique_ptr<TargetT> target;
    std::optional<PresetBar> presetBar;
    juce::Colour background;
};

} // namespace carve::app

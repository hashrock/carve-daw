#pragma once

#include <array>
#include <functional>

#include "Fonts.h"
#include "KnobPanel.h"
#include "PresetManager.h"
#include "plugins/DrumModelPlugin.h"

namespace carve::app
{

// The editor for the modelled kit: a section of knobs per drum (tuning,
// muffling, pitch glide, stick or beater hardness), the cymbals' tuning and
// levels, and the mics, room and volume; under them a strip of pads, one per
// note the kit answers to, that play it when clicked and light while their
// drum is still moving.
class DrumModelEditor : public juce::Component,
                        private juce::Timer
{
public:
    // Plays a note through the generator's track, the way the piano roll's
    // previews do. Wired by the generator window.
    std::function<void (int note, int velocity)> onPreviewNote;

    explicit DrumModelEditor (plugins::DrumModelPlugin& kitToEdit);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    static constexpr int minWidth = 560;
    static constexpr int padsHeight = 92;
    static constexpr int margin = 6;

    // One pad per note, in the order of DrumModelPlugin::getNotes(). The upper
    // half of a pad plays it hard, the lower half softly.
    class Pads : public juce::Component
    {
    public:
        std::function<void (int note, int velocity)> onPlay;
        std::array<float, 13> glow {};
        juce::String status;

        void paint (juce::Graphics& g) override;

        void mouseDown (const juce::MouseEvent& e) override;

    private:
        juce::Rectangle<float> padBounds (int i) const;
    };

    void timerCallback() override;

    te::SafeSelectable<te::Plugin> plugin;
    PresetBar presetBar;
    KnobPage page;
    Pads pads;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumModelEditor)
};

} // namespace carve::app

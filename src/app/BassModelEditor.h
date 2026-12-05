#pragma once

#include <array>
#include <cmath>
#include <functional>

#include "Fonts.h"
#include "KnobPanel.h"
#include "PresetManager.h"
#include "plugins/BassModel.h"
#include "plugins/BassModelPlugin.h"

namespace carve::app
{

// The editor for the modelled bass: its knobs, grouped by where in the
// instrument they act -- the right hand, the fretting hand, the strings, the
// pickups and the amp -- over a picture of the neck: the four strings as they
// actually move (magnified, from the stopped fret to the bridge), where each
// is stopped, and the two pickups. Clicking a string at a fret plays it.
class BassModelEditor : public juce::Component,
                        private juce::Timer
{
public:
    // Plays a note through the generator's track, the way the piano roll's
    // previews do. Wired by the generator window.
    std::function<void (int note, int velocity)> onPreviewNote;

    explicit BassModelEditor (plugins::BassModelPlugin& bassToEdit);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    static constexpr int minWidth = 560;
    static constexpr int neckHeight = 132;
    static constexpr int margin = 6;

    class Neck : public juce::Component
    {
    public:
        std::function<void (int note, int velocity)> onPlay;

        struct String { int fret = 0, held = -1; std::array<float, 32> shape {}; };
        std::array<String, plugins::bassmodel::numStrings> strings;

        void paint (juce::Graphics& g) override;

        void mouseDown (const juce::MouseEvent& e) override;

    private:
        // d: distance from the bridge as a fraction of the scale. The nut on the left.
        float xAt (double d) const;

        float top() const     { return 18.0f; }
        float bottom() const  { return (float) getHeight() - 18.0f; }
        float yOf (int si) const  { return bottom() - (bottom() - top()) * (float) si / 3.0f; }
    };

    void timerCallback() override;

    te::SafeSelectable<te::Plugin> plugin;
    PresetBar presetBar;
    KnobPage page;
    Neck neck;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BassModelEditor)
};

} // namespace carve::app

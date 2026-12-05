#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "Fonts.h"
#include "KnobPanel.h"
#include "PresetManager.h"
#include "plugins/DrumSynthPlugin.h"

namespace carve::app
{

// The editor for the built-in drum machine, laid out like the machine's own
// front panel: one column per drum, its pad at the top and its knobs under
// it, so the pad you just hit is over the knobs that change it. The level
// knobs line up across the top of every column and read as the kit's mixer;
// what else a drum has -- a decay, the kick's tune, sweep, drive and click --
// sits below in smaller knobs.
//
// Small on purpose -- the synth is (see DrumSynthPlugin.h). The three toms
// share one column, since they share their decay and level.
class DrumSynthEditor : public juce::Component,
                        private juce::Timer
{
public:
    using Drum = plugins::DrumSynthPlugin::Drum;

    // Plays a drum through the generator's track, the way the piano roll's
    // previews do. Wired by the generator window.
    std::function<void (int note, int velocity)> onPreviewNote;

    explicit DrumSynthEditor (plugins::DrumSynthPlugin& drums);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    // One drum's pad(s) and knobs. `units` is how many knob-widths across.
    // A pad: the drum's name over its note, at a size that fits a column
    // one knob wide. A TextButton's font follows its height, and at pad
    // height that wrapped "Snare" onto two lines.
    class Pad : public juce::Button
    {
    public:
        Pad (Drum drumToPlay, const juce::String& drumName, int midiNote);

        Drum getDrum() const  { return drum; }

        // Lit while the drum sounds, from the synth's own voices -- the same
        // light a drum kit's pads give, and the same accent colour, so the two
        // instruments read alike.
        //
        // A hit shorter than the poll interval would never be caught by the
        // voice alone, so a moved hit count lights the pad for a minimum flash
        // whatever the voice says by the time it is looked at.
        void showActivity (const plugins::DrumSynthPlugin::DrumActivity& activity, double nowMs);

        // Starts from a hit count rather than from zero, or every drum played
        // since the song loaded would flash the moment the window opened.
        void resetActivity (std::uint32_t hits);

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override;

    private:
        void setLit (bool shouldBeLit);

        Drum drum;
        juce::String name, note;

        std::uint32_t seenHits = 0;
        double lastHitMs = 0.0;   // 0 = never, on the hi-res clock
        bool lit = false;
    };

    struct Column
    {
        std::vector<std::unique_ptr<Pad>> pads;
        std::unique_ptr<KnobSection> section;
        int units = 1;
        juce::Rectangle<int> bounds;
    };

    static constexpr int unitWidth = 62;
    static constexpr int columnGap = 6;
    static constexpr int margin = 6;
    static constexpr int padHeight = 48;
    static constexpr int previewVelocity = 100;

    // How often the pads and the knobs are looked at, and the least a pad
    // stays lit once hit -- the drum kit's grid uses the same pair, so a hat
    // roll flickers per hit on both.
    static constexpr int refreshHz = 30;
    static constexpr double minimumFlashSeconds = 0.1;

    static int getColumnWidth (const Column& column);

    Column& addColumn (std::initializer_list<Drum> drums, int units);

    void timerCallback() override;

    te::SafeSelectable<te::Plugin> plugin;
    PresetBar presetBar;
    std::vector<std::unique_ptr<Column>> columns;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumSynthEditor)
};

} // namespace carve::app

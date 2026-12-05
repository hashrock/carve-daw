#pragma once

#include <array>
#include <functional>
#include <memory>

#include "Fonts.h"
#include "KnobPanel.h"
#include "PresetManager.h"
#include "plugins/PianoModel.h"
#include "plugins/PianoPlugin.h"

namespace carve::app
{

// The editor for the modelled piano: its knobs, grouped by where in the
// instrument they act -- the hammer, the strings, the case and the room --
// over the keyboard it plays, which lights up the keys held down and plays a
// key when one is clicked. The pedal switch above it holds the dampers up:
// MIDI keyboards here send notes only, so this is the piano's pedal.
class PianoEditor : public juce::Component,
                    private juce::Timer
{
public:
    // Plays a note through the generator's track, the way the piano roll's
    // previews do. Wired by the generator window.
    std::function<void (int note, int velocity)> onPreviewNote;

    explicit PianoEditor (plugins::PianoPlugin& pianoToEdit);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    static constexpr int minWidth = 560;
    static constexpr int keyboardHeight = 92;
    static constexpr int margin = 6;

    // The 88 keys, A0 to C8. Lower down a key is a harder strike, as on
    // the prototype's.
    class Keyboard : public juce::Component
    {
    public:
        std::function<void (int note, int velocity)> onKey;
        std::function<void()> onPedalClicked;

        // `pedalSwitch` is the switch; `pedal` whether the pedal is down at
        // all, which a keyboard's CC64 can also make it.
        void setState (std::uint64_t low, std::uint64_t high, bool pedalSwitch, bool pedal, int voices);

        void paint (juce::Graphics& g) override;

        void mouseDown (const juce::MouseEvent& e) override;

    private:
        static constexpr int statusHeight = 20;

        juce::Rectangle<int> pedalBounds() const  { return getLocalBounds().removeFromTop (statusHeight).removeFromLeft (84); }
        static constexpr int numWhites = 52;

        static bool isBlack (int m);

        static int whiteIndex (int m);

        float keyWidth() const  { return (float) keys.getWidth() / (float) numWhites; }

        juce::Rectangle<float> whiteBounds (int m, float w) const;

        juce::Rectangle<float> blackBounds (int m, float w) const;

        bool isDown (int m) const  { return (down[(size_t) (m >> 6)] >> (m & 63)) & 1; }

        int noteAt (juce::Point<float> p) const;

        juce::Rectangle<int> keys;
        std::array<std::uint64_t, 2> down {};
        bool switchOn = false, pedalDown = false;
        int voiceCount = 0;
    };

    void timerCallback() override;

    te::SafeSelectable<te::Plugin> plugin;
    PresetBar presetBar;
    KnobPage page;
    Keyboard keyboard;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PianoEditor)
};

} // namespace carve::app

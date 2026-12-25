#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_audio_utils/juce_audio_utils.h>

#include "AccentSettings.h"
#include "GeneratorWindowSettings.h"
#include "LanguageSettings.h"
#include "MidiInputs.h"
#include "UpdateChecker.h"
#include "UpdateSettings.h"
#include "WindowTabsSettings.h"

namespace carve::app
{

// The app's settings: the language it speaks, its accent colour, how the
// Generator window lays itself out, where the sound comes out, and which MIDI keyboards it listens
// to.
//
// The language is kept in the app's settings file (AppSettings.h) and read at the next
// launch (see LanguageSettings.h); onRestart, when given, restarts the app
// for it. The two device lists are the app's own (AudioDevices.h) -- the
// audio half is JUCE's device selector pointed at the app's AudioDeviceManager,
// whose every change AudioDevices saves, and the MIDI half switches
// MidiInputs on and off. There is nothing to apply and nothing to remember
// here: every control writes through to the thing it names.
//
// The audio selector is built with no input channels at all, and that is not a
// simplification: opening an audio input is what this app deliberately does
// not do (see AudioDevices.cpp and docs/DEVELOPMENT.md about JUCE 8.0.6 and CoreAudio). MIDI
// input is a different driver and is offered in full.
//
// Sized to its content -- put it in a window of preferredWidth x preferredHeight,
// and in something that scrolls where it would get less than minimumHeight.
class SettingsComponent : public juce::Component,
                          private juce::ChangeListener
{
public:
    SettingsComponent (juce::AudioDeviceManager&, MidiInputs&, std::function<void()> onRestart);
    ~SettingsComponent() override;

    static constexpr int preferredWidth = 560;
    // Below the device lists: the sections at the top, each with the gap and
    // line under it. Updates only in a build that checks for them, Windows only
    // on a touch screen (a phone has the room for it and leaves it out).
    static constexpr int sectionsHeight = LanguageSettings::preferredHeight + 21
                                        + AccentSettings::preferredHeight + 21
                                        + GeneratorWindowSettings::preferredHeight + 21
                                        + (isTouchUi ? WindowTabsSettings::preferredHeight + 21 : 0)
                                        + (updates::available ? UpdateSettings::preferredHeight + 21 : 0);
    static constexpr int loadToggleHeight = 26;   // under the audio device, and the line under that
    static constexpr int preferredHeight = 411 + loadToggleHeight + sectionsHeight;
    static constexpr int minimumHeight = 391 + loadToggleHeight + sectionsHeight;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // The MIDI inputs changed under us: a keyboard was plugged in or pulled
    // out.
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    void rebuildMidiInputs();

    MidiInputs& midi;

    LanguageSettings language;
    AccentSettings accentSettings;
    GeneratorWindowSettings generatorWindow;
    WindowTabsSettings windowTabsSettings;
    UpdateSettings updateSettings;
    juce::Label audioLabel, midiLabel, midiHintLabel;
    std::unique_ptr<juce::AudioDeviceSelectorComponent> audioSelector;
    juce::ToggleButton loadToggle;

    // One row per physical MIDI input. Held in their own component so the list
    // can scroll when the machine has more of them than there is room for.
    struct MidiRow
    {
        juce::String identifier;
        std::unique_ptr<juce::ToggleButton> button;
    };

    juce::Component midiList;
    juce::Viewport midiViewport;
    std::vector<MidiRow> midiRows;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SettingsComponent)
};

} // namespace carve::app

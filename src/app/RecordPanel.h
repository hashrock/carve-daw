#pragma once

#include <functional>
#include <memory>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchUi.h"

namespace carve::app
{

// What an audio track is recorded from, over its strip in the details: the
// input, mono or stereo, how loud it comes in, and how far a take is moved.
// The record button in the transport bar does the recording.
//
// The input is open only while Level is on or a take is running, so the
// system's microphone light is never on for a track that is merely selected.
class RecordPanel : public juce::Component
{
public:
    // The app's side of it; the playground has one of its own.
    struct Source
    {
        // Empty where the system chooses (iPhone, iPad): inputName says which.
        std::function<juce::StringArray()> inputNames;
        std::function<juce::String()> inputName;             // the one recorded from
        std::function<juce::String()> chosenInput;           // empty: the system's choice
        std::function<void (const juce::String&)> chooseInput;
        std::function<int()> channels;
        std::function<void (int)> setChannels;
        std::function<double()> offsetMs;
        std::function<void (double)> setOffsetMs;
        std::function<bool()> countIn;
        std::function<void (bool)> setCountIn;
        std::function<bool()> metronome;
        std::function<void (bool)> setMetronome;
        std::function<bool()> isListening;
        std::function<void (bool)> setListening;
        std::function<bool()> isInputOpen;
        std::function<float (int channel)> takePeak;
    };

    RecordPanel();
    ~RecordPanel() override;

    void setSource (Source);
    // The source has changed: another input, listening or not.
    void refresh();
    // Once a display tick while in sight.
    void tick();

    static constexpr int preferredHeight = forTouch (182, 288);

    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override  { refresh(); }

private:
    class Meter;

    void showInputs();

    Source source;
    juce::Label title, input, timing;
    juce::TextButton chooser, mono, stereo, level, countIn, metronome;
    juce::Slider offset;
    std::unique_ptr<Meter> meter;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RecordPanel)
};

} // namespace carve::app

#pragma once

#include <memory>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>

namespace carve::app
{

// The MIDI keyboards plugged into the machine, each with the keyboard state
// what it plays is kept in. MidiInputController listens to those states; the
// settings window switches inputs on and off.
//
// Every input is on unless the user switched it off: a keyboard just plugged
// in plays without a trip to the settings, and one switched off stays off,
// across launches and unplugging. So what is kept is the names of the ones
// that are off (by name rather than by the system's identifier, which some
// drivers hand out afresh on every launch).
//
// Opened through the app's AudioDeviceManager, whose MIDI callbacks run on the
// driver's thread: a keyboard state is told there, and its listeners hear it
// on that thread, the same as tracktion's MIDI inputs did.
class MidiInputs : public juce::ChangeBroadcaster
{
public:
    // One device. Held by shared_ptr so a listener can outlive it in the list.
    struct Input final : juce::MidiInputCallback
    {
        juce::MidiDeviceInfo info;
        juce::MidiKeyboardState keyboardState;
        bool enabled = false;

        void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message) override
        {
            keyboardState.processNextMidiEvent (message);
        }
    };

    // The settings file keeps the inputs switched off under offKey. Neither
    // is owned; both must outlive this.
    MidiInputs (juce::AudioDeviceManager&, juce::PropertiesFile&);
    ~MidiInputs() override;

    static constexpr const char* offKey = "midiInputsOff";

    // Every input plugged in, in the order the system lists them.
    const std::vector<std::shared_ptr<Input>>& getInputs() const  { return inputs; }

    // Switches the input on or off, and remembers it. Broadcasts a change.
    void setEnabled (const juce::String& identifier, bool shouldBeEnabled);

    // Reads the system's list again. Called when it changes; public for
    // whoever knows it has.
    void refresh();

private:
    juce::AudioDeviceManager& devices;
    juce::PropertiesFile& settings;
    std::vector<std::shared_ptr<Input>> inputs;
    juce::MidiDeviceListConnection listConnection;

    void open (Input&);
    void close (Input&);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiInputs)
};

} // namespace carve::app

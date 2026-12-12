#include "MidiInputs.h"

#include <algorithm>

namespace carve::app
{

MidiInputs::MidiInputs (juce::AudioDeviceManager& devicesToUse, juce::PropertiesFile& settingsToUse)
    : devices (devicesToUse), settings (settingsToUse)
{
    refresh();
    listConnection = juce::MidiDeviceListConnection::make ([this] { refresh(); });
}

MidiInputs::~MidiInputs()
{
    listConnection.reset();

    for (auto& input : inputs)
        close (*input);
}

void MidiInputs::open (Input& input)
{
    devices.setMidiInputDeviceEnabled (input.info.identifier, true);
    devices.addMidiInputDeviceCallback (input.info.identifier, &input);
}

void MidiInputs::close (Input& input)
{
    // Once this returns the driver's thread is not in the callback and will
    // not be again, so the input can go.
    devices.removeMidiInputDeviceCallback (input.info.identifier, &input);
    devices.setMidiInputDeviceEnabled (input.info.identifier, false);
}

void MidiInputs::refresh()
{
    const auto off = juce::StringArray::fromLines (settings.getValue (offKey));

    std::vector<std::shared_ptr<Input>> now;

    for (const auto& info : juce::MidiInput::getAvailableDevices())
    {
        auto existing = std::find_if (inputs.begin(), inputs.end(), [&] (const std::shared_ptr<Input>& i)
        {
            return i->info.identifier == info.identifier;
        });

        auto input = existing != inputs.end() ? *existing : std::make_shared<Input>();
        input->info = info;

        const bool wanted = ! off.contains (info.name);

        if (wanted && ! input->enabled)
            open (*input);
        else if (! wanted && input->enabled)
            close (*input);

        input->enabled = wanted;
        now.push_back (std::move (input));
    }

    // Unplugged: let go of the driver. A listener still holding the input
    // keeps its keyboard state, which will hear nothing more.
    for (auto& input : inputs)
    {
        if (std::find (now.begin(), now.end(), input) == now.end() && input->enabled)
        {
            close (*input);
            input->enabled = false;
        }
    }

    inputs = std::move (now);
    sendChangeMessage();
}

void MidiInputs::setEnabled (const juce::String& identifier, bool shouldBeEnabled)
{
    auto input = std::find_if (inputs.begin(), inputs.end(), [&] (const std::shared_ptr<Input>& i)
    {
        return i->info.identifier == identifier;
    });

    if (input == inputs.end())
        return;

    auto off = juce::StringArray::fromLines (settings.getValue (offKey));
    off.removeEmptyStrings();

    if (shouldBeEnabled)
        off.removeString ((*input)->info.name);
    else
        off.addIfNotAlreadyThere ((*input)->info.name);

    settings.setValue (offKey, off.joinIntoString ("\n"));
    refresh();
}

} // namespace carve::app

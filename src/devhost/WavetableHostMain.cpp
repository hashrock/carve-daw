// carve-wavetable-host: the Wavetable synth's editor and kernel in a window of
// their own, playing through the audio device, from a MIDI keyboard or the one
// on screen. No engine, no song: for working on the sound or the editor
// without building the rest of Carve. See docs/kernels.md.
//
//   carve-wavetable-host [state.xml]
//
// Load and Save read and write the synth's state as XML, the same as a
// song's <PLUGIN type="carveWavetable"> element, so a sound goes from here to
// the app (and to carve-wavetable-render) and back.

#include <juce_audio_utils/juce_audio_utils.h>

#include "StandaloneWavetable.h"
#include "app/Fonts.h"
#include "app/WavetableEditor.h"

namespace carve::devhost
{

class HostComponent : public juce::Component,
                      private juce::AudioIODeviceCallback,
                      private juce::Timer
{
public:
    explicit HostComponent (const juce::File& stateFile)
    {
        if (stateFile.existsAsFile())
            load (stateFile);

        editor = std::make_unique<app::WavetableEditor> (synth.createControls());
        addAndMakeVisible (*editor);

        for (auto* b : { &loadButton, &saveButton, &audioButton })
            addAndMakeVisible (*b);

        loadButton.onClick = [this] { choose (true); };
        saveButton.onClick = [this] { choose (false); };
        audioButton.onClick = [this] { showAudioSettings(); };

        status.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        addAndMakeVisible (status);

        keyboard.setKeyWidth (18.0f);
        keyboard.setLowestVisibleKey (36);
        addAndMakeVisible (keyboard);

        deviceManager.initialiseWithDefaultDevices (0, 2);

        for (const auto& input : juce::MidiInput::getAvailableDevices())
            deviceManager.setMidiInputDeviceEnabled (input.identifier, true);

        deviceManager.addMidiInputDeviceCallback ({}, &midiCollector);
        deviceManager.addAudioCallback (this);

        setSize (editor->getWidth(), barHeight + editor->getHeight() + keyboardHeight);
        startTimerHz (10);
    }

    ~HostComponent() override
    {
        deviceManager.removeAudioCallback (this);
        deviceManager.removeMidiInputDeviceCallback ({}, &midiCollector);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1b1b20));
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto bar = area.removeFromTop (barHeight).reduced (6, 4);

        for (auto* b : { &loadButton, &saveButton, &audioButton })
        {
            b->setBounds (bar.removeFromLeft (70));
            bar.removeFromLeft (6);
        }

        status.setBounds (bar);
        keyboard.setBounds (area.removeFromBottom (keyboardHeight));
        editor->setBounds (area);
    }

private:
    static constexpr int barHeight = 32, keyboardHeight = 72;

    //==============================================================================
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override
    {
        synth.prepare (device->getCurrentSampleRate());
        midiCollector.reset (device->getCurrentSampleRate());
    }

    void audioDeviceStopped() override {}

    void audioDeviceIOCallbackWithContext (const float* const*, int,
                                           float* const* outputs, int numOutputs, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override
    {
        juce::MidiBuffer midi;
        midiCollector.removeNextBlockOfMessages (midi, numSamples);
        keyboardState.processNextMidiBuffer (midi, 0, numSamples, true);

        if (numOutputs == 0)
            return;

        synth.process (outputs[0], numOutputs > 1 ? outputs[1] : nullptr, numSamples, midi);

        for (int ch = 2; ch < numOutputs; ++ch)
            juce::FloatVectorOperations::clear (outputs[ch], numSamples);
    }

    //==============================================================================
    void timerCallback() override
    {
        auto* device = deviceManager.getCurrentAudioDevice();
        status.setText ((file != juce::File() ? file.getFileName() + "   " : juce::String())
                            + (device != nullptr ? device->getName() + juce::String::formatted ("  %.0f Hz  ", device->getCurrentSampleRate())
                                                 : juce::String ("no audio device  "))
                            + juce::String (synth.getVoiceCount()) + " voices",
                        juce::dontSendNotification);
    }

    void load (const juce::File& f)
    {
        if (auto xml = juce::parseXML (f))
        {
            synth.loadState (juce::ValueTree::fromXml (*xml));
            file = f;
        }
    }

    void choose (bool loading)
    {
        chooser = std::make_unique<juce::FileChooser> (loading ? "Load a Wavetable state" : "Save the Wavetable state",
                                                       file != juce::File() ? file : juce::File::getCurrentWorkingDirectory(), "*.xml");
        const auto flags = loading ? juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                   : juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting;

        chooser->launchAsync (flags, [this, loading] (const juce::FileChooser& fc)
        {
            const auto result = fc.getResult();

            if (result == juce::File())
                return;

            if (loading)
                load (result);
            else if (auto xml = synth.getState().createXml(); xml != nullptr && xml->writeTo (result))
                file = result;
        });
    }

    void showAudioSettings()
    {
        auto selector = std::make_unique<juce::AudioDeviceSelectorComponent> (deviceManager, 0, 0, 2, 2, true, false, true, false);
        selector->setSize (500, 400);

        juce::DialogWindow::LaunchOptions options;
        options.content.setOwned (selector.release());
        options.dialogTitle = "Audio and MIDI";
        options.dialogBackgroundColour = juce::Colour (0xff232327);
        options.useNativeTitleBar = true;
        options.resizable = false;
        options.launchAsync();
    }

    StandaloneWavetable synth;
    std::unique_ptr<app::WavetableEditor> editor;

    juce::AudioDeviceManager deviceManager;
    juce::MidiMessageCollector midiCollector;
    juce::MidiKeyboardState keyboardState;
    juce::MidiKeyboardComponent keyboard { keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard };

    juce::TextButton loadButton { "Load..." }, saveButton { "Save..." }, audioButton { "Audio..." };
    juce::Label status;
    juce::File file;
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
class HostWindow : public juce::DocumentWindow
{
public:
    HostWindow() : juce::DocumentWindow ("Wavetable (carve-wavetable-host)", juce::Colour (0xff1b1b20), allButtons) {}

    void closeButtonPressed() override  { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
};

class HostApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override     { return "carve-wavetable-host"; }
    const juce::String getApplicationVersion() override  { return "0"; }
    bool moreThanOneInstanceAllowed() override           { return true; }

    void initialise (const juce::String& commandLine) override
    {
        const auto argument = commandLine.unquoted().trim();
        const auto stateFile = argument.isNotEmpty() ? juce::File::getCurrentWorkingDirectory().getChildFile (argument) : juce::File();

        // The app's look, fonts included: the editor's knobs and sections
        // size themselves by it.
        juce::Desktop::getInstance().setDefaultLookAndFeel (&lookAndFeel);

        window = std::make_unique<HostWindow>();
        window->setUsingNativeTitleBar (true);
        window->setContentOwned (new HostComponent (stateFile), true);
        window->setResizable (true, false);
        window->centreWithSize (window->getWidth(), window->getHeight());
        window->setVisible (true);
    }

    void shutdown() override
    {
        window = nullptr;
        juce::Desktop::getInstance().setDefaultLookAndFeel (nullptr);
    }
    void systemRequestedQuit() override  { quit(); }

private:
    app::CarveLookAndFeel lookAndFeel;
    std::unique_ptr<HostWindow> window;
};

} // namespace carve::devhost

START_JUCE_APPLICATION (carve::devhost::HostApplication)

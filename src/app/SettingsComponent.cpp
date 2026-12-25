#include "SettingsComponent.h"
#include "AppSettings.h"
#include "AudioLoadView.h"
#include "Fonts.h"
#include "GeneratorSplit.h"
#include "PhoneScreen.h"
#include "TouchMetrics.h"

namespace carve::app
{

namespace
{
    const juce::Colour backgroundColour { 0xff232327 };
    const juce::Colour textColour { 0xffd8d8dc };
    const juce::Colour dimTextColour { 0xff9a9aa4 };

    constexpr int midiRowHeight = 24;

    void styleLabel (juce::Label& label, juce::Colour colour, float height)
    {
        label.setFont (uiFont (height));
        label.setColour (juce::Label::textColourId, colour);
    }
} // namespace

SettingsComponent::SettingsComponent (juce::AudioDeviceManager& deviceManager, MidiInputs& midiInputs,
                                      std::function<void()> onRestart)
    : midi (midiInputs),
      language (localisation::choiceFromSetting (AppSettings::get()
                                                     .getValue (localisation::languageSettingKey)),
                [] (localisation::Choice choice)
                {
                    // Written now rather than in two seconds' time: the
                    // restart button may be the next thing pressed.
                    auto& settings = AppSettings::get();
                    settings.setValue (localisation::languageSettingKey, localisation::settingValue (choice));
                    settings.saveIfNeeded();
                },
                std::move (onRestart)),
      accentSettings (palette::accent(),
                      [] (juce::Colour colour)
                      {
                          setAccent (colour);

                          // Not saved here: the picker calls this all the way
                          // through a drag, and the file saves itself soon after.
                          auto& settings = AppSettings::get();

                          if (const auto value = accentSettingValue (colour); value.isNotEmpty())
                              settings.setValue (accentSettingKey, value);
                          else
                              settings.removeValue (accentSettingKey);
                      }),
      generatorWindow (AppSettings::get().getBoolValue (generatorSplitSettingKey, false),
                       [] (bool split)
                       {
                           // An open Generator window hears this through
                           // the settings file and lays itself out again.
                           AppSettings::get().setValue (generatorSplitSettingKey, split);
                       }),
      windowTabsSettings (AppSettings::get().getBoolValue (windowsInTabsSettingKey, false),
                          [] (bool inTabs) { AppSettings::get().setValue (windowsInTabsSettingKey, inTabs); }),
      updateSettings (AppSettings::get().getBoolValue (updates::automaticKey, false),
                      [] (bool automatic)
                      {
                          // Also the answer to the question asked at first
                          // launch, so that is not asked after this.
                          auto& settings = AppSettings::get();
                          settings.setValue (updates::automaticKey, automatic);
                          settings.saveIfNeeded();
                      })
{
    // No heading: the window is called Settings, and saying it twice in the
    // same 20 pixels is not saying it twice as clearly.
    styleLabel (audioLabel, textColour, fonts::normal);
    audioLabel.setText (TRANS ("Audio output"), juce::dontSendNotification);

    styleLabel (midiLabel, textColour, fonts::normal);
    midiLabel.setText (TRANS ("MIDI input"), juce::dontSendNotification);

    styleLabel (midiHintLabel, dimTextColour, fonts::small);
    midiHintLabel.setText (TRANS ("What a keyboard plays goes to the selected generator, "
                                  "and to the record button."),
                           juce::dontSendNotification);

    // No inputs: 0 in, 1-2 out, no MIDI options (they are below, and JUCE's
    // are about recording into the device manager rather than about this app).
    audioSelector = std::make_unique<juce::AudioDeviceSelectorComponent> (
        deviceManager,
        0, 0,     // input channels: none (RecordPanel chooses that one)
        1, 2,     // output channels
        false,    // no MIDI input list of its own
        false,    // no MIDI output selector
        true,     // stereo pairs
        false);   // no "advanced" disclosure -- the buffer size is not advanced

    // The main window listens to the settings file, and shows it at once.
    loadToggle.setButtonText (TRANS ("Show the CPU load at the top of the window"));
    loadToggle.setColour (juce::ToggleButton::textColourId, textColour);
    loadToggle.setToggleState (AppSettings::get().getBoolValue (showAudioLoadSettingKey, false), juce::dontSendNotification);
    loadToggle.onClick = [this] { AppSettings::get().setValue (showAudioLoadSettingKey, loadToggle.getToggleState()); };

    midiViewport.setViewedComponent (&midiList, false);
    midiViewport.setScrollBarsShown (true, false);

    for (auto* c : std::initializer_list<juce::Component*> {
             &language, &accentSettings, &generatorWindow, &audioLabel, &midiLabel, &midiHintLabel, &midiViewport, &loadToggle })
        addAndMakeVisible (c);

    addChildComponent (windowTabsSettings);

    if constexpr (updates::available)
        addAndMakeVisible (updateSettings);

    addAndMakeVisible (*audioSelector);

    midi.addChangeListener (this);
    rebuildMidiInputs();

    setSize (preferredWidth, preferredHeight);
}

SettingsComponent::~SettingsComponent()
{
    midi.removeChangeListener (this);
}

void SettingsComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    rebuildMidiInputs();
}

void SettingsComponent::rebuildMidiInputs()
{
    const auto& inputs = midi.getInputs();

    // The same devices in the same order: leave the buttons alone rather than
    // rebuilding them under the pointer.
    bool sameList = inputs.size() == midiRows.size();

    for (size_t i = 0; sameList && i < inputs.size(); ++i)
        sameList = midiRows[i].identifier == inputs[i]->info.identifier;

    if (sameList)
    {
        for (size_t i = 0; i < inputs.size(); ++i)
            midiRows[i].button->setToggleState (inputs[i]->enabled, juce::dontSendNotification);

        return;
    }

    midiRows.clear();

    for (const auto& input : inputs)
    {
        MidiRow row;
        row.identifier = input->info.identifier;
        row.button = std::make_unique<juce::ToggleButton> (input->info.name);
        row.button->setToggleState (input->enabled, juce::dontSendNotification);
        row.button->setColour (juce::ToggleButton::textColourId, textColour);

        // By identifier: the device this row named may be unplugged by the
        // time the button is clicked, and then the click does nothing.
        row.button->onClick = [&inputsToSwitch = midi, identifier = row.identifier, button = row.button.get()]
        {
            inputsToSwitch.setEnabled (identifier, button->getToggleState());
        };

        midiList.addAndMakeVisible (*row.button);
        midiRows.push_back (std::move (row));
    }

    resized();
}

void SettingsComponent::paint (juce::Graphics& g)
{
    g.fillAll (backgroundColour);

    // An empty list with nothing said about it reads as a list that has not
    // loaded yet.
    if (midiRows.empty())
    {
        g.setColour (dimTextColour);
        g.setFont (uiFont (fonts::small));
        g.drawText (TRANS ("No MIDI inputs found"), midiViewport.getBounds(),
                    juce::Justification::centredLeft);
    }

    g.setColour (juce::Colour (0xff3a3a40));

    // The line above the MIDI half, where resized() leaves room for it.
    g.drawHorizontalLine (loadToggle.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);

    // And the one under the language, where resized() leaves room for it.
    g.drawHorizontalLine (language.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);
    g.drawHorizontalLine (accentSettings.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);
    g.drawHorizontalLine (generatorWindow.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);

    if (windowTabsSettings.isVisible())
        g.drawHorizontalLine (windowTabsSettings.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);

    if (updateSettings.isVisible())
        g.drawHorizontalLine (updateSettings.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);
}

void SettingsComponent::resized()
{
    auto area = getLocalBounds().reduced (14, 12);

    language.setBounds (area.removeFromTop (LanguageSettings::preferredHeight));
    area.removeFromTop (21);
    accentSettings.setBounds (area.removeFromTop (AccentSettings::preferredHeight));
    area.removeFromTop (21);
    generatorWindow.setBounds (area.removeFromTop (GeneratorWindowSettings::preferredHeight));
    area.removeFromTop (21);

    windowTabsSettings.setVisible (isTouchUi && phoneWindow() == nullptr);

    if (windowTabsSettings.isVisible())
    {
        windowTabsSettings.setBounds (area.removeFromTop (WindowTabsSettings::preferredHeight));
        area.removeFromTop (21);
    }

    if constexpr (updates::available)
    {
        updateSettings.setBounds (area.removeFromTop (UpdateSettings::preferredHeight));
        area.removeFromTop (21);
    }

    // The MIDI half takes what it needs from the bottom; the audio selector
    // gets the rest, because it is the half with a table in it.
    const auto listHeight = juce::jlimit (midiRowHeight, 5 * midiRowHeight,
                                          juce::jmax (1, (int) midiRows.size()) * midiRowHeight);

    auto midiArea = area.removeFromBottom (listHeight + 18 + 18 + 12);
    midiLabel.setBounds (midiArea.removeFromTop (18));
    midiHintLabel.setBounds (midiArea.removeFromTop (18));
    midiArea.removeFromTop (6);
    midiViewport.setBounds (midiArea.removeFromTop (listHeight));

    midiList.setSize (midiViewport.getMaximumVisibleWidth(),
                      juce::jmax (listHeight, (int) midiRows.size() * midiRowHeight));

    for (size_t i = 0; i < midiRows.size(); ++i)
        midiRows[i].button->setBounds (0, (int) i * midiRowHeight, midiList.getWidth(), midiRowHeight);

    area.removeFromBottom (21);
    loadToggle.setBounds (area.removeFromBottom (loadToggleHeight));
    audioLabel.setBounds (area.removeFromTop (18));
    area.removeFromTop (4);
    audioSelector->setBounds (area);
}

} // namespace carve::app

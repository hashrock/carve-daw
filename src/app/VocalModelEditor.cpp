#include "VocalModelEditor.h"

namespace carve::app
{

VocalModelEditor::VocalModelEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::bar)
{
    auto& singer = edited();
    auto isAlive = [this] { return isPluginAlive(); };
    using S = KnobSize;

    auto knob = [&isAlive] (plugins::ParameterPtr parameter, const juce::String& name, KnobSize size)
    {
        return std::make_unique<ParameterKnob> (*parameter, name, size, isAlive);
    };

    {
        auto& s = page.add (std::make_unique<KnobSection> ("Body"));
        s.addKnob (knob (singer.tractLength, "Tract", S::large));
        s.addKnob (knob (singer.fold, "Folds", S::medium));
        s.addKnob (knob (singer.resonance, "Resonance", S::medium));
    }
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Folds & Breath"));
        s.addKnob (knob (singer.breath, "Breath", S::large));
        s.addKnob (knob (singer.press, "Press", S::medium));
        s.addKnob (knob (singer.registerMix, "Register", S::medium));
        s.addKnob (knob (singer.jitter, "Jitter", S::small));
        s.addKnob (knob (singer.shimmer, "Shimmer", S::small));
    }
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Throat"));
        s.addKnob (knob (singer.throat, "Width", S::medium));
        s.addKnob (knob (singer.pharynx, "Length", S::medium));
        s.addKnob (knob (singer.twang, "Twang", S::medium));
    }
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Nose"));
        s.addKnob (knob (singer.nasal, "Nasal", S::medium));
    }

    page.newRow();

    {
        auto& s = page.add (std::make_unique<KnobSection> ("Mouth"));
        s.addKnob (knob (singer.clarity, "Clarity", S::medium));
    }
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Singing"));
        s.addKnob (knob (singer.strength, "Expression", S::large));
        s.addKnob (knob (singer.speed, "Speed", S::medium));
        s.addKnob (knob (singer.vibrato, "Vibrato", S::medium));
        s.addKnob (knob (singer.vibratoRate, "Vib Rate", S::small));
        s.addKnob (knob (singer.drift, "Drift", S::small));
    }
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Mic & Room"));
        s.addKnob (knob (singer.brightness, "Bright", S::medium));
        s.addKnob (knob (singer.body, "Body", S::small));
        s.addKnob (knob (singer.ring, "Ring", S::small));
        s.addKnob (knob (singer.air, "Air", S::small));
        s.addKnob (knob (singer.reverb, "Room", S::medium));
        s.addKnob (knob (singer.volume, "Volume", S::large));
    }

    addAndMakeVisible (page);

    auto setUpLabel = [this] (juce::Label& label, const juce::String& text)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (uiFont (fonts::small));
        label.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        addAndMakeVisible (label);
    };

    setUpLabel (characterLabel, "Character");
    setUpLabel (vowelLabel, "Vowels");
    setUpLabel (lyricLabel, "Keys sing");

    for (int i = 0; i < voice::vocal::numCharacters; ++i)
        characterBox.addItem (voice::vocal::getCharacter (i).name, i + 1);

    characterBox.setTextWhenNothingSelected ("(edited)");
    characterBox.setWantsKeyboardFocus (false);
    characterBox.onChange = [this]
    {
        if (refreshing)
            return;

        if (auto* target = getPlugin())
            if (const int index = characterBox.getSelectedItemIndex(); index >= 0)
                target->applyCharacter (index);
    };
    addAndMakeVisible (characterBox);

    for (int i = 0; i < voice::vocal::numVowelPresets; ++i)
        vowelBox.addItem (voice::vocal::getVowelPreset (i).name, i + 1);

    vowelBox.setWantsKeyboardFocus (false);
    vowelBox.onChange = [this]
    {
        if (refreshing)
            return;

        if (auto* target = getPlugin())
        {
            auto& parameter = *target->vowelPreset;
            parameter.parameterChangeGestureBegin();
            parameter.setParameter ((float) juce::jmax (0, vowelBox.getSelectedItemIndex()), juce::sendNotification);
            parameter.parameterChangeGestureEnd();
        }
    };
    addAndMakeVisible (vowelBox);

    lyricEditor.setFont (uiFont (fonts::small));
    lyricEditor.setTextToShowWhenEmpty (model::Note::getDefaultLyric(), juce::Colour (0xff6e6e78));
    lyricEditor.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff1c1c20));
    lyricEditor.setColour (juce::TextEditor::outlineColourId, juce::Colour (0xff3a3a42));
    lyricEditor.setIndents (4, 0);
    lyricEditor.setJustification (juce::Justification::centredLeft);
    lyricEditor.setTooltip (TRANS ("What a key on a MIDI keyboard (or a preview in the piano roll) sings: "
                                  "kana or romaji, a mora per key press, round and round"));
    lyricEditor.setText (singer.getLiveLyric(), juce::dontSendNotification);
    lyricEditor.onReturnKey = [this] { commitLyric(); unfocusAllComponents(); };
    lyricEditor.onEscapeKey = [this]
    {
        if (auto* target = getPlugin())
            lyricEditor.setText (target->getLiveLyric(), juce::dontSendNotification);

        unfocusAllComponents();
    };
    lyricEditor.onFocusLost = [this] { commitLyric(); };
    addAndMakeVisible (lyricEditor);

    hint.setText (TRANS ("Lyrics: double-click a note in the Piano Roll and type kana or romaji (Tab moves on). "
                        "A note without one sings <lyric>.").replace ("<lyric>", model::Note::getDefaultLyric()),
                  juce::dontSendNotification);
    hint.setFont (uiFont (fonts::small));
    hint.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    addAndMakeVisible (hint);

    status.setFont (uiFont (fonts::small));
    status.setJustificationType (juce::Justification::centredRight);
    status.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    addAndMakeVisible (status);

    setSize (juce::jmax (minWidth, page.getPreferredWidth()),
             PresetBar::height + stripHeight + page.getPreferredHeight() + hintHeight);

    refreshControls();
    startPolling (30);
}

void VocalModelEditor::resized()
{
    auto area = getLocalBounds();
    layOutPresetBar (area);

    auto strip = area.removeFromTop (stripHeight).reduced (margin, 4);
    auto place = [&strip] (juce::Component& c, int width)
    {
        c.setBounds (strip.removeFromLeft (width));
        strip.removeFromLeft (6);
    };

    place (characterLabel, 64);
    place (characterBox, 120);
    place (vowelLabel, 50);
    place (vowelBox, 100);
    place (lyricLabel, 66);
    place (lyricEditor, 140);
    status.setBounds (strip);

    page.setBounds (area.removeFromTop (page.getPreferredHeight()));
    hint.setBounds (area.reduced (margin, 0));
}

void VocalModelEditor::commitLyric()
{
    if (auto* singer = getPlugin())
        if (lyricEditor.getText().trim() != singer->getLiveLyric())
            singer->writeSetting ("liveLyric", lyricEditor.getText().trim(), "Lyric");   // an edit of the song
}

void VocalModelEditor::refreshControls()
{
    auto* singer = getPlugin();

    if (singer == nullptr)
        return;

    const juce::ScopedValueSetter<bool> svs (refreshing, true);
    const int character = singer->findCurrentCharacter();

    if (character != characterBox.getSelectedItemIndex())
    {
        if (character >= 0)
            characterBox.setSelectedItemIndex (character, juce::dontSendNotification);
        else
            characterBox.setSelectedId (0, juce::dontSendNotification);
    }

    const int vowels = juce::roundToInt (singer->vowelPreset->getCurrentValue());

    if (vowels != vowelBox.getSelectedItemIndex())
        vowelBox.setSelectedItemIndex (vowels, juce::dontSendNotification);

    if (! lyricEditor.hasKeyboardFocus (true) && lyricEditor.getText() != singer->getLiveLyric())
        lyricEditor.setText (singer->getLiveLyric(), juce::dontSendNotification);

    const auto hz = singer->getSungHz();
    status.setText (hz > 0.0f ? "Singing " + juce::MidiMessage::getMidiNoteName (
                                    juce::roundToInt (69.0 + 12.0 * std::log2 ((double) hz / 440.0)), true, true, 4)
                                  + "  (" + juce::String (hz, 1) + " Hz)"
                              : juce::String ("Silent"),
                    juce::dontSendNotification);
}

void VocalModelEditor::refreshFromPlugin (Plugin&)
{
    page.refresh();
    refreshControls();
}

} // namespace carve::app

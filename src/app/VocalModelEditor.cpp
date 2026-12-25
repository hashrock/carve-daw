#include "VocalModelEditor.h"
#include "TouchMetrics.h"

namespace carve::app
{

VocalModelEditor::VocalModelEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::bar),
      page (plugins::VocalModelKernel::editorLayout,
            std::make_shared<EngineLayoutParameters> ([this] (int index) -> plugins::Parameter&
                                                      { return edited().getParameter ((size_t) index); },
                                                      [this] { return isPluginAlive(); }))
{
    auto& singer = edited();

    addAndMakeVisible (page);

    auto setUpLabel = [this] (juce::Label& label, const juce::String& text)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (uiFont (fonts::small));
        label.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        addAndMakeVisible (label);
    };

    setUpLabel (characterLabel, "Character");
    setUpLabel (lyricLabel, "Keys sing");

    for (int i = 0; i < voice::vocal::numCharacters; ++i)
        characterBox.addItem (voice::vocal::getCharacter (i).name, i + 1);

    characterBox.setTextWhenNothingSelected ("(edited)");
    characterBox.setWantsKeyboardFocus (false);
    characterBox.onChange = [this]
    {
        if (refreshing)
            return;

        if (auto* vocal = getPlugin())
            if (const int index = characterBox.getSelectedItemIndex(); index >= 0)
                vocal->applyCharacter (index);
    };
    addAndMakeVisible (characterBox);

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
        if (auto* vocal = getPlugin())
            lyricEditor.setText (vocal->getLiveLyric(), juce::dontSendNotification);

        unfocusAllComponents();
    };
    lyricEditor.onFocusLost = [this] { commitLyric(); };
    addAndMakeVisible (lyricEditor);

    hint.setText ((isTouchUi ? TRANS ("Lyrics: double tap a note in the Piano Roll and type kana or romaji. "
                                      "A note without one sings <lyric>.")
                             : TRANS ("Lyrics: double-click a note in the Piano Roll and type kana or romaji (Tab moves on). "
                                      "A note without one sings <lyric>.")).replace ("<lyric>", model::Note::getDefaultLyric()),
                  juce::dontSendNotification);
    hint.setFont (uiFont (fonts::small));
    hint.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    addAndMakeVisible (hint);

    status.setFont (uiFont (fonts::small));
    status.setJustificationType (juce::Justification::centredRight);
    status.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    addAndMakeVisible (status);

    setNaturalSize (juce::jmax (minWidth, page.getPreferredWidth()),
                    PresetBar::height + stripHeight + page.getPreferredHeight() + hintHeight);

    refreshControls();
    startPolling (30);
}

int VocalModelEditor::getFoldedHeight (int width) const
{
    return PresetBar::height + stripHeight * 3 + page.getHeightFor (width) + hintHeight * 2;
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

    // A line each where they do not fit in one.
    auto nextLine = [this, &strip, &area]
    {
        if (isFolded())
            strip = area.removeFromTop (stripHeight).reduced (margin, 4);
    };

    place (characterLabel, 64);
    place (characterBox, isFolded() ? strip.getWidth() : 120);
    nextLine();
    place (lyricLabel, isFolded() ? 64 : 66);
    place (lyricEditor, isFolded() ? strip.getWidth() : 140);
    nextLine();
    status.setBounds (strip);

    page.setBounds (area.removeFromTop (page.getHeightFor (getWidth())));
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

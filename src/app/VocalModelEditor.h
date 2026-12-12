#pragma once

#include <functional>
#include <memory>

#include "Fonts.h"
#include "KnobPanel.h"
#include "InstrumentEditorBase.h"
#include "PresetManager.h"
#include "model/SongModel.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

// The modelled singer's editor: its knobs, grouped by the part of the body
// they act on, as on the prototype's "voice design" panel -- the body's size,
// the folds and the breath, the throat, the nose, the mouth, how it sings,
// and the microphone and room after it. Above them, the characters (a set of
// knob positions each), the vowel shapes, and the lyric a live key sings.
//
// The words of the song are the notes' lyrics, typed in the piano roll.
class VocalModelEditor : public InstrumentEditorBase<plugins::VocalModelTarget>
{
public:
    using Plugin = plugins::VocalModelTarget;

    explicit VocalModelEditor (plugins::PluginRef);

    void resized() override;

private:
    static constexpr int minWidth = 640;
    static constexpr int stripHeight = 32;
    static constexpr int hintHeight = 24;
    static constexpr int margin = 8;

    void commitLyric();

    void refreshControls();

    void refreshFromPlugin (Plugin&) override;

    KnobPage page;
    juce::Label characterLabel, vowelLabel, lyricLabel, hint, status;
    juce::ComboBox characterBox, vowelBox;
    juce::TextEditor lyricEditor;
    bool refreshing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalModelEditor)
};

} // namespace carve::app

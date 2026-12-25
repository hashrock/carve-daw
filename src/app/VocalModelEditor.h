#pragma once

#include <functional>
#include <memory>

#include "Fonts.h"
#include "KnobPanel.h"
#include "InstrumentEditorBase.h"
#include "LayoutPage.h"
#include "PresetManager.h"
#include "model/SongModel.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

// The modelled singer's editor: its knobs, grouped by the part of the body
// they act on, built from its layout table (VocalModelKernel::editorLayout,
// which the web playground draws too). Above them, the characters (a set of
// knob positions each) and the lyric a live key sings.
//
// The words of the song are the notes' lyrics, typed in the piano roll.
class VocalModelEditor : public InstrumentEditorBase<plugins::VocalModelTarget>
{
public:
    using Plugin = plugins::VocalModelTarget;

    explicit VocalModelEditor (plugins::PluginRef);

    void resized() override;

private:
    int getFoldedHeight (int width) const override;

    static constexpr int minWidth = 640;
    static constexpr int stripHeight = 32;
    static constexpr int hintHeight = 24;
    static constexpr int margin = 8;

    void commitLyric();

    void refreshControls();

    void refreshFromPlugin (Plugin&) override;

    LayoutPage page;
    juce::Label characterLabel, lyricLabel, hint, status;
    juce::ComboBox characterBox;
    juce::TextEditor lyricEditor;
    bool refreshing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalModelEditor)
};

} // namespace carve::app

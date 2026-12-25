#pragma once

#include "KnobPanel.h"
#include "InstrumentEditorBase.h"
#include "LayoutPage.h"
#include "PresetManager.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

// The editor for the built-in drum machine: its layout table
// (DrumSynthKernel::editorLayout, one column per drum with its pad on top),
// built by a LayoutPage, with the pads lit from the synth's own voices.
//
// Small on purpose -- the synth is (see DrumSynthPlugin.h).
class DrumSynthEditor : public InstrumentEditorBase<plugins::DrumSynthTarget>
{
public:
    explicit DrumSynthEditor (plugins::PluginRef);

    void resized() override;

private:
    int getFoldedHeight (int width) const override;

    static constexpr int previewVelocity = 100;

    // How often the pads and the knobs are looked at -- the drum kit's grid
    // uses the same, so a hat roll flickers per hit on both.
    static constexpr int refreshHz = 30;

    static LayoutPage::ActivityOf activityOf (plugins::DrumSynthTarget&);

    void refreshFromPlugin (plugins::DrumSynthTarget&) override;

    LayoutPage page;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumSynthEditor)
};

} // namespace carve::app

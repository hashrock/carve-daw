#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "plugins/InstrumentTargets.h"

#include "KnobPanel.h"
#include "InstrumentEditorBase.h"
#include "LayoutPage.h"
#include "PresetManager.h"

namespace carve::app
{

// The editor for **Slate**, the built-in synth (kernels/slate): its layout
// table (Slate::editorLayout), built by a LayoutPage. The web playground
// draws the same table, so the panel and the page cannot drift apart.
//
// One panel, two bands, top to bottom by how often they are reached for:
//
//   OSC 1 | OSC 2 | FILTER | AMP | OUT     the signal path
//   VOICE | LFO                            voice handling and modulation
//
// Everything is in view at once -- dialling in a sound means moving between
// osc, filter and amp, and paging between them turned that into three views
// of one instrument. Every control is one of Slate's parameters, the choices
// (wave shapes, the filter type, LFO 1's target) included: the parameters are
// the patch, and they are the song's PLUGIN tree.
class SlateEditor : public InstrumentEditorBase<plugins::SlateTarget>
{
public:
    explicit SlateEditor (plugins::PluginRef);

    void resized() override;

private:
    int getFoldedHeight (int width) const override;

    void refreshFromPlugin (plugins::SlateTarget&) override;

    LayoutPage page;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SlateEditor)
};

} // namespace carve::app

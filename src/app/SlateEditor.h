#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include "plugins/InstrumentTargets.h"

#include "KnobPanel.h"
#include "InstrumentEditorBase.h"
#include "PresetManager.h"

namespace te = tracktion;

namespace carve::app
{

// The editor for **Slate**, the built-in synth (kernels/slate). Slate took
// over from tracktion's 4OSC, which this panel used to front, and kept its
// controls; the panel stayed as it was.
//
// One panel, two bands, top to bottom by how often they are reached for:
//
//   OSC 1 | OSC 2 | FILTER | AMP | OUT     the signal path
//   VOICE | LFO                            voice handling and modulation
//
// Within a section the knob size says the same thing: the oscillator's level,
// the filter cutoff and the output level are the big ones, the pulse width and
// the filter envelope's release are small. Everything is in view at once --
// dialling in a sound means moving between osc, filter and amp, and paging
// between them turned that into three views of one instrument.
//
// What the panel leaves out, it leaves out on purpose:
//
//   - Oscillators 3 and 4. Two are enough for the detuned-pair and
//     octave-stack sounds that are the point of having more than one, and
//     four made a panel you had to hunt through for the two anyone reaches
//     for. A preset may still use them.
//
// Every control is one of Slate's parameters, the choices (wave shapes, the
// filter type, LFO 1's target) included: the parameters are the patch, and
// EditSync copies them into the song on save.
class SlateEditor : public InstrumentEditorBase<plugins::SlateTarget>
{
public:
    explicit SlateEditor (plugins::PluginRef);

    void resized() override;

private:
    void refreshFromPlugin (plugins::SlateTarget&) override;

    KnobPage page;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SlateEditor)
};

} // namespace carve::app

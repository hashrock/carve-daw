#pragma once

#include <array>
#include <memory>

#include <juce_data_structures/juce_data_structures.h>

#include "app/WavetableControls.h"
#include "kernels/wavetable/WavetableParams.h"

// The Wavetable synth's state as a juce::ValueTree with the editor's controls
// over it, and no engine: for the UI playground's story. It plays nothing.
//
// The state is laid out as the plugin's is (kernels::wt, WavetableParams.h):
// a <PLUGIN type="carveWavetable" ...> element out of a song.
namespace carve::playground
{

namespace wt = kernels::wt;

class StandaloneWavetable : private juce::ValueTree::Listener
{
public:
    StandaloneWavetable();
    ~StandaloneWavetable() override;

    juce::ValueTree& getState()  { return state; }
    std::unique_ptr<app::WavetableControls> createControls();

    float getParameterValue (wt::Param p) const;
    void setParameterValue (wt::Param p, float value);

    std::shared_ptr<const wt::Table> getTable (int osc) const  { return tables[(size_t) (osc & 1)]; }

private:
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;

    void reloadTable (int osc);

    juce::ValueTree state;
    std::array<std::shared_ptr<const wt::Table>, 2> tables;
};

} // namespace carve::playground

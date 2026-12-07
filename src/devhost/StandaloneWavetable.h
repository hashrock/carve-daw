#pragma once

#include <memory>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_data_structures/juce_data_structures.h>

#include "app/WavetableControls.h"
#include "kernels/wavetable/WavetableEngine.h"
#include "kernels/wavetable/WavetableParams.h"

// The Wavetable synth with no engine: its state as a juce::ValueTree, the
// kernel playing it, and the editor's controls over both. For the dev hosts
// (the stand-alone app, the UI playground's story), where a sound is worked
// on without the rest of Carve built.
//
// The state is laid out as the plugin's is (kernels::wt, WavetableParams.h),
// so it loads and saves the same XML: a <PLUGIN type="carveWavetable" ...>
// element out of a song is a preset here, and the reverse.
namespace carve::devhost
{

namespace wt = kernels::wt;

class StandaloneWavetable : private juce::ValueTree::Listener
{
public:
    StandaloneWavetable();
    ~StandaloneWavetable() override;

    //==============================================================================
    // Message thread.
    juce::ValueTree& getState()  { return state; }

    // Replaces everything in the state with `other`'s; the editor, which
    // holds the same tree, follows.
    void loadState (const juce::ValueTree& other);

    std::unique_ptr<app::WavetableControls> createControls();

    float getParameterValue (wt::Param p) const;
    void setParameterValue (wt::Param p, float value);

    std::shared_ptr<const wt::Table> getTable (int osc) const  { return tables.get (osc); }

    //==============================================================================
    // Audio thread.
    void prepare (double sampleRate);
    void process (float* left, float* right, int numSamples, const juce::MidiBuffer&);

    int getVoiceCount() const               { return engine.getVoiceCount(); }
    float getLivePosition (int osc) const   { return engine.getLivePosition (osc); }

    double bpm = 120.0;

private:
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeRedirected (juce::ValueTree&) override;

    void reloadTable (int osc);
    void publishSettings();

    juce::ValueTree state;
    wt::Engine engine;
    wt::TableExchange tables;

    // What the audio thread plays: written by the message thread as the
    // state changes, taken by the audio thread at each block if it can.
    juce::SpinLock settingsLock;
    wt::ParamValues pendingValues, liveValues;
    wt::Choices pendingChoices, liveChoices;
};

} // namespace carve::devhost

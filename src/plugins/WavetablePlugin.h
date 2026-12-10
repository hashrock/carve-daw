#pragma once

#include <array>
#include <memory>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "kernels/wavetable/WavetableEngine.h"
#include "kernels/wavetable/WavetableParams.h"
#ifdef CARVE_RUST_WAVETABLE
 #include "kernels/wavetable/RustWavetableEngine.h"
#endif

namespace te = tracktion;

namespace carve::plugins
{

namespace wt = kernels::wt;

// The Wavetable synth, as an internal instrument: two wavetable oscillators
// with unison and warp, a sub, noise, a multimode filter, three envelopes,
// two LFOs and an eight-slot modulation matrix.
//
// The sound, the state's layout and the MIDI handling are the kernel's
// (src/kernels/wavetable), which builds and runs without the engine; this is
// the part that makes it a te::Plugin. The continuous settings become
// automatable parameters, so the song's own automation and modifiers reach
// them as they reach any plugin's. The choices (tables, warp modes, filter
// type, matrix routings, unison count) are plain properties of the tree, as
// Slate's are.
class WavetablePlugin : public te::Plugin
{
public:
    explicit WavetablePlugin (te::PluginCreationInfo);
    ~WavetablePlugin() override;

    static const char* getPluginName()  { return NEEDS_TRANS ("Wavetable"); }
    static const char* xmlTypeName;

    juce::String getName() const override             { return "Wavetable"; }
    juce::String getPluginType() override             { return xmlTypeName; }
    juce::String getShortName (int) override          { return "Wave"; }
    juce::String getSelectableDescription() override  { return TRANS ("Wavetable"); }

    int getNumOutputChannelsGivenInputs (int numInputChannels) override  { return juce::jmin (numInputChannels, 2); }
    bool takesMidiInput() override                    { return true; }
    bool takesAudioInput() override                   { return false; }
    bool isSynth() override                           { return true; }
    bool producesAudioWhenNoAudioInput() override     { return true; }

    void initialise (const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    // Back to how a new instance starts: no voice sounding, the noise and
    // random sources at their seeds. Message thread, while nothing plays it
    // (tracktion calls it only on a MIDI panic); the mix analysis calls it
    // before every render, so the same song measures the same.
    void reset() override;
    void applyToBuffer (const te::PluginRenderContext&) override;

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    //==============================================================================
    te::AutomatableParameter& getParam (wt::Param p) const  { return *params[(size_t) p]; }

    //==============================================================================
    // The table an oscillator plays, for drawing. Message thread.
    std::shared_ptr<const wt::Table> getTable (int osc) const  { return tables.get (osc); }
    bool hasImportedTable (int osc) const  { return state.getChildWithName (wt::ids::importedTable (osc)).isValid(); }

    // Reads a WAV (or AIFF, FLAC...) into the oscillator; the error, or empty.
    // Undoable through the edit's undo manager, like the rest of the tree.
    juce::String importTable (int osc, const juce::File&);

    // Back to a factory table.
    void selectFactoryTable (int osc, int index);

    // For the editor. Any thread.
    int getVoiceCount() const               { return kernel.getVoiceCount(); }
    float getLivePosition (int osc) const   { return kernel.getLivePosition (osc); }

protected:
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;

private:
    void reloadTable (int osc);
    wt::Choices readChoices() const;

    // The choices, for the audio thread, which must not read the tree itself.
    juce::CachedValue<bool> oscOnValue[2], subOnValue, noiseOnValue, legatoValue, lfoRetriggerValue[2];
    juce::CachedValue<int> tableValue[2], voicesValue[2], warpValue[2], subShapeValue, subOctaveValue,
                           filterTypeValue, lfoShapeValue[2], lfoSyncValue[2],
                           modSourceValue[wt::numModSlots], modDestValue[wt::numModSlots],
                           polyphonyValue, bendRangeValue;

    std::vector<std::unique_ptr<juce::CachedValue<float>>> values;
    std::vector<te::AutomatableParameter::Ptr> params;

#ifdef CARVE_RUST_WAVETABLE
    // carve-core's synth (Rust) in place of the C++ one: the same MIDI,
    // settings and output. It plays carve-core's tables; `tables` holds
    // views of their frames (wt::Table::view), which the editor draws.
    wt::rust::Engine kernel;
    wt::TableExchangeOf<wt::rust::RustTable> rustTables;
#else
    wt::Engine kernel;
#endif
    wt::TableExchange tables;

    te::tempo::Sequence::Position tempoPosition { te::createPosition (edit.tempoSequence) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WavetablePlugin)
};

} // namespace carve::plugins

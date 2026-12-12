#pragma once

#include <array>
#include <memory>
#include <vector>

#include "KernelPlugin.h"
#include "kernels/wavetable/WavetableKernel.h"

namespace te = tracktion;

namespace carve::plugins
{

namespace wt = kernels::wt;

// The Wavetable synth, as an internal instrument: two wavetable oscillators
// with unison and warp, a sub, noise, a multimode filter, three envelopes,
// two LFOs and an eight-slot modulation matrix.
//
// The sound is the kernel's (kernels/wavetable/WavetableKernel), on Carve's
// plugin type. This shell adds what the type does not carry: the choices
// (tables, warp modes, filter type, matrix routings, unison count), which are
// plain properties of the tree, and the tables, imported or factory. Both are
// read on the message thread whenever they change and handed to the kernel
// through its Shared.
class WavetablePlugin : public KernelPlugin<wt::WavetableKernel>
{
public:
    explicit WavetablePlugin (te::PluginCreationInfo);
    ~WavetablePlugin() override;

    static const char* getPluginName()  { return NEEDS_TRANS ("Wavetable"); }

    bool takesAudioInput() override  { return false; }

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    //==============================================================================
    te::AutomatableParameter& getParam (wt::Param p)  { return getParameter ((size_t) p); }

    //==============================================================================
    // The table an oscillator plays, for drawing. Message thread.
    std::shared_ptr<const wt::Table> getTable (int osc) const;
    bool hasImportedTable (int osc) const  { return state.getChildWithName (wt::ids::importedTable (osc)).isValid(); }

    // Reads a WAV (or AIFF, FLAC...) into the oscillator; the error, or empty.
    // Undoable through the edit's undo manager, like the rest of the tree.
    juce::String importTable (int osc, const juce::File&);

    // Back to a factory table.
    void selectFactoryTable (int osc, int index);

    // For the editor. Any thread.
    int getVoiceCount() const               { return getShared().voiceCount.load (std::memory_order_relaxed); }
    float getLivePosition (int osc) const   { return getShared().livePosition[(size_t) (osc & 1)].load (std::memory_order_relaxed); }

protected:
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;

private:
    void reloadTable (int osc);
    void publishChoices();
    bool isChoice (const juce::Identifier&) const;

    // The choices as properties, so a restore sets them (and resets a
    // missing one to its default) through the undo manager as before.
    juce::CachedValue<bool> oscOnValue[2], subOnValue, noiseOnValue, legatoValue, lfoRetriggerValue[2];
    juce::CachedValue<int> tableValue[2], voicesValue[2], warpValue[2], subShapeValue, subOctaveValue,
                           filterTypeValue, lfoShapeValue[2], lfoSyncValue[2],
                           modSourceValue[wt::numModSlots], modDestValue[wt::numModSlots],
                           polyphonyValue, bendRangeValue;

   #ifdef CARVE_RUST_WAVETABLE
    // carve-core builds the tables the synth plays; these are views of their
    // frames (wt::Table::view), for the editor to draw. Message thread.
    std::array<std::shared_ptr<const wt::Table>, 2> tableViews;
   #endif

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WavetablePlugin)
};

} // namespace carve::plugins

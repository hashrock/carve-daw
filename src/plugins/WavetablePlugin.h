#pragma once

#include <array>
#include <bitset>
#include <memory>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "WavetableDsp.h"

namespace te = tracktion;

namespace carve::plugins
{

// The Wavetable synth, as an internal instrument: two wavetable oscillators
// with unison and warp, a sub, noise, a multimode filter, three envelopes,
// two LFOs and an eight-slot modulation matrix (WavetableDsp.h).
//
// The continuous settings are automatable parameters, so the song's own
// automation and modifiers reach them as they reach any plugin's. The
// choices (tables, warp modes, filter type, matrix routings, unison count)
// are plain properties of the tree, as Slate's are.
//
// A table is a factory one by number (aTable / bTable), or one imported from
// a WAV, kept in the song as a child of the plugin's tree (WAVETABLE_A /
// WAVETABLE_B) so the song does not depend on the file.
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
    void applyToBuffer (const te::PluginRenderContext&) override;

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    //==============================================================================
    // The automatable parameters, in this order.
    enum Param
    {
        aPosition, aSemitones, aCents, aLevel, aPan, aDetune, aBlend, aWidth, aPhase, aRandomPhase, aWarpAmount,
        bPosition, bSemitones, bCents, bLevel, bPan, bDetune, bBlend, bWidth, bPhase, bRandomPhase, bWarpAmount,
        subLevel, noiseLevel, noiseColour,
        cutoff, resonance, drive, keyTrack, filterEnv,
        ampAttack, ampDecay, ampSustain, ampRelease,
        env2Attack, env2Decay, env2Sustain, env2Release,
        env3Attack, env3Decay, env3Sustain, env3Release,
        lfo1Rate, lfo2Rate,
        mod1Amount, mod2Amount, mod3Amount, mod4Amount, mod5Amount, mod6Amount, mod7Amount, mod8Amount,
        glide, velocity, volume,
        numParams
    };

    te::AutomatableParameter& getParam (Param p) const  { return *params[(size_t) p]; }

    // The osc's first parameter; the rest follow in the order above.
    static Param oscParam (int osc, Param ofA)  { return (Param) (ofA + (osc == 0 ? 0 : bPosition - aPosition)); }

    //==============================================================================
    // The plain properties: (osc 0 = A, 1 = B).
    static juce::Identifier oscOn (int osc)       { return osc == 0 ? "aOn" : "bOn"; }
    static juce::Identifier oscTable (int osc)    { return osc == 0 ? "aTable" : "bTable"; }
    static juce::Identifier oscVoices (int osc)   { return osc == 0 ? "aVoices" : "bVoices"; }
    static juce::Identifier oscWarp (int osc)     { return osc == 0 ? "aWarp" : "bWarp"; }
    static juce::Identifier importedTable (int osc) { return osc == 0 ? "WAVETABLE_A" : "WAVETABLE_B"; }
    static juce::Identifier lfoShape (int lfo)    { return lfo == 0 ? "lfo1Shape" : "lfo2Shape"; }
    static juce::Identifier lfoSync (int lfo)     { return lfo == 0 ? "lfo1Sync" : "lfo2Sync"; }
    static juce::Identifier lfoRetrigger (int lfo){ return lfo == 0 ? "lfo1Retrig" : "lfo2Retrig"; }
    static juce::Identifier modSource (int slot)  { return "m" + juce::String (slot + 1) + "Src"; }
    static juce::Identifier modDest (int slot)    { return "m" + juce::String (slot + 1) + "Dst"; }

    static constexpr int defaultTableA = 0, defaultTableB = 1;

    // LFO sync: 0 is free running at the rate knob; the rest are note lengths.
    static juce::StringArray getLfoSyncNames();
    static double getLfoSyncBeats (int index);

    juce::CachedValue<bool> oscOnValue[2], subOnValue, noiseOnValue, legatoValue, lfoRetriggerValue[2];
    juce::CachedValue<int> tableValue[2], voicesValue[2], warpValue[2], subShapeValue, subOctaveValue,
                           filterTypeValue, lfoShapeValue[2], lfoSyncValue[2],
                           modSourceValue[wt::numModSlots], modDestValue[wt::numModSlots],
                           polyphonyValue, bendRangeValue;

    //==============================================================================
    // The table an oscillator plays, for drawing. Message thread.
    std::shared_ptr<const wt::Table> getTable (int osc) const;
    bool hasImportedTable (int osc) const  { return state.getChildWithName (importedTable (osc)).isValid(); }

    // Reads a WAV (or AIFF, FLAC...) into the oscillator; the error, or empty.
    // Undoable through the edit's undo manager, like the rest of the tree.
    juce::String importTable (int osc, const juce::File&);

    // Back to a factory table.
    void selectFactoryTable (int osc, int index);

    // For the editor. Any thread.
    int getVoiceCount() const               { return synth.getVoiceCount(); }
    float getLivePosition (int osc) const   { return synth.getLivePosition (osc); }

protected:
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;

private:
    void reloadTable (int osc);
    void publish (int osc, std::shared_ptr<const wt::Table>);
    wt::Settings readSettings (double bpm) const;

    std::vector<std::unique_ptr<juce::CachedValue<float>>> values;
    std::vector<te::AutomatableParameter::Ptr> params;

    wt::Synth synth;

    // Notes let go of while the sustain pedal is down. Audio thread only.
    std::bitset<128> sustained;
    bool sustainDown = false;

    // Tables: the message thread publishes, the audio thread picks up at the
    // start of a block. A replaced table is held a while longer here so the
    // audio thread never lets go of the last reference.
    mutable juce::SpinLock publishLock;
    std::array<std::shared_ptr<const wt::Table>, 2> published, live;
    std::vector<std::pair<std::shared_ptr<const wt::Table>, juce::uint32>> retired;

    te::tempo::Sequence::Position tempoPosition { te::createPosition (edit.tempoSequence) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WavetablePlugin)
};

} // namespace carve::plugins

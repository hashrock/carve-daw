#pragma once

#include "ElectricBassKernel.h"
#include "KernelPlugin.h"

namespace carve::plugins
{

// A fingered electric bass, as an internal instrument, resynthesised from a
// 400KB analysis of a CC0 recording. The sound is ElectricBassKernel's; this
// names its parameters for the editor and keeps the switches that are not
// parameters (Left Hand, Mono, Fretless, the amp's on) in the plugin's state,
// handing them to the kernel.
class ElectricBassPlugin final : public KernelPlugin<ElectricBassKernel>
{
public:
    using K = ElectricBassKernel;
    using Technique = K::Technique;
    static constexpr int numTechniques = K::numTechniques;
    static constexpr const uint8_t* sysexId = K::sysexId;

    explicit ElectricBassPlugin (te::PluginCreationInfo);
    ~ElectricBassPlugin() override;

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    static const char* getTechniqueName (Technique t)  { return K::getTechniqueName (t); }
    static const bass::Kit* getKit()                   { return K::getKit(); }

    Technique getTechnique() const  { return (Technique) getShared().technique.load (std::memory_order_relaxed); }
    // The switches are edits of the bass's tree in the song (writeSetting),
    // which this plugin then follows.
    void setTechnique (Technique);
    bool isMono() const             { return getShared().mono.load (std::memory_order_relaxed); }
    void setMono (bool shouldBeMono)  { writeSetting ("mono", shouldBeMono, "Mono"); }

    // A slide steps through the frets it crosses; fretless, it glides.
    bool isFretless() const         { return getShared().fretless.load (std::memory_order_relaxed); }
    void setFretless (bool shouldBeFretless)  { writeSetting ("fretless", shouldBeFretless, "Fretless"); }

    const ParameterPtr pick = getParameterPtr (K::pick), mute = getParameterPtr (K::mute),
        attack = getParameterPtr (K::attack), attackEq = getParameterPtr (K::attackEq), tone = getParameterPtr (K::tone),
        body = getParameterPtr (K::body), buzz = getParameterPtr (K::buzz), sustain = getParameterPtr (K::sustain),
        slideTime = getParameterPtr (K::slideTime), tap = getParameterPtr (K::tap), slideHold = getParameterPtr (K::slideHold),
        outFrets = getParameterPtr (K::outFrets), tune = getParameterPtr (K::tune), level = getParameterPtr (K::level),
        ampDrive = getParameterPtr (K::ampDrive), ampBlend = getParameterPtr (K::ampBlend), ampBass = getParameterPtr (K::ampBass),
        ampMid = getParameterPtr (K::ampMid), ampMidFreq = getParameterPtr (K::ampMidFreq),
        ampTreble = getParameterPtr (K::ampTreble), ampLevel = getParameterPtr (K::ampLevel);

    // Amp: drive, then a three-band tone stack, then a level. Off until
    // switched on, so the bass as it comes is the recording.
    bool isAmpOn() const      { return getShared().ampOn.load (std::memory_order_relaxed); }
    void setAmpOn (bool on)   { writeSetting ("ampOn", on, "Amp"); }
    fx::BassAmp::Settings getAmpSettings() const;

    // For the editor's drawings: the knobs as the decoder takes them.
    bass::Options makeOptions() const;
    double getTuneSemitones() const      { return tune->getCurrentValue() / 100.0; }

    // The switches as `tree` (a PLUGIN tree of this type) has them, into a
    // kernel's Shared: this plugin's own, or carve-core's (CorePlugin).
    static void readSwitches (const juce::ValueTree& tree, K::Shared&);

    // The most recent note started, for the editor to draw (-1 for none yet).
    int getLastNote() const              { return getShared().lastNote.load (std::memory_order_relaxed); }
    float getLastVelocity() const        { return getShared().lastVelocity.load (std::memory_order_relaxed); }
    std::uint32_t getNoteCount() const   { return getShared().noteCount.load (std::memory_order_relaxed); }

private:
    void readSwitches();

    juce::CachedValue<juce::String> techniqueValue;
    juce::CachedValue<bool> monoValue, ampOnValue, fretlessValue;

    struct StateWatcher : juce::ValueTree::Listener
    {
        explicit StateWatcher (ElectricBassPlugin& p) : owner (p) {}
        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { owner.readSwitches(); }
        ElectricBassPlugin& owner;
    };

    StateWatcher watcher { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ElectricBassPlugin)
};

} // namespace carve::plugins

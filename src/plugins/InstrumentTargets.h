#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "AcousticDrumsKernel.h"
#include "BassModelKernel.h"
#include "DrumSynthKernel.h"
#include "ElectricBassKernel.h"
#include "GabberKickDsp.h"
#include "GabberKickKernel.h"
#include "PianoKernel.h"
#include "PluginTarget.h"
#include "SfzPlugin.h"
#include "SoundFontKernel.h"
#include "UtauKernel.h"
#include "VocalModelKernel.h"
#include "kernels/breakslicer/BreakSlicer.h"
#include "kernels/slate/Slate.h"
#include "kernels/wavetable/WavetableKernel.h"

// What the built-in instruments' windows edit (PluginTarget.h): each kind's
// named knobs, its settings that are not knobs, and what it shows of the
// sound playing, found by the generator's model id. Settings are read from
// the song's tree, as stored; what only playing knows (a meter, the keys
// down) from the Shared the sync keeps for the plugin.
namespace carve::plugins
{

class UtauSinger;

using SlateTarget = KernelTarget<kernels::slate::Slate>;

//==============================================================================
class DrumSynthTarget final : public KernelTarget<DrumSynthKernel>
{
public:
    using K = DrumSynthKernel;
    using Drum = K::Drum;
    using DrumActivity = K::DrumActivity;
    static constexpr int numDrums = K::numDrums;

    explicit DrumSynthTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    static int getNoteForDrum (Drum drum)       { return K::getNoteForDrum (drum); }
    static const char* getDrumName (Drum drum)  { return K::getDrumName (drum); }

    DrumActivity getActivity (Drum drum) const
    {
        DrumActivity activity;
        activity.hits = getShared().hitCounts[(size_t) drum].load (std::memory_order_relaxed);
        activity.sounding = getShared().soundingDrums[(size_t) drum].load (std::memory_order_relaxed);
        return activity;
    }
};

//==============================================================================
class PianoTarget final : public KernelTarget<PianoKernel>
{
public:
    using K = PianoKernel;

    explicit PianoTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    const ParameterPtr hardness = getParameterPtr (K::hardness), knock = getParameterPtr (K::knock),
        detune = getParameterPtr (K::detune), sympathetic = getParameterPtr (K::sympathetic),
        brightness = getParameterPtr (K::brightness), board = getParameterPtr (K::board),
        reverb = getParameterPtr (K::reverb), volume = getParameterPtr (K::volume), pedal = getParameterPtr (K::pedal);

    int getVoiceCount() const  { return getShared().voiceCount.load (std::memory_order_relaxed); }
    bool isPedalDown() const   { return getShared().pedalDown.load (std::memory_order_relaxed); }
    std::uint64_t getKeysDown (int half) const  { return getShared().keysDown[half & 1].load (std::memory_order_relaxed); }
};

//==============================================================================
class BassModelTarget final : public KernelTarget<BassModelKernel>
{
public:
    using K = BassModelKernel;
    using StringState = K::StringState;

    explicit BassModelTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    const ParameterPtr style = getParameterPtr (K::style), pluck = getParameterPtr (K::pluck),
        pickup = getParameterPtr (K::pickup), height = getParameterPtr (K::height), tone = getParameterPtr (K::tone),
        action = getParameterPtr (K::action), sustain = getParameterPtr (K::sustain), bright = getParameterPtr (K::bright),
        mute = getParameterPtr (K::mute), slide = getParameterPtr (K::slide), fretless = getParameterPtr (K::fretless),
        legato = getParameterPtr (K::legato), drive = getParameterPtr (K::drive), amp = getParameterPtr (K::amp),
        volume = getParameterPtr (K::volume);

    const StringState& getStringState (int string) const
    {
        return getShared().strings[(size_t) juce::jlimit (0, bassmodel::numStrings - 1, string)];
    }
};

//==============================================================================
class ElectricBassTarget final : public KernelTarget<ElectricBassKernel>
{
public:
    using K = ElectricBassKernel;
    using Technique = K::Technique;
    static constexpr int numTechniques = K::numTechniques;

    explicit ElectricBassTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    static const char* getTechniqueName (Technique t)  { return K::getTechniqueName (t); }
    static const bass::Kit* getKit()                   { return K::getKit(); }

    // The switches as the song stores them, with the defaults
    // ElectricBassPlugin::readSwitches reads an absent one as.
    Technique getTechnique() const;
    void setTechnique (Technique);
    bool isMono() const                       { return getEditState().getProperty ("mono", true); }
    void setMono (bool shouldBeMono)          { writeSetting ("mono", shouldBeMono, "Mono"); }
    bool isFretless() const                   { return getEditState().getProperty ("fretless", false); }
    void setFretless (bool shouldBeFretless)  { writeSetting ("fretless", shouldBeFretless, "Fretless"); }
    bool isAmpOn() const                      { return getEditState().getProperty ("ampOn", false); }
    void setAmpOn (bool on)                   { writeSetting ("ampOn", on, "Amp"); }

    const ParameterPtr pick = getParameterPtr (K::pick), mute = getParameterPtr (K::mute),
        attack = getParameterPtr (K::attack), attackEq = getParameterPtr (K::attackEq), tone = getParameterPtr (K::tone),
        body = getParameterPtr (K::body), buzz = getParameterPtr (K::buzz), sustain = getParameterPtr (K::sustain),
        slideTime = getParameterPtr (K::slideTime), tap = getParameterPtr (K::tap), slideHold = getParameterPtr (K::slideHold),
        outFrets = getParameterPtr (K::outFrets), tune = getParameterPtr (K::tune), level = getParameterPtr (K::level),
        ampDrive = getParameterPtr (K::ampDrive), ampBlend = getParameterPtr (K::ampBlend), ampBass = getParameterPtr (K::ampBass),
        ampMid = getParameterPtr (K::ampMid), ampMidFreq = getParameterPtr (K::ampMidFreq),
        ampTreble = getParameterPtr (K::ampTreble), ampLevel = getParameterPtr (K::ampLevel);

    fx::BassAmp::Settings getAmpSettings() const  { return K::makeAmpSettings (currentValues()); }
    bass::Options makeOptions() const             { return K::makeOptions (currentValues()); }
    double getTuneSemitones() const               { return tune->getCurrentValue() / 100.0; }

    int getLastNote() const             { return getShared().lastNote.load (std::memory_order_relaxed); }
    float getLastVelocity() const       { return getShared().lastVelocity.load (std::memory_order_relaxed); }
    std::uint32_t getNoteCount() const  { return getShared().noteCount.load (std::memory_order_relaxed); }
};

//==============================================================================
class AcousticDrumsTarget final : public KernelTarget<AcousticDrumsKernel>
{
public:
    using K = AcousticDrumsKernel;
    using Group = K::Group;
    using Pad = K::Pad;
    using Param = K::Param;
    using ParamSpec = K::ParamSpec;
    static constexpr int numPads = K::numPads;
    static constexpr int numParams = K::numParams;

    explicit AcousticDrumsTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    static const std::array<Pad, numPads>& getPads()        { return K::getPads(); }
    static const char* getGroupName (Group group)           { return K::getGroupName (group); }
    static int getPadForNote (int note)                     { return K::getPadForNote (note); }
    static const ParamSpec& getParamSpec (Param p)          { return K::getParamSpec (p); }
    static juce::String formatValue (Param p, float value)  { return K::formatValue (p, value); }
    static const ctd::Kit* getKit()                         { return K::getKit(); }

    // A pad's setting as the song stores it: absent is its default.
    float getValue (int pad, Param) const;
    // An edit of the kit's tree; a knob at its default is no property at all.
    void setValue (int pad, Param, float value);
    void resetPad (int pad);

    const ctd::Instrument* getInstrument (int pad) const;
    ctd::RenderOptions getRenderOptions (int pad) const;
    std::uint32_t getHitCount (int pad) const  { return getShared().hitCounts[(size_t) pad].load (std::memory_order_relaxed); }

    const ParameterPtr compThreshold = getParameterPtr (K::compThreshold),
        compRatio = getParameterPtr (K::compRatio), compAttack = getParameterPtr (K::compAttack),
        compRelease = getParameterPtr (K::compRelease), compMakeup = getParameterPtr (K::compMakeup),
        compMix = getParameterPtr (K::compMix);

    bool isCompressorOn() const     { return getEditState().getProperty ("compOn", false); }
    void setCompressorOn (bool on)  { writeSetting ("compOn", on, "Compressor"); }
    fx::BusCompressor::Settings getCompressorSettings() const  { return K::makeCompressorSettings (currentValues()); }

    float getGainReductionDb() const noexcept
    {
        return isCompressorOn() ? getShared().reductionDb.load (std::memory_order_relaxed) : 0.0f;
    }

    const fx::LevelHistory& getCompressorHistory() const  { return getShared().compressorHistory; }
};

//==============================================================================
class VocalModelTarget final : public KernelTarget<VocalModelKernel>
{
public:
    using K = VocalModelKernel;

    explicit VocalModelTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    const ParameterPtr tractLength = getParameterPtr (K::tractLength), fold = getParameterPtr (K::fold),
        resonance = getParameterPtr (K::resonance), breath = getParameterPtr (K::breath), press = getParameterPtr (K::press),
        registerMix = getParameterPtr (K::registerMix), jitter = getParameterPtr (K::jitter), shimmer = getParameterPtr (K::shimmer),
        throat = getParameterPtr (K::throat), pharynx = getParameterPtr (K::pharynx), twang = getParameterPtr (K::twang),
        nasal = getParameterPtr (K::nasal), clarity = getParameterPtr (K::clarity), vowelPreset = getParameterPtr (K::vowelPreset),
        vibrato = getParameterPtr (K::vibrato), vibratoRate = getParameterPtr (K::vibratoRate), drift = getParameterPtr (K::drift),
        brightness = getParameterPtr (K::brightness), body = getParameterPtr (K::body), ring = getParameterPtr (K::ring),
        air = getParameterPtr (K::air), reverb = getParameterPtr (K::reverb), volume = getParameterPtr (K::volume),
        strength = getParameterPtr (K::strength), speed = getParameterPtr (K::speed);

    // The characters' knob settings (one undo step), and which character the
    // knobs are at now, or -1.
    void applyCharacter (int index);
    int findCurrentCharacter() const;

    // What a key on a MIDI keyboard sings, as the song stores it.
    juce::String getLiveLyric() const  { return getEditState()["liveLyric"].toString(); }

    bool isVoiced() const    { return getShared().voiced.load (std::memory_order_relaxed); }
    float getSungHz() const  { return getShared().sungHz.load (std::memory_order_relaxed); }
};

//==============================================================================
class GabberKickTarget final : public KernelTarget<GabberKickKernel>
{
public:
    static constexpr int rootNote = GabberKickKernel::rootNote;
    using RenderedKick = GabberKickKernel::RenderedKick;

    explicit GabberKickTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    // The patch as the song stores it, and an edit of it (a run of them, as
    // a drag makes, one undo step).
    gabber::Patch getPatch() const;
    void setPatch (const gabber::Patch&);

    // The kick playing now, rendered from the patch by whoever plays it.
    std::shared_ptr<const RenderedKick> getRenderedKick() const  { return getShared().kicks.get(); }

    // Counts up each time the patch is found changed: what a window redraws
    // its controls on. Message thread.
    std::uint64_t getPatchRevision() const;

private:
    mutable gabber::Patch seenPatch = getPatch();
    mutable std::uint64_t revision = 1;
};

//==============================================================================
class WavetableTarget final : public KernelTarget<kernels::wt::WavetableKernel>
{
public:
    explicit WavetableTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    Parameter& getParam (kernels::wt::Param p)  { return getParameter ((size_t) p); }

    // The table the osc plays, for the editor to draw: the one playing (the
    // Shared's), or, before anything plays it, read from the tree.
    std::shared_ptr<const kernels::wt::Table> getTable (int osc) const;
    bool hasImportedTable (int osc) const;
    juce::String importTable (int osc, const juce::File&);
    void selectFactoryTable (int osc, int index);

    int getVoiceCount() const              { return getShared().voiceCount.load (std::memory_order_relaxed); }
    float getLivePosition (int osc) const  { return getShared().livePosition[(size_t) (osc & 1)].load (std::memory_order_relaxed); }

private:
    struct Shown
    {
        std::shared_ptr<const void> playing;   // what the view was made for
        juce::ValueTree imported;              // or the tree's choice, with nothing playing
        juce::var index;
        std::shared_ptr<const kernels::wt::Table> view;
    };

    mutable std::array<Shown, 2> shown;
};

//==============================================================================
// The players of a file the generator names (an SF2, a break's loop): what
// they play is the sync's to load, and they show what it loaded.
class SoundFontTarget final : public KernelTarget<soundfont::SoundFontKernel>
{
public:
    using Preset = soundfont::Preset;

    explicit SoundFontTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    juce::File getLoadedFile() const;
    const std::vector<Preset>& getPresets() const;
    int getPlayingBank() const;
    int getPlayingProgram() const;
    juce::String getLoadError() const  { return report->error; }

private:
    // The source the presets were last read from, held while they are shown.
    mutable std::shared_ptr<const soundfont::Source> shownSource;
    std::shared_ptr<LoadReport> report { LoadReport::obtain (getKey()) };
};

// The SFZ player: the file the sync loaded, what it holds, and which of its
// keyswitched articulations plays now.
class SfzTarget final : public KernelTarget<SfzPortKernel>
{
public:
    explicit SfzTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    // Null while nothing is loaded. Held, so what is shown stays while the
    // next file loads.
    const SfzLoad* getLoad() const;
    juce::File getLoadedFile() const;

    using K = kernels::sfz::SfzKernel;

    const ParameterPtr attack = getParameterPtr (K::attackKnob), release = getParameterPtr (K::releaseKnob),
        velocity = getParameterPtr (K::velocityKnob), tune = getParameterPtr (K::tuneKnob), level = getParameterPtr (K::level);

    // One of the instrument's own controls (Instrument::controls) as a knob
    // edits it: the controller's value in the song, or, while the song has
    // none, where the instrument starts it.
    ParameterPtr makeControl (const kernels::sfz::Control&) const;

    // The switch key in force, or -1.
    int getCurrentSwitch() const  { return getShared().currentSwitch.load (std::memory_order_relaxed); }

    juce::String getLoadError() const  { return report->error; }

private:
    mutable std::shared_ptr<const kernels::sfz::Source> shownSource;
    std::shared_ptr<LoadReport> report { LoadReport::obtain (getKey()) };
};

class BreakTarget final : public KernelTarget<kernels::breakslicer::BreakSlicer>
{
public:
    using Slicer = kernels::breakslicer::BreakSlicer;
    using Audio = kernels::breakslicer::Audio;
    static constexpr int firstNote = Slicer::firstNote;

    explicit BreakTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    std::shared_ptr<const Audio> getAudio() const
    {
        const auto program = getShared().program.get();
        return program != nullptr ? program->audio : nullptr;
    }

    juce::String getLoadError() const  { return report->error; }
    int getPlayingSlice() const        { return getShared().playingSlice.load (std::memory_order_relaxed); }
    double getPlayingSeconds() const   { return getShared().playingSeconds.load (std::memory_order_relaxed); }

private:
    std::shared_ptr<LoadReport> report { LoadReport::obtain (getKey()) };
};

//==============================================================================
// The UTAU singer: what the window shows is its singer's, the one the sync
// keeps for the generator's model id.
class UtauTarget final : public KernelTarget<UtauKernel>
{
public:
    explicit UtauTarget (PluginRef ref);

    std::shared_ptr<const voice::Voicebank> getVoicebank() const;
    juce::String getLoadError() const;
    juce::String getLastRenderError() const;
    int getNumPending() const;
    int getNumFailed() const;
    void setOutputGainDb (double db);

private:
    std::shared_ptr<UtauSinger> singer;
};

} // namespace carve::plugins

#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "kernels/plugin/PluginKernel.h"
#include "SamplerPlugin.h"


namespace carve::plugins
{

// One of Carve's own plugins as carve-core plays it: its kernel
// (kernels::Instance), with each parameter's value read from the PLUGIN tree
// -- the state a song keeps, and what the plugin's window turns
// (sync/CoreRender.cpp hosts it).
//
// Where its Shared (K::Shared: the meters a window reads, the non-float state
// the message thread hands the kernel) lives is the one thing that differs by
// type and by use. See makeCorePlugin. A plugin is its tree, and the live
// Shared is found by the plugin's id in the model (LiveShared.h).
class CorePlugin
{
public:
    virtual ~CorePlugin() = default;

    virtual const kernels::PluginInfo& getInfo() const noexcept = 0;

    // The input channels a sidechain's wires can reach: left, right, and a
    // trigger for a compressor.
    virtual int getNumInputChannels() const noexcept = 0;
    virtual size_t getNumParameters() const noexcept = 0;
    virtual const kernels::ParameterInfo& getParameterInfo (size_t index) const noexcept = 0;

    // Message thread. A new kernel, prepared for this rate and block size,
    // as a new instance would be (kernels::Instance).
    virtual void prepare (double sampleRate, int maxBlockSize) = 0;
    virtual bool isPrepared() const noexcept = 0;

    // Fixed by prepare.
    virtual double getLatencySamples() const noexcept = 0;

    // Audio thread. `block.parameters` holds one value per parameter: the
    // tree's (getValues) or an automation curve's.
    virtual void process (const kernels::ProcessBlock& block) noexcept = 0;

    // The MIDI transpose a kernel applies to what passes through it (the
    // pitch shifter), for these parameter values; 0 for the rest.
    virtual int getMidiTranspose (std::span<const float>) const noexcept  { return 0; }

    // Each parameter's value as the tree holds it now, in the order of the
    // kernel's table: written on the message thread as the tree changes,
    // read anywhere.
    virtual void getValues (std::span<float> out) const noexcept = 0;
};

// Where a sidechained effect's input channels come from: each wire takes a
// source channel (the track's left and right, then the sidechain's) into one
// of the plugin's. The tree's SIDECHAINCONNECTIONS, in the format tracktion's
// plugins saved them, for songs from before Carve set them itself.
struct SidechainWire
{
    int source, dest;
};
std::vector<SidechainWire> sidechainWiresOf (const juce::ValueTree& state);

// The wires for a plugin given a sidechain source and none of its own, by the
// plugin's input channels: the ones tracktion guessed, so old songs sound as
// they did.
std::vector<SidechainWire> guessSidechainWires (int numInputs);

// Whether a compressor's detector hears its trigger channel: the song gives it
// a sidechain source. False for any other plugin.
bool setSidechainTrigger (CorePlugin&, bool trigger);

// Whether carve-core plays a plugin of this PLUGIN type itself (a
// CorePlugin): every one of Carve's. External plugins are a HostedInstance.
bool isCorePluginType (const juce::String& xmlTypeName);

// A type's description and its parameters (its kernel's table, in order),
// as a window or a list of what can be automated reads them with no plugin
// made; null and empty for a type carve-core does not play itself.
const kernels::PluginInfo* corePluginInfo (const juce::String& xmlTypeName);
std::span<const kernels::ParameterInfo> corePluginParameters (const juce::String& xmlTypeName);

// How one of a type's parameters is offered to the user, for the plugin of
// model id `modelKey` as it is now: its name (translated) and the value it
// has while the tree holds none. The table's, for most; for a type whose
// parameters depend on what it has loaded (the SFZ Player's controllers,
// which the instrument names), what its live Shared says, and nothing for
// one that means nothing there.
struct OfferedParameter
{
    juce::String name;
    float defaultValue = 0.0f;
};
std::optional<OfferedParameter> offeredParameter (const juce::String& xmlTypeName, const juce::String& modelKey, size_t index);

// The plugin of type state[type], its knobs read from `state` (and kept in
// step with it, on the message thread).
//
// `ownShared`: a Shared of its own, its non-float state read from the tree
// (and what depends on the rate made at prepare's: a rendered kick), so
// nothing the app's plugin holds is touched (an export, run while playback is
// suspended, cannot leave a voice or a tail in it). Otherwise, and for the
// types whose Shared only the app's plugin can fill (the singers' prepared
// notes, the break slicer's audio, the ducker's triggers), it plays from the
// Shared kept for its model id (`modelKey`, LiveShared): the window's meters
// keep moving, and what the sync hands the plugin reaches the kernel. Null when the type is not a
// core one, or it needs the live Shared and there is none.
std::unique_ptr<CorePlugin> makeCorePlugin (const juce::ValueTree& state, const juce::String& modelKey, bool ownShared);

//==============================================================================
// Values a native plugin's kernel reads beside its audio and parameters that
// its tree holds (an instrument's switches: the Electric Bass's technique,
// the Acoustic Drums' per-pad knobs), as the kernel's PortBridge hands them
// over, in its order. Kept in step with the tree on the message thread; read
// anywhere (std::atomic<float>, which carve-core reads as the bits of a
// float).
class LiveInputs
{
public:
    virtual ~LiveInputs() = default;
    virtual const std::atomic<float>* data() const noexcept = 0;
    virtual size_t size() const noexcept = 0;
};

// What a generator holds for its instrument outside the instrument's tree,
// which the sync reads from the song (sync/SongPlugins' samplerSoundsOf,
// Generator::getSoundFontFile): a sampler's sounds, an SF2 player's file
// and preset, an SFZ player's file. Empty for anything else.
struct InstrumentSources
{
    std::vector<SamplerSoundSpec> sounds;
    juce::File soundFont;
    int bank = 0, program = 0;
    // An SFZ player's .sfz.
    juce::File sfz;
    // A break slicer's loop, its cuts (seconds) and, when it is repitched,
    // how many of the song's beats it lasts at the song's opening tempo (as
    // LiveSync hands setBreakSource them; 0 when it is not).
    juce::File breakFile;
    std::vector<double> breakSlices;
    double breakBeats = 0.0, breakBpm = 0.0;
};

// Carve's built-in effects and instruments that carve-core plays itself, in
// Rust (carve-core/src/native.rs, `{ "type": "native", ... }` in the song):
// no kernel here and no call into this app per block. What this side still
// does for one is read its knobs from its PLUGIN tree (LiveParameters, a
// table the Rust reads every block), for an instrument the switches its tree
// holds besides (liveInputs), and take back its meters for the window
// (publish). The rest -- automation, the song's time and tempo, the sidechain,
// an instrument's notes, the patch it builds what it plays from (patch) -- is
// in the song carve-core is given (sync/CoreSong.cpp).
struct NativePlugin
{
    // The input channels a sidechain's wires can reach (getNumInputChannels).
    int inputChannels = 2;

    // Wants the song's tempo where each block starts (PluginInfo::readsTempo).
    bool readsTempo = false;

    // Reports meters after a block, for its window.
    bool hasMeters = false;

    // The values it reads beside its audio and parameters, for a song that
    // does or does not give it a sidechain source (a compressor's trigger
    // switch); none for most.
    std::vector<float> (*inputs) (bool sidechain) = nullptr;

    // The values it reads beside its audio and parameters that its tree
    // holds, live; null for a type with none.
    std::unique_ptr<LiveInputs> (*liveInputs) (const juce::ValueTree& state) = nullptr;

    // What it reported after a block, into the window's Shared kept for the
    // plugin's model id (LiveShared), if there is one. Message thread.
    void (*publish) (const juce::String& modelKey, std::span<const float> meters) = nullptr;

    // What its tree (or its generator: `sources`) holds besides knobs and
    // switches that carve-core builds what it plays from, off the audio
    // thread (native.rs's "patch": the Kick Designer's patch, which it
    // renders into a kick; the Wavetable's choices and tables; a sampler's
    // sounds, an SF2 player's font and preset and a break slicer's loop,
    // whose files this app decodes and lends, CoreRender.cpp's lendAudio,
    // lendFont and lendLoop). In the
    // song's settings, so a new patch reaches the instrument as it plays on,
    // when the song is read again. Numbers as exactNumber writes them. Null
    // for a type without one.
    juce::var (*patch) (const juce::ValueTree& state, const InstrumentSources& sources) = nullptr;

    // What the Shared kept for its model id (LiveShared) hands a native
    // instance for as long as it lives, read every block: values it reads
    // beside its audio that are set outside its tree (the UTAU singer's
    // Gain), and the snippets its singer prepares while it plays (laid out
    // as carve_engine.h's CarveSnippetTable). Null for a type with none;
    // empty when there is no such Shared.
    struct FromShared
    {
        std::shared_ptr<const void> keepAlive;
        const std::atomic<float>* inputs = nullptr;
        size_t numInputs = 0;
        const void* snippets = nullptr;
        const void* plans = nullptr;   // the Modelled Voice's (carve_engine.h's CarvePlanTable)
    };
    FromShared (*fromShared) (const juce::String& modelKey) = nullptr;
};

// A double as text with every digit, which carve-core reads back as the
// same double (juce::JSON writes numbers with 15 decimals at most).
juce::var exactNumber (double value);

// The most values one meter report of a native plugin holds (the Modelled
// Bass's are the most): carve_engine.h's CARVE_METER_VALUES.
constexpr size_t maxNativeMeters = 160;

// The type's, or null for a type carve-core does not play natively (an
// instrument, an effect not moved yet, an external plugin) -- or for every
// type while setNativeEffects (false).
const NativePlugin* nativeEffect (const juce::String& xmlTypeName);

// On by default; off (or CARVE_HOSTED_EFFECTS=1 in the environment) plays
// every built-in effect through the host as before, its kernel called per
// block, for telling a fault in the one from a fault in the other. Before a
// song is made for carve-core.
void setNativeEffects (bool on);

// The same for instruments: the type's, or null for one carve-core does not
// play natively (an external plugin's) -- or for every type while
// setNativeInstruments (false), which
// CARVE_HOSTED_INSTRUMENTS=1 (or CARVE_LOG_MIDI, which logs what the host's
// instruments are handed) starts it as.
const NativePlugin* nativeInstrument (const juce::String& xmlTypeName);
void setNativeInstruments (bool on);

// A plugin's knobs as its tree holds them, in the order of its table: each
// the property, or the parameter's default when the tree has none (not
// clipped, as tracktion's CachedValue was not). Kept in step with the tree on
// the message thread; read anywhere (std::atomic<float>, which carve-core
// reads as the bits of a float).
class LiveParameters final : private juce::ValueTree::Listener
{
public:
    LiveParameters (const juce::ValueTree& state, std::span<const kernels::ParameterInfo>);
    ~LiveParameters() override;

    LiveParameters (const LiveParameters&) = delete;
    LiveParameters& operator= (const LiveParameters&) = delete;

    const std::atomic<float>* data() const noexcept  { return values.get(); }
    size_t size() const noexcept  { return parameters.size(); }

private:
    void read (size_t index);
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;

    juce::ValueTree state;
    std::span<const kernels::ParameterInfo> parameters;
    std::vector<juce::Identifier> ids;
    std::unique_ptr<std::atomic<float>[]> values;
};

//==============================================================================
// One automated parameter's curve, read as tracktion's AutomatableParameter
// reads it while playing (AutomationIterator, interpolating as Carve's
// engine has it): the curve sampled every 10 ms, a point kept where the value
// has moved by a 256th of the range, and linear in between. Built on the
// message thread; valueAt on the audio thread. Like tracktion's, it keeps
// its place between calls.
class AutomationStream
{
public:
    struct Point
    {
        double seconds;
        float value, curve;
    };

    // `points` in the order they are in the song's curve; `range` is
    // the parameter's.
    AutomationStream (std::vector<Point> points, juce::Range<float> range);

    // Too few points to follow (AutomationIterator::isEmpty: one, or none):
    // tracktion then leaves the parameter unautomated, at the curve's value
    // (updateToFollowCurve), which is fixedValue.
    bool isEmpty() const noexcept  { return points.size() <= 1; }
    float fixedValue() const noexcept  { return range.clipValue (firstValue); }

    // The parameter's value at `seconds`, clipped to its range as
    // AutomatableParameter::setParameterValue clips it.
    float valueAt (double seconds) noexcept;

private:
    struct AutoPoint
    {
        double time;   // seconds
        float value;
    };

    int updateIndex (double seconds) const noexcept;

    std::vector<AutoPoint> points;
    juce::Range<float> range;
    int currentIndex = -1;
    float currentValue = 0.0f;
    float firstValue = 0.0f;   // the curve's value before its first point
};

} // namespace carve::plugins

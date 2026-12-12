#pragma once

#include <array>
#include <cmath>
#include <concepts>
#include <memory>
#include <span>
#include <tuple>
#include <utility>

#include <juce_audio_basics/juce_audio_basics.h>

namespace carve::kernels
{

// Carve's own plugin type: what a plugin is without tracktion.
//
// A plugin is a kernel class K (the PluginKernel concept below) and nothing
// else: a description (its name, its parameters) and a DSP object that is
// prepared once and then processes blocks. plugins/KernelPlugin shows a K to
// tracktion as a te::Plugin; carve-core can host the same K without it.
//
// The one rule that is easy to get wrong elsewhere is reset(): "start over as
// a new instance would". Nine of our plugin types fail it today, because each
// writes its own reset() and leaves some piece of state out. A kernel has no
// reset() to get wrong. Instance<K> below starts over by making a new K and
// preparing it, so whatever a K's constructor and prepare() set up is the
// state it starts over from, by construction.

// What a plugin is called and how it is shown.
struct PluginInfo
{
    // The PLUGIN element's type attribute. Songs already store it: it never
    // changes when a plugin moves onto this type.
    const char* xmlTypeName;

    // English; the shell translates them where tracktion did.
    const char* name;
    const char* shortName;

    // Makes sound with no audio coming in, from MIDI (a generator's instrument).
    bool instrument = false;

    // Reads the MIDI it is given. Off, the kernel's ProcessBlock::midi is empty.
    bool takesMidi = false;

    int maxOutputChannels = 2;
};

// One automatable parameter. Its value lives in the PLUGIN element as a
// float property, as it did when the plugin wrote its own CachedValues.
struct ParameterInfo
{
    // What automation curves and the parameter list name it by.
    const char* id;

    // The PLUGIN element's attribute holding the value.
    const char* property;

    // English; the shell translates it.
    const char* name;

    // As juce::NormalisableRange (start, end, interval, skew).
    float start, end, interval, skew;

    float defaultValue;

    juce::String (*toText) (float);
    float (*fromText) (const juce::String&);
};

// What prepare() is told: the rate and the most samples one block will have,
// and each parameter's value then (in the order of K::parameters), for a
// kernel that builds something from them up front rather than in the first
// block. Only valid during prepare().
struct ProcessSpec
{
    double sampleRate = 44100.0;
    int maxBlockSize = 512;
    std::span<const float> parameters;
};

// A block's MIDI, in the host's own messages: pointers to them rather than
// copies, since copying a SysEx longer than a pointer allocates. Iterates
// as const juce::MidiMessage&.
class MidiView
{
public:
    MidiView() = default;
    MidiView (const juce::MidiMessage* const* firstMessage, size_t count) noexcept : first (firstMessage), n (count) {}

    struct iterator
    {
        const juce::MidiMessage* const* at;
        const juce::MidiMessage& operator*() const noexcept  { return **at; }
        iterator& operator++() noexcept                      { ++at; return *this; }
        bool operator!= (const iterator& other) const noexcept  { return at != other.at; }
        bool operator== (const iterator& other) const noexcept  { return at == other.at; }
    };

    iterator begin() const noexcept  { return { first }; }
    iterator end() const noexcept    { return { first + n }; }
    size_t size() const noexcept     { return n; }
    bool empty() const noexcept      { return n == 0; }

private:
    const juce::MidiMessage* const* first = nullptr;
    size_t n = 0;
};

// One block to process, in place.
struct ProcessBlock
{
    // Already offset to the block's first sample.
    float* const* channels = nullptr;
    int numChannels = 0;
    int numSamples = 0;

    // Timestamps are in seconds from the block's start, as tracktion gives
    // them. Empty unless PluginInfo::takesMidi.
    MidiView midi;

    // Every sounding note is to stop before the block's MIDI (the transport
    // stopped or jumped). Only set when PluginInfo::takesMidi.
    bool allNotesOff = false;

    // Each parameter's value for this block, in the order of K::parameters.
    std::span<const float> parameters;

    // Where the block starts on the song's timeline, in seconds.
    double time = 0.0;

    bool playing = false;

    // Rendering offline (an export, a bounce), where a plugin may spend more
    // on each note than it would live.
    bool rendering = false;
};

// What outlives a kernel, if K declares a nested `Shared`: what an editor
// reads back (a meter, the keys down) and what the message thread hands in
// that is not a float parameter (Acoustic Drums' pad settings, say). Owned by
// the Instance, so it stays when the kernel is made new; K's prepare() is
// given it to clear what it shows, and process() to read and write it. A
// plugin without one gets this empty struct, and its K takes no Shared.
struct NoShared {};

namespace detail
{
    template <typename K>
    struct SharedOf { using type = NoShared; };

    template <typename K>
        requires requires { typename K::Shared; }
    struct SharedOf<K> { using type = typename K::Shared; };
}

template <typename K>
using SharedFor = typename detail::SharedOf<K>::type;

template <typename K>
concept PluginKernel = std::default_initializable<K>
    && requires
{
    { K::info } -> std::convertible_to<PluginInfo>;
    { K::parameters[0] } -> std::convertible_to<ParameterInfo>;
    std::tuple_size<std::remove_cvref_t<decltype (K::parameters)>>::value;
}
    && (requires (K kernel, const ProcessSpec& spec, const ProcessBlock& block)
        {
            kernel.prepare (spec);
            { kernel.process (block) } noexcept;
        }
        || requires (K kernel, const ProcessSpec& spec, const ProcessBlock& block, SharedFor<K>& shared)
        {
            kernel.prepare (spec, shared);
            { kernel.process (block, shared) } noexcept;
        });

template <typename K>
constexpr size_t numParameters = std::tuple_size_v<std::remove_cvref_t<decltype (K::parameters)>>;

// One plugin's kernel, made new on every prepare and every reset.
//
// The audio thread calls process(); prepare() and reset() come from elsewhere
// (tracktion's initialise, carve-core's host) and may come while a block is
// being processed. The new kernel is built and prepared outside the lock and
// only the pointer swap is under it, so the audio thread waits at most for
// that swap and never sees a half-built kernel.
template <PluginKernel K>
class Instance
{
public:
    Instance()
    {
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = K::parameters[i].defaultValue;
        replace();
    }

    // The parameters' values now, in the order of K::parameters.
    void prepare (const ProcessSpec& newSpec, std::span<const float> parameterValues)
    {
        spec = newSpec;
        setValues (parameterValues);
        replace();
    }

    // Start over: a new K, prepared for the same rate and block size. A K
    // holds no reset() of its own, so nothing can be left over from what it
    // played.
    void reset (std::span<const float> parameterValues)
    {
        setValues (parameterValues);
        replace();
    }

    void process (const ProcessBlock& block) noexcept
    {
        const juce::SpinLock::ScopedLockType lock (swapLock);
        if constexpr (takesShared)
            kernel->process (block, shared);
        else
            kernel->process (block);
    }

    const ProcessSpec& getSpec() const noexcept  { return spec; }

    SharedFor<K>& getShared() noexcept              { return shared; }
    const SharedFor<K>& getShared() const noexcept  { return shared; }

    // Fixed by prepare: a K reports what it was prepared to delay by.
    int getLatencySamples() const noexcept  { return latencySamples; }
    double getTailSeconds() const noexcept  { return tailSeconds; }

private:
    static constexpr bool takesShared = requires (K k, const ProcessSpec& s, SharedFor<K>& sh) { k.prepare (s, sh); };

    void setValues (std::span<const float> v)
    {
        for (size_t i = 0; i < values.size() && i < v.size(); ++i)
            values[i] = v[i];
    }

    void replace()
    {
        spec.parameters = values;
        auto fresh = std::make_unique<K>();
        if constexpr (takesShared)
            fresh->prepare (spec, shared);
        else
            fresh->prepare (spec);

        if constexpr (requires { fresh->latencySamples(); })
            latencySamples = fresh->latencySamples();
        if constexpr (requires { fresh->tailSeconds(); })
            tailSeconds = fresh->tailSeconds();

        {
            const juce::SpinLock::ScopedLockType lock (swapLock);
            std::swap (kernel, fresh);
        }
        // The old kernel goes here, outside the lock.
        spec.parameters = {};
    }

    ProcessSpec spec;
    std::array<float, std::tuple_size_v<std::remove_cvref_t<decltype (K::parameters)>>> values {};
    SharedFor<K> shared;   // before the kernel, which the constructor prepares with it
    std::unique_ptr<K> kernel;
    juce::SpinLock swapLock;
    int latencySamples = 0;
    double tailSeconds = 0.0;
};

// The same arithmetic as tracktion's dbToGain, so a plugin that moves onto
// this type keeps its levels to the bit.
inline float dbToGain (float db) noexcept
{
    return std::pow (10.0f, db * (1.0f / 20.0f));
}

} // namespace carve::kernels

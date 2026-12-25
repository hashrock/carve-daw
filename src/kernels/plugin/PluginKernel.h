#pragma once

#include <array>
#include <cmath>
#include <concepts>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>

#include <juce_audio_basics/juce_audio_basics.h>

namespace carve::kernels
{

// Carve's own plugin type.
//
// A plugin is a kernel class K (the PluginKernel concept below) and nothing
// else: a description (its name, its parameters) and a DSP object that is
// prepared once and then processes blocks. carve-core hosts a K as a
// plugins::CorePlugin (plugins/CorePlugin.cpp).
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

    // English; the app translates them where it shows them.
    const char* name;
    const char* shortName;

    // Makes sound with no audio coming in, from MIDI (a generator's instrument).
    bool instrument = false;

    // Reads the MIDI it is given. Off, the kernel's ProcessBlock::midi is empty.
    bool takesMidi = false;

    int maxOutputChannels = 2;

    // Wants ProcessBlock::bpm: the song's tempo where the block starts (a
    // delay synced to the beat). Off, bpm is left at its default.
    bool readsTempo = false;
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

    // Stored so that a smaller value does more (the Compressor's ratio, kept
    // as its inverse): a knob and an automation lane run from `end` up to
    // `start`, so that up is still more. What is stored does not change.
    bool reversed = false;

    // Where `start` was before the range was widened downwards, for a
    // parameter whose range was. A curve is thinned by a share of its range's
    // length (carve-core's automation.rs), so one drawn before the widening
    // would come out a little different: automationRangeOf reads it as then.
    std::optional<float> narrowerStart {};
};

// Where a value sits on a knob, 0 to 1, and back.
inline juce::NormalisableRange<float> knobRangeOf (const ParameterInfo& info)
{
    const juce::NormalisableRange<float> range (info.start, info.end, info.interval, info.skew);
    if (! info.reversed)
        return range;

    return { info.start, info.end,
             [range] (float, float, float position) { return range.convertFrom0to1 (1.0f - position); },
             [range] (float, float, float value) { return 1.0f - range.convertTo0to1 (value); },
             [range] (float, float, float value) { return range.snapToLegalValue (value); } };
}

// The range a curve of these values is read with: the parameter's, or, where
// they all lie in what it was before it was widened, that.
template <typename Points, typename ValueOf>
juce::Range<float> automationRangeOf (const ParameterInfo& info, const Points& points, ValueOf&& valueOf)
{
    if (! info.narrowerStart)
        return { info.start, info.end };

    for (const auto& point : points)
        if ((float) valueOf (point) < *info.narrowerStart)
            return { info.start, info.end };

    return { *info.narrowerStart, info.end };
}

// What prepare() is told: the rate and the most samples one block will have,
// and each parameter's value then (in the order of K::parameters), for a
// kernel that builds something from them up front rather than in the first
// block. The values are only valid during prepare().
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

// What carve-core sends a track's Carve instrument after a stop's or a
// seek's releases (carve-core's Event::Halt, its effects::HALT): what the
// song set sounding that no release ends -- a singer's sung notes, started
// by triggers, not keys -- ends now; keys played live carry on. A SysEx of
// the non-commercial id, then "CH".
inline bool isHalt (const juce::MidiMessage& m) noexcept
{
    return m.isSysEx() && m.getSysExDataSize() == 3 && m.getSysExData()[0] == 0x7d && m.getSysExData()[1] == 0x43
        && m.getSysExData()[2] == 0x48;
}

// One block to process, in place.
struct ProcessBlock
{
    // Already offset to the block's first sample.
    float* const* channels = nullptr;
    int numChannels = 0;
    int numSamples = 0;

    // Timestamps are in seconds from the block's start. Empty unless PluginInfo::takesMidi.
    MidiView midi;

    // Every sounding note is to stop before the block's MIDI (the transport
    // stopped or jumped). Only set when PluginInfo::takesMidi.
    bool allNotesOff = false;

    // Each parameter's value for this block, in the order of K::parameters.
    std::span<const float> parameters;

    // Where the block starts on the song's timeline, in seconds.
    double time = 0.0;

    // The tempo there, in beats a minute. Only when PluginInfo::readsTempo.
    double bpm = 120.0;

    bool playing = false;

    // Rendering offline (an export, a bounce), where a plugin may spend more
    // on each note than it would live.
    bool rendering = false;
};

// What a kernel shares with the rest of the program for as long as the
// plugin lives, if it declares one: K::Shared. A reset makes the kernel new
// but keeps this, so it is the place for what is not the sound's state --
// readings for the window (a gain-reduction meter, a level history), and what
// the message thread hands the audio thread (a ducker's trigger times). Its
// own members say how it is safe to read and write from both threads
// (atomics, a try-locked hand-over). A kernel with one is made from it:
// K (K::Shared&).
struct NoShared {};

template <typename K>
struct SharedOf
{
    using type = NoShared;
};

template <typename K>
    requires requires { typename K::Shared; }
struct SharedOf<K>
{
    using type = typename K::Shared;
};

template <typename K>
using SharedType = typename SharedOf<K>::type;

template <typename K>
constexpr bool hasShared = ! std::is_same_v<SharedType<K>, NoShared>;

// What a plugin says of itself: its name and its parameters. What the
// targets, the song's state and the editors need of it, and all there is of a
// kernel whose sound is carve-core's (RustPort.h makes a PluginKernel of it).
template <typename K>
concept KernelDescription = requires
{
    { K::info } -> std::convertible_to<PluginInfo>;
    { K::parameters } -> std::convertible_to<std::span<const ParameterInfo>>;
    std::tuple_size<std::remove_cvref_t<decltype (K::parameters)>>::value;
};

template <typename K>
concept PluginKernel = KernelDescription<K>
    && (hasShared<K> ? std::constructible_from<K, SharedType<K>&> : std::default_initializable<K>)
    && requires (K kernel, const ProcessSpec& spec, const ProcessBlock& block)
{
    kernel.prepare (spec);
    { kernel.process (block) } noexcept;
};

template <typename K>
constexpr size_t numParameters = std::tuple_size_v<std::remove_cvref_t<decltype (K::parameters)>>;

// One plugin's kernel, made new on every prepare and every reset.
//
// The audio thread calls process(); prepare() and reset() come from elsewhere
// (carve-core's host) and may come while a block is
// being processed. The new kernel is built and prepared outside the lock and
// only the pointer swap is under it, so the audio thread waits at most for
// that swap and never sees a half-built kernel.
template <PluginKernel K>
class Instance
{
public:
    using Shared = SharedType<K>;

    Instance()
    {
        ownShared.emplace();
        shared = &*ownShared;
        start();
    }

    // Playing from another instance's Shared, which must outlive this one:
    // the plugin's window reads that one (its meters), and what the message
    // thread hands the plugin goes there. carve-core plays a plugin so while
    // the Edit's plugin keeps the window (sync/CoreRender.cpp); only one of
    // the two may process at a time.
    explicit Instance (Shared& borrowed)
    {
        shared = &borrowed;
        start();
    }

    // With the parameters' values now, in the order of K::parameters, for
    // ProcessSpec::parameters; empty keeps the last ones given.
    void prepare (const ProcessSpec& newSpec, std::span<const float> parameterValues = {})
    {
        spec = newSpec;
        setValues (parameterValues);
        replace();
    }

    // Start over: a new K, prepared for the same spec. A K holds no reset()
    // of its own, so nothing can be left over from what it played.
    void reset (std::span<const float> parameterValues = {})
    {
        setValues (parameterValues);
        replace();
    }

    void process (const ProcessBlock& block) noexcept
    {
        const juce::SpinLock::ScopedLockType lock (swapLock);
        kernel->process (block);
    }

    const ProcessSpec& getSpec() const noexcept  { return spec; }

    // Outlives every kernel this instance makes (see NoShared above).
    Shared& getShared() noexcept              { return *shared; }
    const Shared& getShared() const noexcept  { return *shared; }

    // Fixed by prepare: a K reports what it was prepared to delay by.
    // In samples, and not always whole ones: an oversampler's halfband filter
    // is late by a fraction of one, and that is what the engine is told.
    double getLatencySamples() const noexcept  { return latencySamples; }
    double getTailSeconds() const noexcept  { return tailSeconds; }

private:
    void start()
    {
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = K::parameters[i].defaultValue;
        replace();
    }

    void setValues (std::span<const float> v)
    {
        for (size_t i = 0; i < values.size() && i < v.size(); ++i)
            values[i] = v[i];
    }

    void replace()
    {
        spec.parameters = values;
        std::unique_ptr<K> fresh;
        if constexpr (hasShared<K>)
            fresh = std::make_unique<K> (*shared);
        else
            fresh = std::make_unique<K>();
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
    std::array<float, numParameters<K>> values {};
    // Before the kernel, which may hold on to it. Its own, or borrowed.
    std::optional<Shared> ownShared;
    Shared* shared = nullptr;
    std::unique_ptr<K> kernel;
    juce::SpinLock swapLock;
    double latencySamples = 0.0;
    double tailSeconds = 0.0;
};

// The same arithmetic as tracktion's dbToGain, so a plugin that moves onto
// this type keeps its levels to the bit.
inline float dbToGain (float db) noexcept
{
    return std::pow (10.0f, db * (1.0f / 20.0f));
}

// And its gainToDb.
inline float gainToDb (float gain) noexcept
{
    return gain > 0.0f ? 20.0f * std::log10 (gain) : -100.0f;
}

// juce::NormalisableRange::setSkewForCentre's skew, for a ParameterInfo.
inline float skewForCentre (float start, float end, float centre) noexcept
{
    return std::log (0.5f) / std::log ((centre - start) / (end - start));
}

} // namespace carve::kernels

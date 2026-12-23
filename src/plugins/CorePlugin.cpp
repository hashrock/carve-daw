#include "CorePlugin.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>

#include "AcousticDrumsPlugin.h"
#include "BassModelPlugin.h"
#include "BitcrusherPlugin.h"
#include "BreakPlugin.h"
#include "BuiltinEffects.h"
#include "BusCompressorPlugin.h"
#include "DelayPlugin.h"
#include "DistortionPlugin.h"
#include "DrumSynthPlugin.h"
#include "DuckerPlugin.h"
#include "ElectricBassPlugin.h"
#include "GabberKickPlugin.h"
#include "LimiterPlugin.h"
#include "MasterAnalyzerKernel.h"
#include "MeteredCompressorPlugin.h"
#include "MultibandCompressorPlugin.h"
#include "MultibandLimiterPlugin.h"
#include "OvertopPlugin.h"
#include "PianoPlugin.h"
#include "PitchShifterPlugin.h"
#include "ReferencePlayerKernel.h"
#include "SamplerPlugin.h"
#include "SfzPlugin.h"
#include "SaturationPlugin.h"
#include "SlatePlugin.h"
#include "SoundFontPlugin.h"
#include "StereoImagerPlugin.h"
#include "UtauPlugin.h"
#include "VocalModelPlugin.h"
#include "LiveShared.h"
#include "PluginIds.h"
#include "WavetablePlugin.h"

#include "kernels/wavetable/RustWavetableEngine.h"

namespace carve::plugins
{

juce::var exactNumber (double value)
{
    char text[40];
    std::snprintf (text, sizeof (text), "%.17g", value);
    return juce::String (text);
}

namespace
{
    juce::var object (std::initializer_list<std::pair<const char*, juce::var>> properties)
    {
        auto* o = new juce::DynamicObject();
        for (const auto& [name, value] : properties)
            o->setProperty (name, value);
        return juce::var (o);
    }

    //==========================================================================
    // What a type's Shared needs beyond the kernel's parameters, and where it
    // comes from. The default: nothing.
    template <typename K>
    struct CoreTraits
    {
        // Only the live Shared (LiveShared) has what it plays: what it
        // holds is made by the plugin's own machinery (the singers' prepared
        // notes) or handed to it by the sync (the break slicer's audio, the
        // ducker's trigger times -- which, played natively, it does not need).
        static constexpr bool needsLiveShared = false;

        // The input channels a sidechain's wires can reach (tracktion's
        // getChannelNames): left and right, for most.
        static constexpr int inputChannels = 2;

        // The non-float state in the tree, into the kernel's Shared: on
        // creation and whenever the tree changes. `borrowed`: the live
        // Shared, which its plugin keeps in step itself.
        static void fromState (const juce::ValueTree&, kernels::SharedType<K>&, bool /*borrowed*/) {}

        // A type may also say what its Shared needs that depends on the rate
        // (a kick rendered at it), with static void atRate (tree, shared,
        // sampleRate, borrowed): run before the kernel is prepared, on the
        // message thread.
    };

    // carve-core plays the ported instruments itself (nativeInstrument);
    // what a type builds from its tree or its generator before it plays (a
    // kick, a wavetable, a sampler's sounds, an SF2 font, a break's loop)
    // goes in the song as its patch (nativePatch).
    //
    // The UTAU singer's snippets are synthesised as the song plays, so
    // they are no patch: carve-core is handed the singer's table at bind
    // (nativeFromShared) and looks each block's triggers up in it, counting
    // the voices that read a snippet as the port's bridge did
    // (carve-core/src/instruments/utau.rs). Its Gain is the Shared's too.
    template <>
    struct CoreTraits<UtauPortKernel>
    {
        static constexpr bool needsLiveShared = true;
        static void fromState (const juce::ValueTree&, UtauKernel::Shared&, bool) {}

        static NativePlugin::FromShared nativeFromShared (const juce::String& modelKey)
        {
            auto shared = LiveShared::find<UtauPortKernel> (modelKey);
            if (shared == nullptr)
                return {};
            NativePlugin::FromShared out;
            out.inputs = &shared->outputGain;
            out.numInputs = 1;
            out.snippets = &shared->nativeTable;
            out.keepAlive = std::move (shared);
            return out;
        }
    };

    // The Modelled Voice's notes are planned ahead by its singer, into the
    // Shared's table, and its live lyric is the Shared's too: played
    // natively, carve-core is handed that table at bind (nativeFromShared)
    // and copies a plan into its voice when a trigger names it, planning
    // live keys itself (carve-core/src/instruments/vocal_model/kernel.rs,
    // VocalModelKernel line for line). It is no RustPort, so it says so.
    template <>
    struct CoreTraits<VocalModelKernel>
    {
        static constexpr bool needsLiveShared = true;
        static constexpr bool native = true;
        static void fromState (const juce::ValueTree&, VocalModelKernel::Shared&, bool) {}

        static NativePlugin::FromShared nativeFromShared (const juce::String& modelKey)
        {
            auto shared = LiveShared::find<VocalModelKernel> (modelKey);
            if (shared == nullptr)
                return {};
            NativePlugin::FromShared out;
            out.plans = &shared->nativeTable;
            out.keepAlive = std::move (shared);
            return out;
        }
    };

    // The loop is not in the tree but the generator's (setBreakSource).
    //
    // Played natively, its patch names the file (with its time, so a file
    // rewritten makes a new patch), the cuts in seconds and, repitched, how
    // many beats the loop lasts at what tempo; the loop is read here and
    // lent (CoreRender.cpp's lendLoop, readBreakFile: the one the window's
    // Shared holds), and carve-core cuts it and works out its rate as
    // setBreakSource does (carve-core/src/instruments/break_slicer.rs,
    // build).
    template <>
    struct CoreTraits<BreakPortKernel>
    {
        static constexpr bool needsLiveShared = true;
        static void fromState (const juce::ValueTree&, kernels::breakslicer::BreakSlicer::Shared&, bool) {}

        static juce::var nativePatch (const juce::ValueTree&, const InstrumentSources& sources)
        {
            const auto& file = sources.breakFile;
            juce::Array<juce::var> slices;
            for (const auto start : sources.breakSlices)
                slices.add (exactNumber (start));
            return object ({ { "path", file == juce::File() ? juce::String() : file.getFullPathName() },
                             { "modified", exactNumber ((double) file.getLastModificationTime().toMilliseconds()) },
                             { "slices", slices },
                             { "beats", exactNumber (sources.breakBeats) },
                             { "bpm", exactNumber (sources.breakBpm) } });
        }
    };

    template <>
    struct CoreTraits<DuckerKernel>
    {
        static constexpr bool needsLiveShared = true;
        static void fromState (const juce::ValueTree&, kernels::ducker::Ducker::Shared&, bool) {}
    };

    template <>
    struct CoreTraits<ElectricBassPortKernel>
    {
        static constexpr bool needsLiveShared = false;
        static void fromState (const juce::ValueTree& state, ElectricBassKernel::Shared& shared, bool borrowed)
        {
            if (! borrowed)
                ElectricBassPlugin::readSwitches (state, shared);
        }
    };

    template <>
    struct CoreTraits<AcousticDrumsPortKernel>
    {
        static constexpr bool needsLiveShared = false;
        static void fromState (const juce::ValueTree& state, AcousticDrumsKernel::Shared& shared, bool borrowed)
        {
            if (! borrowed)
                AcousticDrumsPlugin::readValues (state, shared);
        }
    };

    // A third input, for the trigger. Whether the trigger drives it is the
    // song's to say, not the tree's: setSidechainTrigger, and played
    // natively, its input 0 (carve-core/src/effects/compressor.rs).
    template <>
    struct CoreTraits<CompressorKernel>
    {
        static constexpr bool needsLiveShared = false;
        static constexpr int inputChannels = 3;
        static void fromState (const juce::ValueTree&, kernels::compressor::Compressor::Shared&, bool) {}
        static std::vector<float> nativeInputs (bool sidechain)  { return { sidechain ? 1.0f : 0.0f }; }
    };

    // As the Compressor's.
    template <>
    struct CoreTraits<EqualiserKernel>
    {
        static constexpr bool needsLiveShared = false;
        static constexpr int inputChannels = 3;
        static void fromState (const juce::ValueTree&, kernels::effects::Equaliser::Shared&, bool) {}
        static std::vector<float> nativeInputs (bool sidechain)  { return { sidechain ? 1.0f : 0.0f }; }
    };

    // As the Compressor's. Its other input, what a preview listens to, is
    // never set on one that plays.
    template <>
    struct CoreTraits<MultibandCompressorKernel>
    {
        static constexpr bool needsLiveShared = false;
        static constexpr int inputChannels = 3;
        static void fromState (const juce::ValueTree&, kernels::multiband::MultibandCompressor::Shared&, bool) {}
        static std::vector<float> nativeInputs (bool sidechain)  { return { sidechain ? 1.0f : 0.0f, 0.0f }; }
    };

    // The choices and the tables, as WavetablePlugin hands them over. Only
    // into a Shared of its own: the live one has them already, and handing
    // it the same tables again would build them again.
    //
    // carve-core plays it natively (carve-core/src/instruments/wavetable/
    // port.rs, WavetableKernel line for line), the choices and the tables'
    // sources in its patch: each a factory table by number, or the imported
    // frames as the tree keeps them, which carve-core builds the table from
    // as rust::loadTable has it built.
    template <>
    struct CoreTraits<wt::WavetableKernel>
    {
        static constexpr bool needsLiveShared = false;
        static constexpr bool native = true;

        static juce::var nativePatch (const juce::ValueTree& state, const InstrumentSources&)
        {
            const auto c = wt::readChoices (state);
            auto ints = [] (const auto& values)
            {
                juce::Array<juce::var> out;
                for (const auto v : values)
                    out.add (v);
                return juce::var (out);
            };
            const auto choices = object ({ { "oscOn", ints (c.oscOn) }, { "voices", ints (c.voices) },
                                           { "warp", ints (c.warp) }, { "lfoShape", ints (c.lfoShape) },
                                           { "lfoSync", ints (c.lfoSync) }, { "lfoRetrigger", ints (c.lfoRetrigger) },
                                           { "subOn", c.subOn }, { "subShape", c.subShape }, { "subOctave", c.subOctave },
                                           { "noiseOn", c.noiseOn }, { "filterType", c.filterType },
                                           { "polyphony", c.polyphony }, { "legato", c.legato },
                                           { "bendRange", c.bendRange }, { "modSource", ints (c.modSource) },
                                           { "modDest", ints (c.modDest) } });

            juce::Array<juce::var> tables;
            for (int osc = 0; osc < 2; ++osc)
            {
                const auto samples = wt::loadImportedSamples (state, osc);
                if (samples.empty())
                {
                    tables.add (object ({ { "factory", wt::rust::factoryIndexOf (state, osc) } }));
                    continue;
                }
                // Little endian, whatever this machine is.
                juce::MemoryBlock bytes (samples.size() * 2);
                auto* out = static_cast<std::uint8_t*> (bytes.getData());
                for (size_t i = 0; i < samples.size(); ++i)
                {
                    const auto u = static_cast<std::uint16_t> (samples[i]);
                    out[2 * i] = (std::uint8_t) (u & 0xff);
                    out[2 * i + 1] = (std::uint8_t) (u >> 8);
                }
                tables.add (object ({ { "frames", juce::Base64::toBase64 (bytes.getData(), bytes.getSize()) } }));
            }
            return object ({ { "choices", choices }, { "tables", tables } });
        }

        static void fromState (const juce::ValueTree& state, wt::WavetableKernel::Shared& shared, bool borrowed)
        {
            if (borrowed)
                return;

            shared.choices.publish (std::make_shared<const wt::Choices> (wt::readChoices (state)));

            for (int osc = 0; osc < 2; ++osc)
            {
                auto& exchange = shared.tables[(size_t) osc];
                auto table = wt::rust::loadTable (state, osc).synth;
                if (table != exchange.get())
                    exchange.publish (std::move (table));
            }
        }
    };

    // The kick the tree's patch renders to, at the rate prepared for, as the
    // plugin's own renderKick makes it (GabberKickPlugin). The live one is
    // left as it is if it is at that rate already (any rate plays,
    // resampled, but not as well).
    //
    // Played natively, carve-core renders it itself from the patch the tree
    // holds (readPatch, every number as it is), with the same Rust renderKick
    // calls, at the rate it plays at, off the audio thread
    // (carve-core/src/instruments/gabber_kick, build_kick).
    template <>
    struct CoreTraits<GabberKickPortKernel>
    {
        static constexpr bool needsLiveShared = false;
        static void fromState (const juce::ValueTree&, GabberKickKernel::Shared&, bool) {}

        static juce::var nativePatch (const juce::ValueTree& state, const InstrumentSources&)
        {
            const auto patch = GabberKickPlugin::readPatch (state);
            juce::Array<juce::var> stages;
            for (const auto& s : patch.stages)
            {
                juce::Array<juce::var> points;
                for (const auto& p : s.points)
                    points.add (juce::Array<juce::var> { exactNumber (p.x), exactNumber (p.y) });
                stages.add (object ({ { "enabled", s.enabled }, { "startFreq", exactNumber (s.startFreq) },
                                      { "endFreq", exactNumber (s.endFreq) }, { "startGain", exactNumber (s.startGain) },
                                      { "endGain", exactNumber (s.endGain) }, { "q", exactNumber (s.q) },
                                      { "drive", exactNumber (s.drive) }, { "mix", exactNumber (s.mix) },
                                      { "output", exactNumber (s.output) }, { "shape", (int) s.shape },
                                      { "points", points } }));
            }
            return object ({ { "base", exactNumber (patch.base) }, { "sweep", exactNumber (patch.sweep) },
                             { "pitchDecay", exactNumber (patch.pitchDecay) }, { "attack", exactNumber (patch.attack) },
                             { "duration", exactNumber (patch.duration) }, { "click", exactNumber (patch.click) },
                             { "noise", exactNumber (patch.noise) }, { "gain", exactNumber (patch.gain) },
                             { "normalize", patch.normalize }, { "stages", stages } });
        }
        static void atRate (const juce::ValueTree& state, GabberKickKernel::Shared& shared, double sampleRate, bool borrowed)
        {
            const auto current = borrowed ? shared.kicks.get() : nullptr;
            if (current != nullptr && juce::exactlyEqual (current->sampleRate, sampleRate))
                return;
            shared.kicks.publish (GabberKickPlugin::renderKick (GabberKickPlugin::readPatch (state), sampleRate,
                                                                current != nullptr ? current->revision : 0));
        }
    };

    // The sounds are not in the tree but the generator's (setSamplerSounds).
    //
    // Played natively, its patch lists them as setSamplerSounds reads them
    // (seconds and gains with every digit, and each file's time, so a file
    // rewritten makes a new patch); carve-core cuts each from the file's
    // audio as decoded here and lent to it (CoreRender.cpp's lendAudio,
    // readSamplerFile: the same audio the window's Shared holds), in
    // carve-core/src/instruments/sampler.rs's build.
    template <>
    struct CoreTraits<SamplerPortKernel>
    {
        static constexpr bool needsLiveShared = false;
        static void fromState (const juce::ValueTree&, kernels::sampler::Sampler::Shared&, bool) {}

        static juce::var nativePatch (const juce::ValueTree&, const InstrumentSources& sources)
        {
            juce::Array<juce::var> sounds;
            for (const auto& s : sources.sounds)
                sounds.add (object ({ { "path", s.file.getFullPathName() },
                                      { "modified", exactNumber ((double) s.file.getLastModificationTime().toMilliseconds()) },
                                      { "start", exactNumber (s.startSeconds) }, { "played", exactNumber (s.playedSeconds) },
                                      { "root", s.rootNote }, { "min", s.minNote }, { "max", s.maxNote },
                                      { "gain", exactNumber (s.gainDb) }, { "pan", exactNumber (s.pan) } }));
            return object ({ { "sounds", sounds } });
        }
    };

    // The font is not in the tree but the generator's (setSoundFontSource).
    //
    // Played natively, its patch names the file (with its time, so a file
    // rewritten makes a new patch) and the preset; the font is loaded here
    // and lent (CoreRender.cpp's lendFont, Font::load: one copy, whichever
    // track or window plays it), and carve-core falls back to its first
    // preset as setSoundFontSource does (carve-core/src/instruments/
    // soundfont, build).
    template <>
    struct CoreTraits<SoundFontPortKernel>
    {
        static constexpr bool needsLiveShared = false;
        static void fromState (const juce::ValueTree&, soundfont::SoundFontKernel::Shared&, bool) {}

        static juce::var nativePatch (const juce::ValueTree&, const InstrumentSources& sources)
        {
            const auto& file = sources.soundFont;
            return object ({ { "path", file == juce::File() ? juce::String() : file.getFullPathName() },
                             { "modified", exactNumber ((double) file.getLastModificationTime().toMilliseconds()) },
                             { "bank", sources.bank }, { "program", sources.program } });
        }
    };

    // The instrument is not in the tree but the generator's (setSfzSource).
    //
    // Played natively, its patch names the file (with its time, so a file
    // rewritten makes a new patch); the .sfz is read and its samples decoded
    // here and lent (CoreRender.cpp's lendSfz, loadSfz: the one load the
    // window's Shared holds), laid out as the C++ player reads it.
    template <>
    struct CoreTraits<SfzPortKernel>
    {
        static constexpr bool needsLiveShared = false;
        static void fromState (const juce::ValueTree&, kernels::sfz::SfzKernel::Shared&, bool) {}

        // A controller is offered under the name the instrument gives it,
        // from where the instrument starts it.
        static std::optional<OfferedParameter> offered (const juce::String& modelKey, size_t index)
        {
            using K = kernels::sfz::SfzKernel;
            if (index < K::firstController)
                return OfferedParameter { TRANS (K::parameters[index].name), K::parameters[index].defaultValue };

            if (const auto shared = LiveShared::find<K> (modelKey))
                if (const auto source = shared->source.get(); source != nullptr && source->instrument != nullptr)
                    for (const auto& control : source->instrument->controls)
                        if ((size_t) control.cc == index - K::firstController)
                            return OfferedParameter { control.label, control.initial };
            return {};
        }

        static juce::var nativePatch (const juce::ValueTree&, const InstrumentSources& sources)
        {
            const auto& file = sources.sfz;
            return object ({ { "path", file == juce::File() ? juce::String() : file.getFullPathName() },
                             { "modified", exactNumber ((double) file.getLastModificationTime().toMilliseconds()) } });
        }
    };

    // Of its own, it has nothing to play and passes the mix through (A), as
    // an export of the mix must, whatever is soloed.
    template <>
    struct CoreTraits<ReferencePlayerKernel>
    {
        static constexpr bool needsLiveShared = false;
        static void fromState (const juce::ValueTree&, ReferencePlayerKernel::Shared&, bool) {}
    };

    template <typename K>
    constexpr int inputChannelsOf()
    {
        if constexpr (requires { CoreTraits<K>::inputChannels; })
            return CoreTraits<K>::inputChannels;
        else
            return 2;
    }

    //==========================================================================
    // Whether carve-core plays K natively: an effect or instrument ported to
    // carve-core (kernels::RustPort) whose traits do not keep it hosted, or
    // one whose traits say carve-core has a port of its own (the Wavetable).
    // Natively, a plugin's Shared is only where its meters go: what the live
    // one holds for the hosted path (the ducker's triggers) reaches
    // carve-core in the song (CoreSong.cpp's settings).
    template <typename K>
    constexpr bool isNative()
    {
        if constexpr (requires { CoreTraits<K>::native; })
            return CoreTraits<K>::native;
        else
            return requires { typename K::Original; };
    }

    template <typename K>
    constexpr auto nativePatchOf() -> juce::var (*) (const juce::ValueTree&, const InstrumentSources&)
    {
        if constexpr (requires (const juce::ValueTree& state, const InstrumentSources& sources) { CoreTraits<K>::nativePatch (state, sources); })
            return &CoreTraits<K>::nativePatch;
        else
            return nullptr;
    }

    template <typename K>
    constexpr auto nativeFromSharedOf() -> NativePlugin::FromShared (*) (const juce::String&)
    {
        if constexpr (requires (const juce::String& key) { CoreTraits<K>::nativeFromShared (key); })
            return &CoreTraits<K>::nativeFromShared;
        else
            return nullptr;
    }

    template <typename K>
    std::vector<float> nativeInputsOf (bool sidechain)
    {
        if constexpr (requires { CoreTraits<K>::nativeInputs (sidechain); })
            return CoreTraits<K>::nativeInputs (sidechain);
        else
            return {};
    }

    // An instrument's inputs from its tree, as the hosted path's port read
    // them from a Shared of its own: the tree into the Shared (fromState),
    // then the port's bridge from the Shared into numbers (before).
    template <typename K>
    class KernelLiveInputs final : public LiveInputs,
                                   private juce::ValueTree::Listener
    {
    public:
        using Bridge = typename kernels::DescriptionOf<K>::PortBridge;

        explicit KernelLiveInputs (const juce::ValueTree& tree) : state (tree)
        {
            read();
            state.addListener (this);
        }

        ~KernelLiveInputs() override  { state.removeListener (this); }

        const std::atomic<float>* data() const noexcept override  { return values.data(); }
        size_t size() const noexcept override  { return values.size(); }

    private:
        void read()
        {
            CoreTraits<K>::fromState (state, shared, false);
            Bridge bridge (shared);
            std::array<float, Bridge::numInputs> now {};
            std::span<const double> events;
            bridge.before (kernels::ProcessBlock {}, now, events);
            for (size_t i = 0; i < now.size(); ++i)
                values[i].store (now[i], std::memory_order_relaxed);
        }

        void valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier&) override
        {
            if (tree == state)
                read();
        }

        void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&) override
        {
            if (parent == state)
                read();
        }

        void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int) override
        {
            if (parent == state)
                read();
        }

        juce::ValueTree state;
        kernels::SharedType<K> shared;
        std::array<std::atomic<float>, Bridge::numInputs> values {};
    };

    template <typename K>
    std::unique_ptr<LiveInputs> makeLiveInputs (const juce::ValueTree& state)
    {
        return std::make_unique<KernelLiveInputs<K>> (state);
    }

    // An instrument whose port's bridge hands over inputs: those come from
    // its tree. (An effect's are the song's: nativeInputs. A type whose
    // inputs its Shared holds has them from there: nativeFromShared.)
    template <typename K>
    constexpr auto liveInputsOf() -> std::unique_ptr<LiveInputs> (*) (const juce::ValueTree&)
    {
        if constexpr (nativeFromSharedOf<K>() != nullptr)
            return nullptr;
        else if constexpr (K::info.instrument && requires { kernels::DescriptionOf<K>::PortBridge::numInputs; })
        {
            if constexpr (kernels::DescriptionOf<K>::PortBridge::numInputs > 0)
                return &makeLiveInputs<K>;
            else
                return nullptr;
        }
        else
            return nullptr;
    }

    template <typename K>
    void publishNativeMeters (const juce::String& modelKey, std::span<const float> meters)
    {
        if constexpr (kernels::hasShared<K>)
            if (auto shared = LiveShared::find<K> (modelKey))
                kernels::DescriptionOf<K>::publishMeters (*shared, meters);
    }

    template <typename K>
    std::optional<NativePlugin> nativeOf()
    {
        if constexpr (isNative<K>())
        {
            if constexpr (requires { kernels::DescriptionOf<K>::numMeters; })
                static_assert (kernels::DescriptionOf<K>::numMeters <= maxNativeMeters, "a report the meter ring cannot hold");
            return NativePlugin { .inputChannels = inputChannelsOf<K>(), .readsTempo = K::info.readsTempo,
                                  .hasMeters = kernels::hasShared<K>, .inputs = &nativeInputsOf<K>,
                                  .liveInputs = liveInputsOf<K>(), .publish = &publishNativeMeters<K>,
                                  .patch = nativePatchOf<K>(), .fromShared = nativeFromSharedOf<K>() };
        }
        else
            return std::nullopt;
    }

    std::atomic<bool> nativeEffectsOn { std::getenv ("CARVE_HOSTED_EFFECTS") == nullptr };
    std::atomic<bool> nativeInstrumentsOn { std::getenv ("CARVE_HOSTED_INSTRUMENTS") == nullptr
                                            && std::getenv ("CARVE_LOG_MIDI") == nullptr };

    //==========================================================================
    template <kernels::PluginKernel K>
    class KernelCorePlugin final : public CorePlugin,
                                   private juce::ValueTree::Listener
    {
    public:
        static constexpr size_t numParameters = kernels::numParameters<K>;
        using Shared = kernels::SharedType<K>;

        // `live`: the Shared this plays from, the one the app's plugin of
        // the same tree reads and writes (LiveShared); null for one of its
        // own.
        KernelCorePlugin (const juce::ValueTree& tree, std::shared_ptr<Shared> live)
            : state (tree), keepAlive (std::move (live)), kernel (makeInstance (keepAlive.get()))
        {
            for (size_t i = 0; i < numParameters; ++i)
                ids[i] = juce::Identifier (K::parameters[i].property);

            for (size_t i = 0; i < numParameters; ++i)
                readValue (i);

            CoreTraits<K>::fromState (state, kernel->getShared(), keepAlive != nullptr);
            state.addListener (this);
        }

        ~KernelCorePlugin() override
        {
            state.removeListener (this);
        }

        const kernels::PluginInfo& getInfo() const noexcept override  { return info; }
        int getNumInputChannels() const noexcept override  { return inputChannelsOf<K>(); }
        size_t getNumParameters() const noexcept override  { return numParameters; }
        const kernels::ParameterInfo& getParameterInfo (size_t index) const noexcept override  { return K::parameters[index]; }

        void prepare (double sampleRate, int maxBlockSize) override
        {
            std::array<float, numParameters> now;
            getValues (now);
            if constexpr (requires { CoreTraits<K>::atRate (state, kernel->getShared(), sampleRate, true); })
                CoreTraits<K>::atRate (state, kernel->getShared(), sampleRate, keepAlive != nullptr);
            if (keepAlive == nullptr && atRate != nullptr)
                atRate (kernel->getShared(), sampleRate);
            kernel->prepare ({ sampleRate, maxBlockSize, {} }, now);
            prepared = true;
        }

        bool isPrepared() const noexcept override  { return prepared; }

        double getLatencySamples() const noexcept override  { return kernel->getLatencySamples(); }

        void process (const kernels::ProcessBlock& block) noexcept override
        {
            kernel->process (block);
        }

        int getMidiTranspose (std::span<const float> parameters) const noexcept override
        {
            if constexpr (requires { { K::midiTranspose (parameters) } -> std::convertible_to<int>; })
                return K::midiTranspose (parameters);
            else
                return 0;
        }

        void getValues (std::span<float> out) const noexcept override
        {
            for (size_t i = 0; i < numParameters && i < out.size(); ++i)
                out[i] = values[i].load (std::memory_order_relaxed);
        }

        Shared& getShared() noexcept  { return kernel->getShared(); }

        // What else a Shared of its own takes at the rate prepared for, from
        // outside the tree (a generator's soundfont). Message thread, before
        // prepare.
        void setAtRate (std::function<void (Shared&, double)> fill)  { atRate = std::move (fill); }

    private:
        static constexpr kernels::PluginInfo info = K::info;

        static std::unique_ptr<kernels::Instance<K>> makeInstance (Shared* live)
        {
            if constexpr (kernels::hasShared<K>)
                if (live != nullptr)
                    return std::make_unique<kernels::Instance<K>> (*live);

            return std::make_unique<kernels::Instance<K>>();
        }

        // The property, or the default when the tree has none.
        void readValue (size_t i)
        {
            const auto* property = state.getPropertyPointer (ids[i]);
            values[i].store (property != nullptr ? static_cast<float> (*property) : K::parameters[i].defaultValue,
                             std::memory_order_relaxed);
        }

        void valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property) override
        {
            if (tree != state)
                return;

            for (size_t i = 0; i < numParameters; ++i)
                if (ids[i] == property)
                    readValue (i);

            CoreTraits<K>::fromState (state, kernel->getShared(), keepAlive != nullptr);
        }

        void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&) override
        {
            if (parent == state)
                CoreTraits<K>::fromState (state, kernel->getShared(), keepAlive != nullptr);
        }

        void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int) override
        {
            if (parent == state)
                CoreTraits<K>::fromState (state, kernel->getShared(), keepAlive != nullptr);
        }

        juce::ValueTree state;
        std::shared_ptr<Shared> keepAlive;   // the live Shared the kernel plays from, or null
        std::function<void (Shared&, double)> atRate;
        std::array<juce::Identifier, numParameters> ids;
        std::array<std::atomic<float>, numParameters> values {};
        std::unique_ptr<kernels::Instance<K>> kernel;
        bool prepared = false;
    };

    //==========================================================================
    struct CoreType
    {
        // `live`: play from the Shared kept for the plugin's model id, if
        // there is one. Null when the type needs one and there is none.
        std::function<std::unique_ptr<CorePlugin> (const juce::ValueTree&, const juce::String& key, bool live)> make;
        const kernels::PluginInfo* info = nullptr;
        std::span<const kernels::ParameterInfo> parameters;
        std::optional<NativePlugin> native;   // when carve-core plays it natively
        // For a type whose parameters depend on what it plays; null for the rest.
        std::optional<OfferedParameter> (*offered) (const juce::String& modelKey, size_t index) = nullptr;
    };

    template <typename K>
    constexpr auto offeredOf() -> std::optional<OfferedParameter> (*) (const juce::String&, size_t)
    {
        if constexpr (requires (const juce::String& key) { CoreTraits<K>::offered (key, size_t()); })
            return &CoreTraits<K>::offered;
        else
            return nullptr;
    }

    template <typename K>
    CoreType coreType()
    {
        return { [] (const juce::ValueTree& state, const juce::String& key, bool live) -> std::unique_ptr<CorePlugin>
                 {
                     std::shared_ptr<kernels::SharedType<K>> shared;
                     if constexpr (kernels::hasShared<K>)
                         if (live || CoreTraits<K>::needsLiveShared)
                             shared = LiveShared::find<K> (key);
                     if (CoreTraits<K>::needsLiveShared && shared == nullptr)
                         return nullptr;
                     return std::make_unique<KernelCorePlugin<K>> (state, std::move (shared));
                 },
                 &K::info,
                 std::span<const kernels::ParameterInfo> (K::parameters.data(), kernels::numParameters<K>),
                 nativeOf<K>(),
                 offeredOf<K>() };
    }

    // Every type carve-core plays itself, by the PLUGIN type its tree says.
    const std::map<juce::String, CoreType>& coreTypes()
    {
        static const auto types = []
        {
            std::map<juce::String, CoreType> t;
            auto add = [&t]<typename K> (std::type_identity<K>) { t.emplace (K::info.xmlTypeName, coreType<K>()); };

            add (std::type_identity<BitcrusherKernel>());
            add (std::type_identity<DelayKernel>());
            add (std::type_identity<FilterKernel>());
            add (std::type_identity<ChorusKernel>());
            add (std::type_identity<PhaserKernel>());
            add (std::type_identity<ReverbKernel>());
            add (std::type_identity<EqualiserKernel>());
            add (std::type_identity<DistortionKernel>());
            add (std::type_identity<OvertopKernel>());
            add (std::type_identity<LimiterKernel>());
            add (std::type_identity<PitchShifterKernel>());
            add (std::type_identity<SaturationKernel>());
            add (std::type_identity<StereoImagerKernel>());
            add (std::type_identity<BusCompressorKernel>());
            add (std::type_identity<CompressorKernel>());
            add (std::type_identity<MultibandCompressorKernel>());
            add (std::type_identity<MultibandLimiterKernel>());
            add (std::type_identity<DuckerKernel>());
            add (std::type_identity<SlateKernel>());
            add (std::type_identity<SamplerPortKernel>());
            add (std::type_identity<BreakPortKernel>());
            add (std::type_identity<wt::WavetableKernel>());
            add (std::type_identity<DrumSynthPortKernel>());
            add (std::type_identity<BassModelPortKernel>());
            add (std::type_identity<PianoPortKernel>());
            add (std::type_identity<ElectricBassPortKernel>());
            add (std::type_identity<AcousticDrumsPortKernel>());
            add (std::type_identity<UtauPortKernel>());
            add (std::type_identity<VocalModelKernel>());
            add (std::type_identity<GabberKickPortKernel>());
            add (std::type_identity<SoundFontPortKernel>());
            add (std::type_identity<SfzPortKernel>());
            add (std::type_identity<ReferencePlayerKernel>());
            add (std::type_identity<MasterAnalyzerKernel>());
            return t;
        }();
        return types;
    }
} // namespace

bool isCorePluginType (const juce::String& xmlTypeName)
{
    return coreTypes().count (xmlTypeName) > 0;
}

const kernels::PluginInfo* corePluginInfo (const juce::String& xmlTypeName)
{
    const auto found = coreTypes().find (xmlTypeName);
    return found != coreTypes().end() ? found->second.info : nullptr;
}

std::span<const kernels::ParameterInfo> corePluginParameters (const juce::String& xmlTypeName)
{
    const auto found = coreTypes().find (xmlTypeName);
    return found != coreTypes().end() ? found->second.parameters : std::span<const kernels::ParameterInfo>();
}

std::optional<OfferedParameter> offeredParameter (const juce::String& xmlTypeName, const juce::String& modelKey, size_t index)
{
    const auto found = coreTypes().find (xmlTypeName);
    if (found == coreTypes().end() || index >= found->second.parameters.size())
        return {};
    if (found->second.offered != nullptr)
        return found->second.offered (modelKey, index);

    const auto& p = found->second.parameters[index];
    return OfferedParameter { TRANS (p.name), p.defaultValue };
}

namespace
{
    const NativePlugin* nativePlugin (const juce::String& xmlTypeName, bool instrument)
    {
        const auto found = coreTypes().find (xmlTypeName);
        return found != coreTypes().end() && found->second.native && found->second.info->instrument == instrument
                   ? &*found->second.native : nullptr;
    }
}

const NativePlugin* nativeEffect (const juce::String& xmlTypeName)
{
    return nativeEffectsOn.load (std::memory_order_relaxed) ? nativePlugin (xmlTypeName, false) : nullptr;
}

void setNativeEffects (bool on)
{
    nativeEffectsOn.store (on, std::memory_order_relaxed);
}

const NativePlugin* nativeInstrument (const juce::String& xmlTypeName)
{
    return nativeInstrumentsOn.load (std::memory_order_relaxed) ? nativePlugin (xmlTypeName, true) : nullptr;
}

void setNativeInstruments (bool on)
{
    nativeInstrumentsOn.store (on, std::memory_order_relaxed);
}

LiveParameters::LiveParameters (const juce::ValueTree& tree, std::span<const kernels::ParameterInfo> table)
    : state (tree), parameters (table), values (std::make_unique<std::atomic<float>[]> (table.size()))
{
    static_assert (sizeof (std::atomic<float>) == sizeof (float) && std::atomic<float>::is_always_lock_free);
    for (const auto& p : parameters)
        ids.emplace_back (p.property);
    for (size_t i = 0; i < parameters.size(); ++i)
        read (i);
    state.addListener (this);
}

LiveParameters::~LiveParameters()
{
    state.removeListener (this);
}

void LiveParameters::read (size_t i)
{
    // As KernelCorePlugin reads them: the property, or the default.
    const auto* property = state.getPropertyPointer (ids[i]);
    values[i].store (property != nullptr ? static_cast<float> (*property) : parameters[i].defaultValue,
                     std::memory_order_relaxed);
}

void LiveParameters::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree != state)
        return;
    for (size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == property)
            read (i);
}

std::unique_ptr<CorePlugin> makeCorePlugin (const juce::ValueTree& state, const juce::String& modelKey, bool ownShared)
{
    const auto found = coreTypes().find (state[plugins::ids::type].toString());
    if (found == coreTypes().end())
        return nullptr;

    return found->second.make (state, modelKey, ! ownShared);
}

std::vector<SidechainWire> guessSidechainWires (int numInputs)
{
    // As tracktion's Plugin::guessSidechainRouting chose them, so songs from
    // before carve-core route as they did.
    switch (numInputs)
    {
        case 1:  return { { 0, 0 }, { 1, 0 } };
        case 2:  return { { 0, 0 }, { 1, 0 }, { 2, 1 }, { 3, 1 } };
        case 3:  return { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 2 } };
        default: return { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 } };
    }
}

bool setSidechainTrigger (CorePlugin& plugin, bool trigger)
{
    const auto set = [&plugin, trigger]<typename K> (std::type_identity<K>)
    {
        auto* compressor = dynamic_cast<KernelCorePlugin<K>*> (&plugin);
        if (compressor != nullptr)
            compressor->getShared().useSidechain.store (trigger, std::memory_order_relaxed);
        return compressor != nullptr;
    };
    return set (std::type_identity<CompressorKernel>()) || set (std::type_identity<MultibandCompressorKernel>())
        || set (std::type_identity<EqualiserKernel>());
}

std::vector<SidechainWire> sidechainWiresOf (const juce::ValueTree& state)
{
    std::vector<SidechainWire> wires;
    for (const auto& wire : state.getChildWithName (plugins::ids::SIDECHAINCONNECTIONS))
        wires.push_back ({ (int) wire[plugins::ids::srcChan], (int) wire[plugins::ids::dstChan] });
    return wires;
}

bool setSoundFontSource (CorePlugin& plugin, const juce::File& file, int bank, int program)
{
    auto* player = dynamic_cast<KernelCorePlugin<SoundFontPortKernel>*> (&plugin);
    if (player == nullptr)
        return false;

    // As SoundFontPlugin::setSource: the font read once per file, and a
    // preset it lacks falling back to its first.
    player->setAtRate ([file, bank, program] (soundfont::SoundFontKernel::Shared& shared, double sampleRate)
    {
        auto font = file == juce::File() || ! file.existsAsFile() ? nullptr : soundfont::Font::load (file);
        auto playBank = bank, playProgram = program;
        if (font != nullptr && ! font->presets.empty()
             && std::none_of (font->presets.begin(), font->presets.end(),
                              [&] (const soundfont::Preset& p) { return p.bank == bank && p.program == program; }))
        {
            playBank = font->presets.front().bank;
            playProgram = font->presets.front().program;
        }
        auto source = soundfont::makeSource (font, playBank, playProgram, sampleRate, 1);
        if (source == nullptr)
            source = soundfont::makeSource (nullptr, 0, 0, 44100.0, 1);
        shared.source.publish (std::move (source));
    });
    return true;
}

bool setSfzSource (CorePlugin& plugin, const juce::File& file)
{
    auto* player = dynamic_cast<KernelCorePlugin<SfzPortKernel>*> (&plugin);
    if (player == nullptr)
        return false;

    setSfzSource (player->getShared(), file);
    return true;
}

bool setSamplerSounds (CorePlugin& plugin, const std::vector<SamplerSoundSpec>& specs)
{
    if (auto* sampler = dynamic_cast<KernelCorePlugin<SamplerPortKernel>*> (&plugin))
    {
        setSamplerSounds (sampler->getShared(), specs);
        return true;
    }
    return false;
}

//==============================================================================
namespace
{
    // tracktion's AutomationCurve::getBezierYFromX, which old songs'
    // automation was played by: the one control point's curve, solved for x.
    float bezierYFromX (double x, double x1, float y1, double xb, float yb, double x2, float y2)
    {
        if (juce::exactlyEqual (x1, x2) || juce::exactlyEqual (y1, y2))
            return y1;

        auto a = x1 - 2 * xb + x2;
        auto b = -2 * x1 + 2 * xb;
        auto c = x1 - x;

        double t;

        if (juce::exactlyEqual (a, 0.0))
        {
            t = -c / b;
        }
        else
        {
            t = (-b + std::sqrt (b * b - 4 * a * c)) / (2 * a);

            if (t < 0.0f || t > 1.0f)
                t = (-b - std::sqrt (b * b - 4 * a * c)) / (2 * a);
        }

        return (float) ((std::pow (1 - t, 2) * y1) + 2 * t * (1 - t) * yb + std::pow (t, 2) * y2);
    }

    // tracktion's AutomationCurve, on its points (getBezierPoint,
    // getBezierEnds), in seconds.
    struct CurvePoints
    {
        const std::vector<AutomationStream::Point>& points;

        double time (int i) const            { return points[(size_t) i].seconds; }
        float value (int i) const            { return points[(size_t) i].value; }
        float curve (int i) const            { return points[(size_t) i].curve; }
        int size() const                     { return (int) points.size(); }

        std::pair<double, float> bezierPoint (int index) const
        {
            auto x1 = time (index);
            auto y1 = value (index);
            auto x2 = time (index + 1);
            auto y2 = value (index + 1);
            auto c = juce::jlimit (-1.0f, 1.0f, curve (index) * 2.0f);

            if (y2 > y1)
            {
                auto run = x2 - x1;
                auto rise = y2 - y1;
                auto xc = x1 + run / 2;
                auto yc = y1 + rise / 2;
                const double shift = run / 2 * -c;   // apart from the sum, as tracktion's TimeDuration made it
                return { xc - shift, yc + rise / 2 * -c };
            }

            auto run = x2 - x1;
            auto rise = y1 - y2;
            auto xc = x1 + run / 2;
            auto yc = y2 + rise / 2;
            const double shift = run / 2 * -c;
            return { xc - shift, yc - rise / 2 * -c };
        }

        void bezierEnds (int index, double& x1out, float& y1out, double& x2out, float& y2out) const
        {
            auto x1 = time (index);
            auto y1 = value (index);
            auto c = curve (index);
            auto x2 = time (index + 1);
            auto y2 = value (index + 1);

            auto minic = (std::abs (c) - 0.5f) * 2.0f;
            auto run = (minic) * (x2 - x1);
            auto rise = (minic) * ((y2 > y1) ? (y2 - y1) : (y1 - y2));

            if (c > 0.0f)
            {
                x1out = x1 + run;
                y1out = y1;
                x2out = x2;
                y2out = (y1 < y2) ? (y2 - rise) : (y2 + rise);
            }
            else
            {
                x1out = x1;
                y1out = (y1 < y2) ? (y1 + rise) : (y1 - rise);
                x2out = x2 - run;
                y2out = y2;
            }
        }

        // getValueAt (0): every point is at or after the start.
        float valueAtStart() const  { return value (0); }
    };
}

AutomationStream::AutomationStream (std::vector<Point> curvePoints, juce::Range<float> valueRange)
    : range (valueRange)
{
    if (curvePoints.empty())
        return;

    // AutomationCurve::addPoint keeps them in time order, a point after
    // those at its time.
    std::stable_sort (curvePoints.begin(), curvePoints.end(),
                      [] (const Point& a, const Point& b) { return a.seconds < b.seconds; });

    // AutomationIterator::interpolate, line for line.
    const CurvePoints curve { curvePoints };
    firstValue = curve.valueAtStart();
    const auto timeDelta = 1.0 / 100.0;
    const double minValueDelta = (range.getLength()) / 256.0;

    int curveIndex = 0;
    int lastCurveIndex = -1;
    double t = 0.0;
    float lastValue = 1.0e10;
    auto lastTime = curve.time (curve.size() - 1) + 1.0;
    double t1 = 0.0;
    auto t2 = curve.time (0);
    float v1 = curve.valueAtStart();
    float v2 = v1;
    float vp = v2;
    float c = 0;
    std::pair<double, float> bp;
    double x1end = 0;
    double x2end = 0;
    float y1end = 0;
    float y2end = 0;

    while (t < lastTime)
    {
        while (t >= t2)
        {
            if (curveIndex >= curve.size() - 1)
            {
                t1 = t2;
                v1 = v2;
                t2 = lastTime;
                break;
            }

            t1 = t2;
            v1 = v2;
            c = curve.curve (curveIndex);

            if (c != 0.0f)
            {
                bp = curve.bezierPoint (curveIndex);

                if (c < -0.5 || c > 0.5)
                    curve.bezierEnds (curveIndex, x1end, y1end, x2end, y2end);
            }

            t2 = curve.time (++curveIndex);
            v2 = curve.value (curveIndex);
        }

        float v = v2;

        if (! juce::exactlyEqual (t2, t1))
        {
            if (c == 0.0f)
            {
                v = v1 + (v2 - v1) * (float) ((t - t1) / (t2 - t1));
            }
            else if (c >= -0.5 && c <= 0.5)
            {
                v = bezierYFromX (t, t1, v1, bp.first, bp.second, t2, v2);
            }
            else
            {
                if (t >= t1 && t <= x1end)
                    v = v1;
                else if (t >= x2end && t <= t2)
                    v = v2;
                else
                    v = bezierYFromX (t, x1end, y1end, bp.first, bp.second, x2end, y2end);
            }
        }

        if (std::abs (v - lastValue) >= minValueDelta || curveIndex != lastCurveIndex)
        {
            if (points.size() >= 1 && t - points.back().time > timeDelta * 10)
                points.push_back ({ t - timeDelta, vp });

            points.push_back ({ t, v });
            lastValue = v;
            lastCurveIndex = curveIndex;
        }

        vp = v;
        t = t + timeDelta;
    }

}

int AutomationStream::updateIndex (double newTime) const noexcept
{
    auto newIndex = currentIndex;

    if (! juce::isPositiveAndBelow (newIndex, (int) points.size()))
        newIndex = 0;

    if (newIndex > 0 && points[(size_t) newIndex].time >= newTime)
    {
        --newIndex;

        while (newIndex > 0 && points[(size_t) newIndex].time >= newTime)
            --newIndex;
    }
    else
    {
        while (newIndex < (int) points.size() - 1 && points[(size_t) newIndex + 1].time < newTime)
            ++newIndex;
    }
    return newIndex;
}

float AutomationStream::valueAt (double seconds) noexcept
{
    if (points.empty())
        return 0.0f;

    // AutomationIterator::setPositionInterpolated.
    const auto newTime = seconds;
    const auto newIndex = updateIndex (newTime);

    if (currentIndex != newIndex)
    {
        currentIndex = newIndex;
        currentValue = points[(size_t) newIndex].value;
    }

    if (newTime >= points[0].time && newIndex < (int) points.size() - 1)
    {
        const auto& p1 = points[(size_t) newIndex];
        const auto& p2 = points[(size_t) newIndex + 1];

        const auto t = newTime;
        const auto t1 = p1.time;
        const auto t2 = p2.time;

        currentValue = std::lerp (p1.value, p2.value, float ((t - t1) / (t2 - t1)));
    }

    return range.clipValue (currentValue);
}

} // namespace carve::plugins

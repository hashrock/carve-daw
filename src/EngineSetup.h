#pragma once

#include <memory>

#include <tracktion_engine/tracktion_engine.h>

#include "plugins/DelayPlugin.h"
#include "plugins/EffectTypes.h"
#include "plugins/DistortionPlugin.h"
#include "plugins/DrumSynthPlugin.h"
#include "plugins/GabberKickPlugin.h"
#include "plugins/AcousticDrumsPlugin.h"
#include "plugins/ElectricBassPlugin.h"
#include "plugins/PianoPlugin.h"
#include "plugins/WavetablePlugin.h"
#include "plugins/BassModelPlugin.h"
#include "plugins/SoundFontPlugin.h"
#include "plugins/BreakPlugin.h"
#include "plugins/UtauPlugin.h"
#include "plugins/VocalModelPlugin.h"
#include "plugins/LimiterPlugin.h"
#include "plugins/BusCompressorPlugin.h"
#include "plugins/ReferencePlayerPlugin.h"
#include "plugins/MasterAnalyzerPlugin.h"
#include "plugins/StereoImagerPlugin.h"
#include "plugins/PitchShifterPlugin.h"
#include "plugins/MeteredCompressorPlugin.h"
#include "plugins/OvertopPlugin.h"
#include "plugins/NoteMonitorPlugin.h"
#include "plugins/SlatePlugin.h"
#include "plugins/SamplerPlugin.h"
#include "plugins/SaturationPlugin.h"
#include "plugins/BitcrusherPlugin.h"
#include "plugins/DuckerPlugin.h"
#include "plugins/HostedPlugin.h"
#include "plugins/PluginHost.h"

namespace te = tracktion;

namespace carve
{

// tracktion derives the settings folder from the name the Engine is built with,
// so this is what decides where the scanned plugin list, device setup and the
// rest are kept. The GUI and the renderer are one application and must agree:
// when they passed different names they silently kept separate stores, and a
// plugin list built by "carve-render --scan" was invisible to the GUI.
inline constexpr const char* applicationName = "Carve DAW";

// The app never records, so it has no reason to open an audio input — and
// opening one is actively dangerous with JUCE 8.0.6 on macOS.
//
// When the default input and output are different devices, JUCE builds an
// AudioIODeviceCombiner and asks both for the same block size. If a device
// refuses that size, CoreAudioInternal::reopen() sizes its de-interleave temp
// buffers from the device's real block size (via updateDetailsFromDevice ->
// allocateTempBuffers) but then "bodges" bufferSize back to the *requested*
// size without reallocating. The next audio callback de-interleaves the
// requested number of samples into the smaller buffer and corrupts the heap;
// the process then dies in whatever allocates next.
//
// A Bluetooth headset triggers this reliably: its input runs at 16kHz / 320
// frames while 512 is requested, so 512 floats go into a 324-float buffer.
struct PlaybackOnlyEngineBehaviour : te::EngineBehaviour
{
    bool shouldOpenAudioInputByDefault() override  { return false; }

    // The offline renderer runs the node graph on (this - 1) worker threads,
    // and parallel execution sums in whatever order blocks finish -- float
    // addition is not associative, so two renders of the same song differ in
    // the low bits. The CLI renders single-threaded so its output is
    // bit-reproducible and regression-testable; the GUI keeps its threads,
    // because live playback shares this number.
    int getNumberOfCPUsToUseForAudio() override
    {
        return singleThreadedAudio ? 1 : te::EngineBehaviour::getNumberOfCPUsToUseForAudio();
    }

    bool singleThreadedAudio = false;

    // The piano roll previews notes through AudioTrack::playGuideNote, which
    // is gated on this flag -- and its default is false, which silently
    // swallowed every preview. The transport does not need to be rolling:
    // guide notes ride the live MIDI path, which runs whenever a playback
    // context exists (previewNote allocates one on demand).
    bool shouldPlayMidiGuideNotes() override  { return true; }

    // Audio clips play through WaveNodeRealTime with libsamplerate's best sinc
    // converter. tracktion's defaults send them through a proxy-capable
    // WaveNode instead, whose Lagrange interpolator re-derives its ratio from
    // a whole number of source frames every block: for a file at another rate
    // than the engine the read position wobbles by up to half a sample, tens
    // of times a second. A 1kHz tone from a 48kHz file rendered at 44.1kHz
    // came out with sidebands at -37dB every ~19Hz either side and the top
    // octave down 2-5dB -- and a 44.1kHz sample on a 48kHz interface is the
    // everyday case. Proxies are for time-stretching, which Carve's clips
    // never do. A file already at the engine's rate still plays bit-for-bit
    // (patches/tracktion-wave-clip-sinc-only-when-resampling.patch), and
    // without the two samples of delay the old reader added.
    ClipDefaults getClipDefaults() override
    {
        auto defaults = te::EngineBehaviour::getClipDefaults();
        defaults.resamplingQuality = te::ResamplingQuality::sincBest;
        defaults.useProxyFile = false;
        return defaults;
    }

    // Every MIDI clip plays through a LoopingMidiNode rather than the older
    // MidiNode, which is what tracktion picks unless this is cleared
    // (createNodeForMidiClip keys on canUseProxy). Only the former keeps an
    // ActiveNoteList across graph rebuilds: it turns off a note deleted while
    // it sounded, and the track's CombiningNode turns off the notes of a clip
    // whose node is gone from the rebuilt graph. The MidiNode derives its
    // note-offs from whatever sequence it has now, so a deleted note or clip
    // rang on for ever. Every clip added to an Edit passes through here,
    // however it was made; carve-render --check-note-offs is the check.
    void newClipAdded (te::Clip& clip, bool) override
    {
        if (auto midi = dynamic_cast<te::MidiClip*> (&clip))
            midi->setUsesProxy (false);
    }

    // tracktion ships a mixing desk's worth of limits: four plugins on the
    // master, sixteen on a track. The master's four include its own fader, so
    // the app's own master chain ran out after three inserts -- and ran out
    // silently, the model keeping an effect the engine had refused. A song
    // whose master carries a limiter, an EQ and a compressor is not an
    // unusual song, and the per-track figure is just as easy to reach with a
    // sampler, a note monitor, a fader and a handful of inserts.
    //
    // The numbers below are what a modern machine can chew through rather
    // than what a 2003 desk could: nothing here allocates per slot until a
    // plugin is actually in one.
    te::EditLimits getEditLimits() override
    {
        auto limits = te::EngineBehaviour::getEditLimits();
        limits.maxNumMasterPlugins = 32;
        limits.maxPluginsOnTrack = 64;
        return limits;
    }

    // The app opens the sound card itself (app/AudioDevices.h) and hands
    // tracktion its blocks through the hosted interface: tracktion must not
    // open the device first, or save the one it found over the user's.
    bool autoInitialiseDeviceManager() override  { return ! deviceFromHost; }

    bool deviceFromHost = false;

    PlaybackOnlyEngineBehaviour (bool singleThreadedAudioToUse, bool deviceFromHostToUse)
        : singleThreadedAudio (singleThreadedAudioToUse), deviceFromHost (deviceFromHostToUse) {}

    // Third-party plugins are Carve's own business now (plugins/PluginHost.h),
    // not tracktion's PluginManager's; held here so the list and the formats
    // live as long as the engine.
    plugins::PluginHost::Ptr pluginHost;
};

// The engine hands long jobs (rendering) to the UI to run behind a progress
// bar. With no UI to put one in, run them inline on the calling thread — the
// default implementation is a jassertfalse that silently does nothing, which
// would make Renderer::renderToFile return an empty file.
struct HeadlessUIBehaviour : te::UIBehaviour
{
    void runTaskWithProgressBar (te::ThreadPoolJobWithProgress& job) override
    {
        while (job.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
        {}
    }
};

// The app was called Orionish TE before, and tracktion derives its settings
// folder from the name -- so a rename would silently orphan the scanned plugin
// list, the blacklist that keeps a crashing plugin out, and the device setup.
// Moved once, only when there is nothing in the new place to overwrite.
inline void migrateSettingsFromFormerName()
{
    auto library = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
    auto current = library.getChildFile (applicationName);
    auto former = library.getChildFile ("Orionish TE");

    if (! current.exists() && former.isDirectory())
        former.copyDirectoryTo (current);
}

inline std::unique_ptr<te::Engine> createEngine (std::unique_ptr<te::UIBehaviour> uiBehaviour = nullptr,
                                                 bool scanPluginsOutOfProcess = false,
                                                 bool singleThreadedAudio = false,
                                                 bool deviceFromHost = false)
{
    migrateSettingsFromFormerName();

    auto engine = std::make_unique<te::Engine> (
        applicationName, std::move (uiBehaviour),
        std::make_unique<PlaybackOnlyEngineBehaviour> (singleThreadedAudio, deviceFromHost));

    // The scanned plugins: Carve's own list, taken over from tracktion's the
    // first time. Scans run in a child process where there is a message loop
    // to talk to one (the app); the console renderer scans in-process.
    {
        plugins::PluginHost::Ptr host;
        host->restore (juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                           .getChildFile (applicationName));   // AppSettings::getFolder's

        if (scanPluginsOutOfProcess)
            host->scanInChildProcess();
    }

    // Our own plugins, registered like tracktion's own internal ones so they
    // are created from a song by type name and need no plugin scan.
    // Every insert of our own, from its row (see plugins/EffectTypes.h).
    plugins::registerEffectTypes (engine->getPluginManager());

    engine->getPluginManager().createBuiltInType<plugins::ReferencePlayerPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::MasterAnalyzerPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::DrumSynthPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::GabberKickPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::AcousticDrumsPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::ElectricBassPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::PianoPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::WavetablePlugin>();
    engine->getPluginManager().createBuiltInType<plugins::BassModelPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::SoundFontPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::BreakPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::UtauPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::VocalModelPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::NoteMonitorPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::SlatePlugin>();
    engine->getPluginManager().createBuiltInType<plugins::SamplerPlugin>();
    engine->getPluginManager().createBuiltInType<plugins::HostedPlugin>();

    return engine;
}

} // namespace carve

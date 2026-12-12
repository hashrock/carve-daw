#include <cstring>
#include <optional>

#include "EngineSetup.h"
#include "plugins/PluginHost.h"
#include "model/DemoSong.h"
#include "model/SampleSongs.h"
#ifdef CARVE_RUST_WAVETABLE
 #include "sync/CoreRender.h"
#endif
#include "sync/EditSync.h"
#include "sync/EffectChains.h"
#include "sync/RenderPreroll.h"
#include "export/AudioEncoder.h"
#include "NoteOffPlayback.h"
#include "SignalPathChecks.h"
#include "DuckerCheck.h"
#include "DryReplayCheck.h"
#include "CoreExportCheck.h"
#include "CorePlaybackCheck.h"
#include "ReinitialiseCheck.h"
#include "RustPortsCheck.h"
#include "WavetableAnalysis.h"
#include "WebGenerators.h"
#include "VideoExportCheck.h"
#include "PresetAudition.h"
#include "UtauResynthesis.h"
#include "UtauMemoryBench.h"
#include "EnglishSinging.h"

namespace
{

// What a render is at, unless --rate says otherwise.
//
// A constant rather than the audio device's, which is what this used to use.
// The device rate depends on whether the GUI happens to be holding the
// hardware, so the same song rendered twice could come out at 44.1k once and
// 48k the next time -- and a bit-identical render (see docs/DEVELOPMENT.md) is no use
// as a regression check if the two files are not even the same length.
constexpr double defaultSampleRate = 44100.0;

// Below this the render is not audio, and above it the engine is being asked
// for something no format here writes.
constexpr double minSampleRate = 8000.0;
constexpr double maxSampleRate = 384000.0;

// Fixed for the same reason as the sample rate, and there is no option for it
// because nothing about the result should depend on it. It came from the
// audio device too -- and the device setup is stored under the same
// application name the GUI uses, so changing the buffer size in the GUI moved
// the block boundaries the CLI renders on. Anything evaluated per block
// (automation ramps, modulators, a plugin's own smoothing) lands differently
// either side of that, which is exactly the low-bit drift the single-threaded
// render exists to rule out.
constexpr int renderBlockSize = 512;

void printUsage()
{
    std::cout << "carve-render - Carve (tracktion_engine) headless renderer\n"
                 "\n"
                 "Usage:\n"
                 "  carve-render --demo <out.wav>          render the built-in demo song\n"
                 "  carve-render --sample <name> <out.wav> render one of the sample songs\n"
                 "        (a substring of its name, or its number; --sample with no name lists them)\n"
                 "  carve-render --write-demo <out.carve>  write the demo song as a project file\n"
                 "  carve-render <song.carve> <out.wav>    render an Carve project file\n"
                 "  carve-render <in.tracktionedit> <out.wav>  render a raw tracktion edit\n"
                 "  carve-render --scan                    scan VST3/AU plugins (cached in settings)\n"
                 "  carve-render --plugin-demo <name> <out.wav>\n"
                 "        render the demo song using the named (substring-matched) instrument plugin\n"
                 "  carve-render --check-note-offs         play a song and delete what is sounding;\n"
                 "        exits with the number of notes left ringing (see tests/NoteOffPlayback.cpp)\n"
                 "  carve-render --check-utau-resynthesis <voicebank folder>\n"
                 "        edit a sung part note by note and count what is synthesised again;\n"
                 "        exits with the number of unexpected counts (see tests/UtauResynthesis.cpp)\n"
                 "  carve-render --bench-utau-memory <voicebank folder> [phrases] [beats a note] [analysis cache MB]\n"
                 "        sing a part and print how much memory the singer holds (see tests/UtauMemoryBench.cpp)\n"
                 "  carve-render --check-signal-path       render test signals through the mixer, resamplers\n"
                 "        and effects; exits with the number of failed checks (see tests/SignalPathChecks.cpp)\n"
                 "  carve-render --check-reinitialise      render every instrument and effect again after\n"
                 "        initialising it again, with a second instance, and after reset() alone while it stays\n"
                 "        initialised; exits with the number of types\n"
                 "        that sound different (see tests/ReinitialiseCheck.cpp). With CARVE_REINITIALISE_DUMP=<dir>\n"
                 "        it also writes each type's renders there, to compare two builds with cmp\n"
                 "  carve-render --check-rust-ports        play each kernel ported to carve-core through its\n"
                 "        C++ original and its Rust port and compare them sample for sample; exits with\n"
                 "        the number of types that differ (see tests/RustPortsCheck.cpp)\n"
                 "  carve-render --check-dry-replay <song.carve>\n"
                 "        analyse the song in full and again from its tracks' dry signals (before the\n"
                 "        effects), turn an effect's knob and do both again; prints the times, exits with\n"
                 "        the number of failed checks (see tests/DryReplayCheck.cpp; needs carve-core)\n"
                 "  carve-render --check-core-playback [song.carve]\n"
                 "        play the song (or each sample song) with carve-core on the audio device, as\n"
                 "        CARVE_CORE_PLAYBACK does in the app: against its export, handed over again while\n"
                 "        it plays, a fader moved, a loop, silence while stopped, a key played live; exits\n"
                 "        with the number of failed checks (see tests/CorePlaybackCheck.cpp; needs carve-core)\n"
                 "  carve-render --check-core-export [song.carve]\n"
                 "        export the song (or each sample song) with carve-core and with tracktion, as the\n"
                 "        Export window and a bounce do: the mix, a range from the middle, every stem; exits\n"
                 "        with the number of failed checks (see tests/CoreExportCheck.cpp; needs carve-core)\n"
                 "  carve-render --check-ducker <folder>   render a Kick Designer loop and a bass through the\n"
                 "        Ducker, measure the bass's level against the DSP; WAVs and levels.csv go in the\n"
                 "        folder, exits with the number of failed checks (see tests/DuckerCheck.cpp)\n"
                 "  carve-render --audition-presets <folder> [filter] [--compare <earlier folder>] [--state <file>...]\n"
                 "        render every built-in instrument's factory presets, one WAV each, and print\n"
                 "        their peak, RMS, low end and CPU time; presets.md / .json and index.html (with\n"
                 "        players) go in the folder. --compare: which presets sound different from an\n"
                 "        earlier run, and by how much. --state: play these plugin states (a song's\n"
                 "        <PLUGIN> element, a .carvepreset) instead (see tests/PresetAudition.cpp)\n"
                 "  carve-render --sing-english <out.wav> \"<lyrics>\"\n"
                 "        sing English lyrics with Modelled Voice (EN), print where each sound falls,\n"
                 "        and write the song beside the WAV as .carve (see tests/EnglishSinging.cpp)\n"
                 "  carve-render --analyse-wavetables <folder>\n"
                 "        measure how each factory wavetable changes along Position, and render a sweep\n"
                 "        and a velocity run of each, with report.html (see tests/WavetableAnalysis.cpp)\n"
                 "  carve-render --dump-web-generators <out.json>\n"
                 "        write what the web playground needs about the generators carve-core plays:\n"
                 "        parameters, choices and factory presets (see tests/WebGenerators.cpp)\n"
                 "  carve-render --list-device-types\n"
                 "        list the audio device types this build offers and the outputs each finds\n"
                 "  carve-render --check-video <out.mp4>\n"
                 "        write a two-second test card with this build's video encoder; exits 2 when\n"
                 "        there is none on this machine (see tests/VideoExportCheck.cpp)\n"
                 "\n"
                 "Options:\n"
                 "  --rate <hz>    sample rate of the rendered file (default 44100)\n"
                 "  --game-loop    render from the song's start to the end of its LOOP range,\n"
                 "                 and (for .ogg) write LOOPSTART / LOOPLENGTH in samples\n"
                 "  --no-mastering leave the song's mastering chain out (it is rendered by\n"
                 "                 default, as an export from the app does)\n"
                 "\n"
                 "The output's extension picks the format: .ogg writes Ogg Vorbis (192 kbps),\n"
                 ".m4a AAC and .mp3 MP3 where this machine has an encoder for them (exits 2\n"
                 "when it has not), anything else 24-bit WAV.\n";
}

// The rate every render in this process runs at. Set once from the command
// line before anything renders; a global because it is a property of the run
// rather than of any one of the render entry points, all of which would
// otherwise have to thread it through unchanged.
double renderSampleRate = defaultSampleRate;

// --game-loop: the same kind of run-wide setting as the rate.
bool renderGameLoop = false;

// --no-mastering: render the song without its mastering chain, the way the
// export window's "Through the mastering chain" box does when unticked.
bool renderMastering = true;

bool takeMasteringOption (juce::StringArray& args)
{
    const auto index = args.indexOf ("--no-mastering");

    if (index >= 0)
    {
        renderMastering = false;
        args.remove (index);
    }

    return true;
}

// --core: render through carve-core (sync/CoreRender.h) rather than
// tracktion's graph. Only in a build with CARVE_RUST_WAVETABLE. An output
// ending in .json gets carve-core's mix analysis instead of the audio.
bool renderWithCarveCore = false;

// --only <generator name>: every other generator muted, to compare one
// track's sound at a time.
juce::String renderOnly;

bool takeCoreOption (juce::StringArray& args)
{
    const auto index = args.indexOf ("--core");

    if (index >= 0)
    {
        renderWithCarveCore = true;
        args.remove (index);
    }

    if (const auto only = args.indexOf ("--only"); only >= 0)
    {
        if (only + 1 >= args.size())
        {
            std::cerr << "--only needs a generator name\n";
            return false;
        }
        renderOnly = args[only + 1];
        args.removeRange (only, 2);
    }

    return true;
}

bool takeGameLoopOption (juce::StringArray& args)
{
    const auto index = args.indexOf ("--game-loop");

    if (index >= 0)
    {
        renderGameLoop = true;
        args.remove (index);
    }

    return true;
}

// Pulls "--rate <hz>" out of the argument list, leaving the positional
// arguments behind for the command dispatch to read as it always has.
// Returns false with a message written for a missing or nonsensical value,
// rather than quietly rendering at the default.
bool takeSampleRateOption (juce::StringArray& args)
{
    const auto index = args.indexOf ("--rate");
    if (index < 0)
        return true;

    if (index + 1 >= args.size())
    {
        std::cerr << "--rate needs a sample rate in Hz\n";
        return false;
    }

    const auto value = args[index + 1].getDoubleValue();
    if (value < minSampleRate || value > maxSampleRate)
    {
        std::cerr << "Sample rate out of range (" << (int) minSampleRate << ".."
                  << (int) maxSampleRate << " Hz): " << args[index + 1] << "\n";
        return false;
    }

    renderSampleRate = value;
    args.removeRange (index, 2);
    return true;
}

juce::File resolveFile (const juce::String& path)
{
    return juce::File::getCurrentWorkingDirectory().getChildFile (path);
}

// Offset of a named chunk's payload in a RIFF/WAVE file, or nothing if the
// file has no such chunk. Walked properly rather than searched for: "bext"
// can occur inside audio data, and tracktion's own scan (applyBWAVStartTime)
// takes the *last* match in the first 2KB for exactly that reason.
std::optional<juce::int64> findChunkData (juce::FileInputStream& in, const char* fourCC)
{
    char id[4];

    if (in.read (id, 4) != 4 || memcmp (id, "RIFF", 4) != 0)
        return {};

    in.readInt();   // total size, which we do not need

    if (in.read (id, 4) != 4 || memcmp (id, "WAVE", 4) != 0)
        return {};

    while (! in.isExhausted())
    {
        if (in.read (id, 4) != 4)
            break;

        const auto size = (juce::int64) (juce::uint32) in.readInt();
        const auto dataStart = in.getPosition();

        if (memcmp (id, fourCC, 4) == 0)
            return dataStart;

        // Chunks are word-aligned, so an odd size is followed by a pad byte.
        in.setPosition (dataStart + size + (size & 1));

        if (in.getPosition() <= dataStart)   // a zero or bogus size would loop forever
            break;
    }

    return {};
}

// Replaces the BWF origination date and time with a fixed one.
//
// The last thing standing between a render and a usable md5. The audio is
// already bit-identical, but JUCE stamps the "bext" chunk with the wall
// clock, so two renders of the same song a second apart differ in the bytes
// holding the time. Nothing the caller passes can prevent it: tracktion adds
// the stamp from inside the render (NodeRenderContext), and it does so with
// StringPairArray::addArray, which overwrites whatever Parameters::metadata
// held.
//
// Overwriting the field rather than dropping the chunk: the same chunk also
// carries the render's start time, which is real information a DAW importing
// the file will use, and removing a chunk means rewriting the file rather
// than eighteen bytes of it.
void stampFixedOriginationTime (const juce::File& file)
{
    // The bext payload, per the BWF spec: 256 bytes of description, 32 of
    // originator, 32 of originator reference, then the date and the time as
    // fixed-width ASCII with no terminator.
    constexpr juce::int64 dateOffset = 256 + 32 + 32;
    const juce::String fixedDateAndTime ("1970-01-01" "00:00:00");   // 10 + 8 bytes

    juce::int64 position = 0;

    {
        juce::FileInputStream in (file);

        if (! in.openedOk())
            return;

        const auto chunk = findChunkData (in, "bext");

        if (! chunk)
            return;   // not a BWF file, so nothing dated to fix

        position = *chunk + dateOffset;
    }

    juce::FileOutputStream out (file);

    if (out.openedOk() && out.setPosition (position))
        out.write (fixedDateAndTime.toRawUTF8(), (size_t) fixedDateAndTime.length());
}

int renderEditToWav (te::Edit& edit, const juce::File& outputFile, const juce::String& name,
                     const carve::model::Song* song = nullptr)
{
    // Render the whole edit plus a second of tail.
    //
    // This goes through Renderer::Parameters rather than the convenient
    // renderToFile(task, file, edit, range, tracks, ...) overload on purpose:
    // that one wraps the render in a FreezePointPlugin::ScopedTrackSoloIsolator,
    // which unmutes every track it is asked to render ("useful for rendering",
    // per tracktion). A generator muted in the mixer would still be audible in
    // the exported file.
    auto& engine = edit.engine;

    const te::Edit::ScopedRenderStatus renderStatus (edit, true);

    te::Renderer::Parameters params (edit);
    params.destFile = outputFile;
    params.audioFormat = engine.getAudioFileFormatManager().getDefaultFormat();
    params.bitDepth = 24;
    params.sampleRateForAudio = renderSampleRate;
    params.blockSizeForAudio = renderBlockSize;
    params.time = { te::TimePosition(),
                    te::TimePosition::fromSeconds (edit.getLength().inSeconds() + 1.0) };

    carve::sync::RenderOutput output;
    output.bitDepth = 24;

    if (outputFile.hasFileExtension ("ogg"))
    {
        output.format = engine.getAudioFileFormatManager().getOggFormat();
        output.qualityIndex = carve::sync::defaultOggQualityIndex;
    }
    else if (outputFile.hasFileExtension ("m4a;mp3"))
    {
        // This build's AAC or MP3 encoder, at its default bitrate.
        const auto codec = outputFile.hasFileExtension ("m4a") ? carve::app::AudioCodec::aac
                                                               : carve::app::AudioCodec::mp3;
        const auto format = carve::app::getAudioCodecFormat (codec);

        if (! format)
        {
            std::cerr << "This build has no " << (codec == carve::app::AudioCodec::aac ? "AAC" : "MP3")
                      << " encoder on this machine\n";
            return 2;
        }

        output.encode = [codec, kbps = format->defaultBitrate]
            (const juce::File& floatWav, const juce::File& destination, const std::function<bool()>& shouldStop)
        {
            return carve::app::encodeAudio (codec, floatWav, destination, kbps, shouldStop);
        };
    }

    if (renderGameLoop)
    {
        const auto loop = song != nullptr ? carve::sync::getGameLoop (*song, edit, renderSampleRate)
                                          : std::nullopt;

        if (! loop)
        {
            std::cerr << "--game-loop needs a song with a LOOP range\n";
            return 1;
        }

        params.time = loop->range;
        output.exactLength = loop->getFileLength();
        output.metadata = carve::sync::gameLoopMetadata (*loop);

        std::cout << "Game loop: LOOPSTART=" << loop->loopStart << " LOOPLENGTH=" << loop->loopLength << "\n";
    }
    params.usePlugins = true;
    params.useMasterPlugins = true;
    params.tracksToDo = te::toBitSet (te::getAllTracks (edit));

    outputFile.deleteFile();

    // Started early and trimmed afterwards: tracktion's first block is wrong
    // whenever the graph has latency. See RenderPreroll.h.
    const auto preroll = carve::sync::applyPreroll (params, engine);

    if (te::Renderer::renderToFile ("Render", params) == juce::File())
    {
        carve::sync::discardPreroll (preroll);
        std::cerr << "Render failed\n";
        return 1;
    }

    if (const auto error = carve::sync::finishPreroll (preroll, engine, output); error.isNotEmpty())
    {
        std::cerr << "Render failed: " << error << "\n";
        return 1;
    }

    stampFixedOriginationTime (outputFile);

    std::cout << "Rendered \"" << name << "\" at " << (int) renderSampleRate << " Hz -> "
              << outputFile.getFullPathName() << "\n";
    return 0;
}

int renderSongToWav (te::Engine& engine, const carve::model::Song& song, const juce::File& outputFile)
{
    if (renderOnly.isNotEmpty())
    {
        bool found = false;
        for (auto generator : song.getGenerators())
        {
            // Several names, comma-separated, keep several.
            const bool keep = juce::StringArray::fromTokens (renderOnly, ",", {}).contains (generator.getName());
            found = found || keep;
            generator.setMuted (! keep, nullptr);
        }
        if (! found)
        {
            std::cerr << "No generator named \"" << renderOnly << "\"\n";
            return 1;
        }
    }

    auto edit = te::Edit::createSingleTrackEdit (engine);
    carve::sync::setMasteringActive (*edit, renderMastering);
    carve::sync::syncSongToEdit (song, *edit);

    // No message loop is running here, so nothing would otherwise deliver the
    // callback a sampler waits on and it would render silence.
    carve::sync::flushSamplerLoads (*edit);

   #ifdef CARVE_RUST_WAVETABLE
    if (std::getenv ("CARVE_LOG_MIDI") != nullptr && ! renderWithCarveCore)
        carve::sync::logInstrumentMidi (*edit);

    if (renderWithCarveCore && outputFile.hasFileExtension ("json"))
    {
        juce::String error;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto analysis = carve::sync::CoreAnalysis::prepare (*edit, song, renderSampleRate, error);
        auto report = analysis != nullptr ? analysis->run (error) : std::nullopt;
        if (! report)
        {
            std::cerr << "carve-core analysis failed: " << error << "\n";
            return 1;
        }
        for (const auto& s : analysis->getSkipped())
            std::cout << "  left out (not carried yet): " << s << "\n";
        if (! outputFile.replaceWithText (*report))
        {
            std::cerr << "Could not write " << outputFile.getFullPathName() << "\n";
            return 1;
        }
        std::cout << "Analysed \"" << song.getName() << "\" through carve-core in "
                  << juce::String ((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 2) << " s -> "
                  << outputFile.getFullPathName() << "\n";
        return 0;
    }

    if (renderWithCarveCore)
    {
        juce::String error;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto rendered = carve::sync::renderWithCore (*edit, song, renderSampleRate, edit->getLength().inSeconds() + 1.0, error);
        if (! rendered)
        {
            std::cerr << "carve-core render failed: " << error << "\n";
            return 1;
        }
        for (const auto& generator : song.getGenerators())
            std::cout << "  generator: " << generator.getName() << "\n";
        for (const auto& s : rendered->skipped)
            std::cout << "  left out (not carried yet): " << s << "\n";

        outputFile.deleteFile();
        juce::WavAudioFormat wav;
        auto stream = outputFile.createOutputStream();
        std::unique_ptr<juce::OutputStream> out (stream.release());
        auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (renderSampleRate)
                                                    .withNumChannels (2).withBitsPerSample (32)
                                                    .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (rendered->audio, 0, rendered->audio.getNumSamples()))
        {
            std::cerr << "Could not write " << outputFile.getFullPathName() << "\n";
            return 1;
        }
        std::cout << "Rendered \"" << song.getName() << "\" through carve-core in "
                  << juce::String ((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 2) << " s -> "
                  << outputFile.getFullPathName() << "\n";
        return 0;
    }
   #endif

    return renderEditToWav (*edit, outputFile, song.getName(), &song);
}

// By number as listed, or by any substring of the name -- the same courtesy
// --plugin-demo does, and for the same reason: nobody wants to type "Neon
// Streets" exactly to hear whether it still renders.
int renderSampleSong (te::Engine& engine, const juce::String& nameOrNumber,
                      const juce::File& outputFile)
{
    const auto names = carve::model::sampleSongNames();

    int index = -1;

    if (const auto number = nameOrNumber.getIntValue();
        number >= 1 && number <= names.size() && nameOrNumber.containsOnly ("0123456789"))
        index = number - 1;
    else
        for (int i = 0; i < names.size(); ++i)
            if (index < 0 && names[i].containsIgnoreCase (nameOrNumber))
                index = i;

    if (index < 0)
    {
        std::cerr << "No sample song matching \"" << nameOrNumber << "\" - run --sample to list them\n";
        return 1;
    }

    return renderSongToWav (engine, carve::model::buildSampleSong (index), outputFile);
}

int scanPlugins (te::Engine& engine)
{
    juce::ignoreUnused (engine);   // the list is Carve's own (plugins/PluginHost.h), restored by createEngine
    carve::plugins::PluginHost::Ptr host;

    for (auto* format : host->formats.getFormats())
    {
        std::cout << "Scanning " << format->getName() << "...\n";
        juce::PluginDirectoryScanner scanner (
            host->known, *format,
            format->getDefaultLocationsToSearch(), true,
            host->getDeadMansPedalFile());

        juce::String pluginBeingScanned;
        while (scanner.scanNextFile (true, pluginBeingScanned)) {}
    }

    // The list saves itself from an async change callback, which never runs
    // in this CLI - persist it explicitly.
    host->save();

    const auto types = host->known.getTypes();
    std::cout << "\nFound " << types.size() << " plugins:\n";
    for (const auto& type : types)
        std::cout << (type.isInstrument ? "  [inst] " : "  [fx]   ")
                  << type.pluginFormatName << "  " << type.name
                  << "  (" << type.fileOrIdentifier << ")\n";
    return 0;
}

int renderPluginDemo (te::Engine& engine, const juce::String& nameSubstring,
                      const juce::File& outputFile)
{
    const auto types = carve::plugins::PluginHost::Ptr()->known.getTypes();
    if (types.isEmpty())
    {
        std::cerr << "No plugins known - run --scan first\n";
        return 1;
    }

    const juce::PluginDescription* match = nullptr;
    for (const auto& type : types)
        if (type.isInstrument && type.name.containsIgnoreCase (nameSubstring))
        {
            match = &type;
            break;
        }

    if (match == nullptr)
    {
        std::cerr << "No instrument plugin matching \"" << nameSubstring << "\"\n";
        return 1;
    }

    std::cout << "Using " << match->pluginFormatName << ": " << match->name << "\n";

    auto song = carve::model::buildDemoSong();
    for (auto generator : song.getGenerators())
    {
        generator.state.setProperty (carve::model::ids::type, "plugin", nullptr);
        generator.setPlugin (*match, nullptr);
    }
    return renderSongToWav (engine, song, outputFile);
}

} // namespace

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    // As UTF-8: StringArray's own char* constructor reads bytes as Latin-1,
    // and a path with Japanese in it -- a song, a voicebank -- arrived as
    // mojibake and was not found.
    juce::StringArray args;

    for (int i = 1; i < argc; ++i)
        args.add (juce::String::fromUTF8 (argv[i]));

    if (! takeSampleRateOption (args) || ! takeGameLoopOption (args) || ! takeMasteringOption (args) || ! takeCoreOption (args))
        return 1;

    // --audition-presets' own options, wherever they are on the line.
    carve::test::AuditionOptions audition;

    for (int i = 1; i < args.size();)
    {
        if ((args[i] == "--compare" || args[i] == "--state") && i + 1 < args.size())
        {
            if (args[i] == "--compare")
                audition.compareWith = resolveFile (args[i + 1]);
            else
                audition.states.add (resolveFile (args[i + 1]));

            args.removeRange (i, 2);
        }
        else if (args[i] == "--compare" || args[i] == "--state")
        {
            std::cerr << args[i] << " needs a path\n";
            return 1;
        }
        else
        {
            ++i;
        }
    }

    if (args[0] != "--audition-presets" && (audition.compareWith != juce::File() || ! audition.states.isEmpty()))
    {
        std::cerr << "--compare and --state are for --audition-presets\n";
        return 1;
    }

    const int expectedArgs = args[0] == "--scan" || args[0] == "--check-note-offs"
                              || args[0] == "--list-device-types"
                              || args[0] == "--check-signal-path"
                              || args[0] == "--check-reinitialise"
                              || args[0] == "--check-rust-ports"                    ? 1
                           : args[0] == "--plugin-demo" || args[0] == "--sample"     ? 3
                           : args[0] == "--check-utau-resynthesis"                  ? 2
                           : args[0] == "--sing-english"                            ? 3
                           : args[0] == "--analyse-wavetables"                      ? 2
                           : args[0] == "--dump-web-generators"                     ? 2
                           : args[0] == "--check-video"                             ? 2
                           : args[0] == "--check-ducker"                            ? 2
                           : args[0] == "--check-dry-replay"                        ? 2
                           : args[0] == "--check-core-playback"                     ? juce::jlimit (1, 2, args.size())
                           : args[0] == "--check-core-export"                       ? juce::jlimit (1, 2, args.size())
                           : args[0] == "--bench-utau-memory"                       ? juce::jlimit (2, 5, args.size())
                           : args[0] == "--audition-presets"                        ? juce::jlimit (2, 3, args.size())
                                                                                    : 2;

    // --sample on its own lists what there is to ask for, rather than being
    // an argument-count error about a name the user does not have yet.
    if (args.size() == 1 && args[0] == "--sample")
    {
        const auto names = carve::model::sampleSongNames();

        std::cout << "Sample songs:\n";

        for (int i = 0; i < names.size(); ++i)
            std::cout << "  " << (i + 1) << "  " << names[i] << "\n";

        return 0;
    }
    if (args.isEmpty() || args.size() != expectedArgs)
    {
        printUsage();
        return args.isEmpty() ? 0 : 1;
    }

    // The audio device types this build offers (ASIO on Windows among them,
    // when it is compiled in), and the outputs each finds. No engine: only
    // what the settings' device type menu would list.
    if (args[0] == "--list-device-types")
    {
        juce::AudioDeviceManager manager;
        juce::OwnedArray<juce::AudioIODeviceType> types;
        manager.createAudioDeviceTypes (types);

        for (auto* type : types)
        {
            type->scanForDevices();
            std::cout << type->getTypeName() << "\n";

            for (const auto& name : type->getDeviceNames (false))
                std::cout << "  " << name << "\n";
        }

        return 0;
    }

    // The encoder alone: no engine to start.
    if (args[0] == "--check-video")
        return carve::test::runVideoExportCheck (resolveFile (args[1]));

    auto enginePtr = carve::createEngine (std::make_unique<carve::HeadlessUIBehaviour>(),
                                          false, /*singleThreadedAudio*/ true);
    auto& engine = *enginePtr;

    if (args[0] == "--scan")
        return scanPlugins (engine);

    if (args[0] == "--check-note-offs")
        return carve::test::runNoteOffPlaybackChecks (engine);

    if (args[0] == "--check-reinitialise")
        return carve::test::runReinitialiseChecks (engine);

    if (args[0] == "--check-rust-ports")
        return carve::test::runRustPortChecks();

    if (args[0] == "--check-dry-replay")
        return carve::test::runDryReplayCheck (engine, resolveFile (args[1]));

    if (args[0] == "--check-core-playback")
        return carve::test::runCorePlaybackCheck (engine, args.size() > 1 ? resolveFile (args[1]) : juce::File());

    if (args[0] == "--check-core-export")
        return carve::test::runCoreExportCheck (engine, args.size() > 1 ? resolveFile (args[1]) : juce::File());

    if (args[0] == "--check-utau-resynthesis")
        return carve::test::runUtauResynthesisChecks (engine, resolveFile (args[1]));

    if (args[0] == "--bench-utau-memory")
        return carve::test::runUtauMemoryBench (engine, resolveFile (args[1]),
                                                args.size() > 2 ? args[2].getIntValue() : 20,
                                                args.size() > 3 ? args[3].getDoubleValue() : 1.0,
                                                args.size() > 4 ? args[4].getIntValue() : 0);

    if (args[0] == "--check-signal-path")
        return carve::test::runSignalPathChecks ([&engine] (const carve::model::Song& song, const juce::File& file,
                                                            double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (engine, song, file) == 0;
        });

    if (args[0] == "--check-ducker")
    {
        // The bass as the ducker leaves it, not what the master's chain
        // makes of it.
        renderMastering = false;

        return carve::test::runDuckerChecks ([&engine] (const carve::model::Song& song, const juce::File& file,
                                                        double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (engine, song, file) == 0;
        }, resolveFile (args[1]));
    }

    if (args[0] == "--audition-presets")
    {
        // The instrument as it is, not what the master's limiter makes of it:
        // a preset that clips should be seen clipping.
        renderMastering = false;

        return carve::test::runPresetAudition (engine, [&engine] (const carve::model::Song& song, const juce::File& file,
                                                                  double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (engine, song, file) == 0;
        }, resolveFile (args[1]), [&]
        {
            audition.filter = args[2];
            return audition;
        }());
    }

    if (args[0] == "--sing-english")
        return carve::test::runEnglishSinging ([&engine] (const carve::model::Song& song, const juce::File& file,
                                                          double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (engine, song, file) == 0;
        }, resolveFile (args[1]), args[2]);

    if (args[0] == "--dump-web-generators")
        return carve::test::dumpWebGenerators (engine, resolveFile (args[1]));

    if (args[0] == "--analyse-wavetables")
        return carve::test::runWavetableAnalysis (resolveFile (args[1]));

    if (args[0] == "--plugin-demo")
        return renderPluginDemo (engine, args[1], resolveFile (args[2]));

    if (args[0] == "--demo")
        return renderSongToWav (engine, carve::model::buildDemoSong(), resolveFile (args[1]));

    if (args[0] == "--sample")
        return renderSampleSong (engine, args[1], resolveFile (args[2]));

    if (args[0] == "--write-demo")
    {
        auto file = resolveFile (args[1]);
        if (! carve::model::buildDemoSong().saveToFile (file))
        {
            std::cerr << "Failed to write " << file.getFullPathName() << "\n";
            return 1;
        }
        std::cout << "Wrote demo project -> " << file.getFullPathName() << "\n";
        return 0;
    }

    auto inputFile = resolveFile (args[0]);
    if (! inputFile.existsAsFile())
    {
        std::cerr << "Could not find input file: " << args[0] << "\n";
        return 1;
    }

    if (inputFile.hasFileExtension ("tracktionedit"))
    {
        auto edit = te::loadEditFromFile (engine, inputFile);
        if (edit == nullptr)
        {
            std::cerr << "Could not parse edit file: " << args[0] << "\n";
            return 1;
        }
        return renderEditToWav (*edit, resolveFile (args[1]), inputFile.getFileName());
    }

    auto song = carve::model::Song::loadFromFile (inputFile);
    if (! song)
    {
        std::cerr << "Could not parse project file: " << args[0] << "\n";
        return 1;
    }
    return renderSongToWav (engine, *song, resolveFile (args[1]));
}

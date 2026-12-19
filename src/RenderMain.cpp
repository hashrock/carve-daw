#include <cstring>
#include <optional>

#include "AppSetup.h"
#include "plugins/PluginHost.h"
#include "model/DemoSong.h"
#include "model/SampleSongs.h"
#include "sync/CoreRender.h"
#include "sync/LiveSync.h"
#include "sync/RenderFile.h"
#include "sync/SongPlugins.h"
#include "sync/SongTempo.h"
#include "model/AudioFormats.h"
#include "export/AudioEncoder.h"
#include "SignalPathChecks.h"
#include "DuckerCheck.h"
#include "DryReplayCheck.h"
#include "CoreExportCheck.h"
#include "CorePlaybackCheck.h"
#include "ReinitialiseCheck.h"
#include "NativeEffectsCheck.h"
#include "ReloadBench.h"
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
    std::cout << "carve-render - Carve headless renderer\n"
                 "\n"
                 "Usage:\n"
                 "  carve-render --demo <out.wav>          render the built-in demo song\n"
                 "  carve-render --sample <name> <out.wav> render one of the sample songs\n"
                 "        (a substring of its name, or its number; --sample with no name lists them)\n"
                 "  carve-render --write-demo <out.carve>  write the demo song as a project file\n"
                 "  carve-render <song.carve> <out.wav>    render an Carve project file\n"
                 "  carve-render --scan                    scan VST3/AU plugins (cached in settings)\n"
                 "  carve-render --plugin-demo <name> <out.wav>\n"
                 "        render the demo song using the named (substring-matched) instrument plugin\n"
                 "  carve-render --check-note-offs         play a song with carve-core and delete what is\n"
                 "        sounding; exits with the number of notes left ringing (see tests/CorePlaybackCheck.cpp)\n"
                 "  carve-render --check-reset-sound       keys stuck down in every instrument, then Reset\n"
                 "        Sound; exits with the number of failed checks (see tests/CorePlaybackCheck.cpp)\n"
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
                 "  carve-render --check-slate-level       play Slate's default, its factory presets and old 4OSC\n"
                 "        patches as --audition-presets does and compare their levels with what v0.34's 4OSC\n"
                 "        played them at; exits with the number more than 0.5 dB off (see tests/PresetAudition.cpp)\n"
                 "  carve-render --check-rust-ports        play each kernel ported to carve-core through its\n"
                 "        C++ original and its Rust port and compare them sample for sample; exits with\n"
                 "        the number of types that differ (see tests/RustPortsCheck.cpp)\n"
                 "  carve-render --check-native-effects [folder]\n"
                 "        render the demo, the sample songs and a song automating every built-in effect\n"
                 "        with carve-core playing the effects itself and through the host as before,\n"
                 "        and compare them sample for sample; exits with the number that differ. The\n"
                 "        folder gets that song as native-effects.carve (see tests/NativeEffectsCheck.cpp)\n"
                 "  carve-render --check-native-instruments [folder]\n"
                 "        the same for the instruments carve-core plays itself, with a song of each of them\n"
                 "        automated, then playback with live notes, stops, seeks, a loop and knobs turned;\n"
                 "        the folder gets that song as native-instruments.carve\n"
                 "  carve-render --bench-reload [song.carve]\n"
                 "        how long a reload after an edit takes, step by step (tests/ReloadBench.cpp)\n"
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
                 "        export the song (or each sample song) with carve-core, against tracktion's kept renders, as the\n"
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
                 "  carve-render --sing-utau <voicebank folder> <out.wav> \"<lyrics>\"\n"
                 "        the same with a UTAU voicebank, Japanese, English or Korean, printing the\n"
                 "        recordings each note is sung from (see tests/EnglishSinging.cpp)\n"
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
                 "Every render is carve-core's. The output's extension picks the format: .json\n"
                 "writes carve-core's mix analysis, .ogg Ogg Vorbis (192 kbps), .m4a AAC and .mp3\n"
                 "MP3 where this machine has an encoder for them (exits 2 when it has not),\n"
                 "anything else a 32-bit float WAV (24-bit with --game-loop). --core, which\n"
                 "chose carve-core when tracktion rendered too, is accepted and does nothing.\n";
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

// --only <generator name>: every other generator muted, to compare one
// track's sound at a time.
juce::String renderOnly;

bool takeCoreOption (juce::StringArray& args)
{
    // --core picked carve-core when tracktion rendered by default; carve-core
    // is all there is now, and scripts that still pass it keep working.
    if (const auto index = args.indexOf ("--core"); index >= 0)
        args.remove (index);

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

// The song as the Export window writes it (sync::CoreExport, then the
// format of RenderFile.h): for a format other than a float WAV, and for
// --game-loop.
int renderSongFile (const juce::File& outputFile, const juce::String& name, const carve::model::Song& song)
{
    // Render the whole song plus a second of tail.
    carve::sync::CoreExportRequest params;
    params.destFile = outputFile;
    params.sampleRate = renderSampleRate;
    params.blockSize = renderBlockSize;
    params.time = { 0.0, carve::sync::songLengthSeconds (song) + 1.0 };
    params.mastering = renderMastering;
    const juce::SharedResourcePointer<carve::model::AudioFormats> formats;

    carve::sync::RenderOutput output;
    output.bitDepth = 24;

    if (outputFile.hasFileExtension ("ogg"))
    {
        output.format = formats->readers.findFormatForFileExtension ("ogg");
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
        const auto loop = carve::sync::getGameLoop (song, renderSampleRate);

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

    outputFile.deleteFile();

    // Into a temporary float WAV first, then the destination from it
    // (RenderFile.h).
    const auto renderFile = carve::sync::startRenderFile (params.destFile);

    juce::String error;
    auto core = carve::sync::CoreExport::prepare (params, song, error);
    if (core != nullptr)
        while (! core->renderNext())
            ;
    if (core == nullptr || core->getError().isNotEmpty())
    {
        carve::sync::discardRenderFile (renderFile);
        std::cerr << "Render failed: " << (core != nullptr ? core->getError() : error) << "\n";
        return 1;
    }
    for (const auto& s : core->getSkipped())
        std::cout << "  left out (not carried yet): " << s << "\n";
    core.reset();

    if (const auto failed = carve::sync::finishRenderFile (renderFile, output); failed.isNotEmpty())
    {
        std::cerr << "Render failed: " << failed << "\n";
        return 1;
    }

    stampFixedOriginationTime (outputFile);

    std::cout << "Rendered \"" << name << "\" at " << (int) renderSampleRate << " Hz -> "
              << outputFile.getFullPathName() << "\n";
    return 0;
}

int renderSongToWav (const carve::model::Song& song, const juce::File& outputFile)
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

    // What carve-core plays from beside the song's trees -- an external
    // plugin's instance, a break's audio, a ducker's triggers -- filled from
    // the song (sync/LiveSync.h). The rest it makes for itself at the rate
    // it renders at.
    carve::sync::fillLiveShared (song, nullptr, 0.0);

    if (outputFile.hasFileExtension ("json"))
    {
        juce::String error;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto analysis = carve::sync::CoreAnalysis::prepare (song, renderSampleRate, error, renderMastering);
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

    // A float WAV of the whole song: carve-core's render as it comes.
    if (! renderGameLoop && ! outputFile.hasFileExtension ("ogg;m4a;mp3"))
    {
        juce::String error;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto rendered = carve::sync::renderWithCore (song, renderSampleRate, carve::sync::songLengthSeconds (song) + 1.0,
                                                      error, renderMastering);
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

    return renderSongFile (outputFile, song.getName(), song);
}

// By number as listed, or by any substring of the name -- the same courtesy
// --plugin-demo does, and for the same reason: nobody wants to type "Neon
// Streets" exactly to hear whether it still renders.
int renderSampleSong (const juce::String& nameOrNumber,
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

    return renderSongToWav (carve::model::buildSampleSong (index), outputFile);
}

int scanPlugins()
{
    carve::plugins::PluginHost::Ptr host;   // Carve's own list, restored by startPluginHost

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

int renderPluginDemo (const juce::String& nameSubstring,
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
    return renderSongToWav (song, outputFile);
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
                              || args[0] == "--check-reset-sound"
                              || args[0] == "--check-reinitialise"
                              || args[0] == "--check-slate-level"
                              || args[0] == "--check-rust-ports"                    ? 1
                           : args[0] == "--plugin-demo" || args[0] == "--sample"     ? 3
                           : args[0] == "--check-utau-resynthesis"                  ? 2
                           : args[0] == "--sing-english"                            ? 3
                           : args[0] == "--sing-utau"                               ? 4
                           : args[0] == "--analyse-wavetables"                      ? 2
                           : args[0] == "--dump-web-generators"                     ? 2
                           : args[0] == "--check-video"                             ? 2
                           : args[0] == "--check-ducker"                            ? 2
                           : args[0] == "--check-dry-replay"                        ? 2
                           : args[0] == "--check-core-playback"                     ? juce::jlimit (1, 2, args.size())
                           : args[0] == "--check-core-export"                       ? juce::jlimit (1, 2, args.size())
                           : args[0] == "--check-native-effects"                    ? juce::jlimit (1, 2, args.size())
                           : args[0] == "--check-native-instruments"                ? juce::jlimit (1, 2, args.size())
                           : args[0] == "--bench-reload"                            ? juce::jlimit (1, 2, args.size())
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

    // The scanned plugins, for a song that hosts any.
    const auto pluginHost = carve::startPluginHost (false);

    if (args[0] == "--scan")
        return scanPlugins();

    if (args[0] == "--check-note-offs")
        return carve::test::runNoteOffPlaybackChecks();

    if (args[0] == "--check-reset-sound")
        return carve::test::runResetSoundCheck();

    if (args[0] == "--check-reinitialise")
        return carve::test::runReinitialiseChecks();

    if (args[0] == "--check-rust-ports")
        return carve::test::runRustPortChecks();

    if (args[0] == "--check-native-effects")
        return carve::test::runNativeEffectsCheck (args.size() > 1 ? resolveFile (args[1]) : juce::File());

    if (args[0] == "--check-native-instruments")
        return carve::test::runNativeInstrumentsCheck (args.size() > 1 ? resolveFile (args[1]) : juce::File())
             + carve::test::runNativeInstrumentsPlaybackCheck();

    if (args[0] == "--bench-reload")
        return carve::test::runReloadBench (args.size() > 1 ? resolveFile (args[1]) : juce::File());

    if (args[0] == "--check-dry-replay")
        return carve::test::runDryReplayCheck (resolveFile (args[1]));

    if (args[0] == "--check-core-playback")
        return carve::test::runCorePlaybackCheck (args.size() > 1 ? resolveFile (args[1]) : juce::File());

    if (args[0] == "--check-core-export")
        return carve::test::runCoreExportCheck (args.size() > 1 ? resolveFile (args[1]) : juce::File());

    if (args[0] == "--check-utau-resynthesis")
        return carve::test::runUtauResynthesisChecks (resolveFile (args[1]));

    if (args[0] == "--bench-utau-memory")
        return carve::test::runUtauMemoryBench (resolveFile (args[1]),
                                                args.size() > 2 ? args[2].getIntValue() : 20,
                                                args.size() > 3 ? args[3].getDoubleValue() : 1.0,
                                                args.size() > 4 ? args[4].getIntValue() : 0);

    if (args[0] == "--check-signal-path")
        return carve::test::runSignalPathChecks ([] (const carve::model::Song& song, const juce::File& file,
                                                            double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (song, file) == 0;
        });

    if (args[0] == "--check-ducker")
    {
        // The bass as the ducker leaves it, not what the master's chain
        // makes of it.
        renderMastering = false;

        return carve::test::runDuckerChecks ([] (const carve::model::Song& song, const juce::File& file,
                                                        double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (song, file) == 0;
        }, resolveFile (args[1]));
    }

    if (args[0] == "--audition-presets")
    {
        // The instrument as it is, not what the master's limiter makes of it:
        // a preset that clips should be seen clipping.
        renderMastering = false;

        return carve::test::runPresetAudition ([] (const carve::model::Song& song, const juce::File& file,
                                                                  double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (song, file) == 0;
        }, resolveFile (args[1]), [&]
        {
            audition.filter = args[2];
            return audition;
        }());
    }

    if (args[0] == "--check-slate-level")
    {
        // The instrument as it is, as --audition-presets hears it.
        renderMastering = false;

        return carve::test::runSlateLevelCheck ([] (const carve::model::Song& song, const juce::File& file,
                                                           double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (song, file) == 0;
        });
    }

    if (args[0] == "--sing-utau")
        return carve::test::runUtauSinging ([] (const carve::model::Song& song, const juce::File& file,
                                                       double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (song, file) == 0;
        }, resolveFile (args[1]), resolveFile (args[2]), args[3]);

    if (args[0] == "--sing-english")
        return carve::test::runEnglishSinging ([] (const carve::model::Song& song, const juce::File& file,
                                                          double sampleRate)
        {
            const juce::ScopedValueSetter<double> rate (renderSampleRate, sampleRate);
            return renderSongToWav (song, file) == 0;
        }, resolveFile (args[1]), args[2]);

    if (args[0] == "--dump-web-generators")
        return carve::test::dumpWebGenerators (resolveFile (args[1]));

    if (args[0] == "--analyse-wavetables")
        return carve::test::runWavetableAnalysis (resolveFile (args[1]));

    if (args[0] == "--plugin-demo")
        return renderPluginDemo (args[1], resolveFile (args[2]));

    if (args[0] == "--demo")
        return renderSongToWav (carve::model::buildDemoSong(), resolveFile (args[1]));

    if (args[0] == "--sample")
        return renderSampleSong (args[1], resolveFile (args[2]));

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

    // carve-core reads songs, not tracktion's edits.
    if (inputFile.hasFileExtension ("tracktionedit"))
    {
        std::cerr << "A .tracktionedit is no longer rendered: carve-core renders songs (.carve)\n";
        return 1;
    }

    auto song = carve::model::Song::loadFromFile (inputFile);
    if (! song)
    {
        std::cerr << "Could not parse project file: " << args[0] << "\n";
        return 1;
    }
    return renderSongToWav (*song, resolveFile (args[1]));
}

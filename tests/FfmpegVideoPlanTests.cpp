// How Linux's video export drives the user's ffmpeg (src/export/FfmpegVideoPlan.h):
// reading its list of encoders, choosing among them, and the command line.
// No ffmpeg is run here; the listings are what real ones print.

#include <catch2/catch_test_macros.hpp>

#include "export/FfmpegVideoPlan.h"

using namespace carve::app::ffmpeg;

namespace
{

// The head of `ffmpeg -hide_banner -encoders`, legend and all, then the
// lines given.
juce::String listing (std::initializer_list<const char*> lines)
{
    juce::String text = "Encoders:\n"
                        " V..... = Video\n"
                        " A..... = Audio\n"
                        " S..... = Subtitle\n"
                        " .F.... = Frame-level multithreading\n"
                        " ..S... = Slice-level multithreading\n"
                        " ...X.. = Codec is experimental\n"
                        " ....B. = Supports draw_horiz_band\n"
                        " .....D = Supports direct rendering method 1\n"
                        " ------\n";

    for (const auto* line : lines)
        text << line << "\n";

    return text;
}

const char* const x264 = " V....D libx264              libx264 H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10 (codec h264)";
const char* const openh264 = " V....D libopenh264          OpenH264 H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10 (codec h264)";
const char* const vp9 = " V....D libvpx-vp9           libvpx VP9 (codec vp9)";
const char* const aac = " A....D aac                  AAC (Advanced Audio Coding)";
const char* const opus = " A....D libopus              libopus Opus (codec opus)";

} // namespace

TEST_CASE ("ffmpeg's encoder listing gives the names and not the legend", "[ffmpeg]")
{
    const auto names = parseEncoders (listing ({ x264, " VFS..D prores_ks            Apple ProRes (iCodec Pro) (codec prores)", aac,
                                                 " S..... ass                  ASS (Advanced SubStation Alpha) subtitle (codec ass)" }));

    CHECK (names == juce::StringArray { "libx264", "prores_ks", "aac", "ass" });
}

TEST_CASE ("ffmpeg with x264 and AAC writes an MP4", "[ffmpeg]")
{
    const auto plan = choosePlan (parseEncoders (listing ({ x264, openh264, vp9, aac, opus })));

    REQUIRE (plan.has_value());
    CHECK (plan->extension == ".mp4");
    CHECK (plan->muxer == "mp4");
    CHECK (plan->videoArguments.contains ("libx264"));
    CHECK (plan->audioEncoder == "aac");
}

TEST_CASE ("ffmpeg with only OpenH264, as Fedora's, still writes an MP4", "[ffmpeg]")
{
    const auto plan = choosePlan (parseEncoders (listing ({ openh264, vp9, aac, opus })));

    REQUIRE (plan.has_value());
    CHECK (plan->extension == ".mp4");
    CHECK (plan->videoArguments.contains ("libopenh264"));
}

TEST_CASE ("ffmpeg with no H.264 falls back to a WebM", "[ffmpeg]")
{
    const auto plan = choosePlan (parseEncoders (listing ({ vp9, aac, opus })));

    REQUIRE (plan.has_value());
    CHECK (plan->extension == ".webm");
    CHECK (plan->muxer == "webm");
    CHECK (plan->audioEncoder == "libopus");
    CHECK (plan->audioNeeds48k);
}

TEST_CASE ("ffmpeg with no encoder worth using offers no video", "[ffmpeg]")
{
    CHECK_FALSE (choosePlan (parseEncoders (listing ({ aac, opus }))).has_value());
    CHECK_FALSE (choosePlan (parseEncoders (listing ({ x264 }))).has_value());   // H.264 but no AAC, no VP9
    CHECK_FALSE (choosePlan ({}).has_value());
}

TEST_CASE ("ffmpeg's command line reads frames from stdin and the mixdown from its file", "[ffmpeg]")
{
    const auto plan = choosePlan (parseEncoders (listing ({ x264, aac })));
    REQUIRE (plan.has_value());

    Job job;
    job.width = 1280;
    job.height = 720;
    job.fps = 30;
    job.audioFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("mix down.wav");
    job.audioChannels = 1;
    job.output = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("out.carve-partial.mp4");

    const auto args = buildArguments (*plan, job);
    const auto at = [&args] (const juce::String& flag) { return args[args.indexOf (flag) + 1]; };

    // Raw BGRA at the video's size and rate, on stdin.
    CHECK (at ("-f") == "rawvideo");
    CHECK (at ("-pix_fmt") == "bgra");
    CHECK (at ("-s") == "1280x720");
    CHECK (at ("-r") == "30");
    CHECK (args.indexOf ("pipe:0") == args.indexOf ("-i") + 1);

    // The mixdown is the second input, a path with a space kept whole.
    CHECK (args.contains (job.audioFile.getFullPathName()));
    CHECK (args.contains ("1:a:0"));

    // Silence after it only when asked for.
    CHECK_FALSE (args.contains ("-af"));
    job.silentSamples = 185220;
    const auto longer = buildArguments (*plan, job);
    CHECK (longer[longer.indexOf ("-af") + 1] == "apad=pad_len=185220");

    // Mono: half the stereo bitrate.
    CHECK (at ("-b:a") == "128k");

    // The muxer is named, since the file's own extension is not the
    // video's while it is being written, and the output comes last.
    CHECK (args[args.size() - 3] == "-f");
    CHECK (args[args.size() - 2] == "mp4");
    CHECK (args[args.size() - 1] == job.output.getFullPathName());
    CHECK (args.contains ("+faststart"));
}

TEST_CASE ("ffmpeg's WebM command line resamples for Opus and has no faststart", "[ffmpeg]")
{
    const auto plan = choosePlan (parseEncoders (listing ({ vp9, opus })));
    REQUIRE (plan.has_value());

    Job job;
    job.width = 1280;
    job.height = 720;
    job.fps = 30;
    job.audioFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("mix.wav");
    job.output = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("out.webm");

    const auto args = buildArguments (*plan, job);

    CHECK (args[args.indexOf ("-ar") + 1] == "48000");
    CHECK (args[args.indexOf ("-b:a") + 1] == "192k");
    CHECK_FALSE (args.contains ("-movflags"));
}

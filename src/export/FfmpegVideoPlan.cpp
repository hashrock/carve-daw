#include "FfmpegVideoPlan.h"

namespace carve::app::ffmpeg
{

juce::StringArray parseEncoders (const juce::String& listing)
{
    juce::StringArray names;

    for (const auto& line : juce::StringArray::fromLines (listing))
    {
        auto words = juce::StringArray::fromTokens (line.trim(), " \t", "");
        words.removeEmptyStrings();

        // The flags column is six characters of letters and dots, with
        // V, A or S first. The legend above the list ("V..... = Video")
        // has an "=" for its second word, and the "------" rule one word.
        if (words.size() < 2 || words[0].length() != 6 || words[1] == "=")
            continue;

        if (! juce::String ("VAS").containsChar (words[0][0])
            || ! words[0].containsOnly ("VASFXBD."))
            continue;

        names.add (words[1]);
    }

    return names;
}

std::optional<Plan> choosePlan (const juce::StringArray& encoders)
{
    // BT.709, limited range, 4:2:0, and said so in the file: what an HD
    // picture is expected to be, so players do not guess the colours.
    const juce::StringArray colour { "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p",
                                     "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709" };

    // A keyframe every two seconds and 8 Mbit/s, as the Mac's: flat colour
    // compresses well, and a shaking picture needs the headroom.
    const juce::StringArray rate { "-b:v", "8M", "-maxrate", "8M", "-bufsize", "16M", "-g", "60" };

    if (encoders.contains ("aac"))
    {
        Plan plan;
        plan.formatName = "MP4 video (H.264 / AAC)";
        plan.extension = ".mp4";
        plan.muxer = "mp4";
        plan.audioEncoder = "aac";
        plan.audioBitrateStereo = 256;

        if (encoders.contains ("libx264"))
        {
            plan.videoArguments = { "-c:v", "libx264", "-preset", "veryfast", "-profile:v", "high" };
            plan.videoArguments.addArray (rate);
            plan.videoArguments.addArray (colour);
            return plan;
        }

        if (encoders.contains ("libopenh264"))
        {
            // No profile option worth giving: it writes what it writes.
            plan.videoArguments = { "-c:v", "libopenh264" };
            plan.videoArguments.addArray (rate);
            plan.videoArguments.addArray (colour);
            return plan;
        }
    }

    if (encoders.contains ("libvpx-vp9") && encoders.contains ("libopus"))
    {
        Plan plan;
        plan.formatName = "WebM video (VP9 / Opus)";
        plan.extension = ".webm";
        plan.muxer = "webm";
        plan.audioEncoder = "libopus";
        plan.audioBitrateStereo = 192;
        plan.audioNeeds48k = true;
        plan.videoArguments = { "-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-row-mt", "1" };
        plan.videoArguments.addArray (rate);
        plan.videoArguments.addArray (colour);
        return plan;
    }

    return std::nullopt;
}

juce::StringArray buildArguments (const Plan& plan, const Job& job)
{
    juce::StringArray args { "-hide_banner", "-nostdin", "-loglevel", "error", "-y",
                             "-f", "rawvideo", "-pix_fmt", "bgra",
                             "-s", juce::String (job.width) + "x" + juce::String (job.height),
                             "-r", juce::String (job.fps),
                             "-i", "pipe:0",
                             "-i", job.audioFile.getFullPathName(),
                             "-map", "0:v:0", "-map", "1:a:0" };

    args.addArray (plan.videoArguments);

    if (job.silentSamples > 0)
        args.addArray ({ "-af", "apad=pad_len=" + juce::String ((juce::int64) job.silentSamples) });

    const auto bitrate = job.audioChannels > 1 ? plan.audioBitrateStereo : plan.audioBitrateStereo / 2;
    args.addArray ({ "-c:a", plan.audioEncoder, "-b:a", juce::String (bitrate) + "k" });

    if (plan.audioNeeds48k)
        args.addArray ({ "-ar", "48000" });

    // The index first, so a browser can start playing before it has it all.
    if (plan.muxer == "mp4")
        args.addArray ({ "-movflags", "+faststart" });

    args.addArray ({ "-f", plan.muxer, job.output.getFullPathName() });
    return args;
}

} // namespace carve::app::ffmpeg

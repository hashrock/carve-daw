#include "AudioEncoder.h"

#include "FfmpegProgram.h"

// The user's ffmpeg, as for video (see VideoEncoderFfmpeg.cpp): its own aac
// encoder and libmp3lame, handed the float WAV as a file. Whichever of the
// two it has is offered; neither, when there is no ffmpeg.
namespace carve::app
{

namespace
{
    juce::String encoderFor (AudioCodec codec)
    {
        return codec == AudioCodec::aac ? "aac" : "libmp3lame";
    }

    bool has (AudioCodec codec)
    {
        const auto& installed = ffmpeg::getInstalled();
        return installed.program != juce::File() && installed.encoders.contains (encoderFor (codec));
    }

    // The end of what ffmpeg said, for the error.
    juce::String lastLines (const juce::String& output)
    {
        auto lines = juce::StringArray::fromLines (output.trim());
        lines.removeEmptyStrings();

        if (lines.size() > 4)
            lines.removeRange (0, lines.size() - 4);

        return lines.joinIntoString ("\n");
    }
} // namespace

std::optional<AudioCodecFormat> getAudioCodecFormat (AudioCodec codec)
{
    if (! has (codec))
        return std::nullopt;

    if (codec == AudioCodec::aac)
        return AudioCodecFormat { "AAC (.m4a)", ".m4a", { 128, 192, 256, 320 }, 256, 48000 };

    return AudioCodecFormat { "MP3", ".mp3", { 128, 192, 256, 320 }, 320, 48000 };
}

juce::String encodeAudio (AudioCodec codec, const juce::File& floatWav, const juce::File& destination,
                          int bitrateKbps, const std::function<bool()>& shouldStop)
{
    if (! has (codec))
        return codec == AudioCodec::aac ? "This ffmpeg has no AAC encoder" : "This ffmpeg has no MP3 encoder";

    juce::StringArray arguments { ffmpeg::getInstalled().program.getFullPathName(),
                                  "-hide_banner", "-nostdin", "-loglevel", "error", "-y",
                                  "-i", floatWav.getFullPathName(),
                                  "-vn", "-map_metadata", "-1",
                                  "-c:a", encoderFor (codec),
                                  "-b:a", juce::String (bitrateKbps) + "k" };

    // The muxer named rather than guessed from the extension, which is the
    // user's to change in the save panel.
    if (codec == AudioCodec::aac)
        arguments.addArray ({ "-movflags", "+faststart", "-f", "ipod" });
    else
        arguments.addArray ({ "-write_xing", "1", "-f", "mp3" });

    arguments.add (destination.getFullPathName());

    destination.deleteFile();

    juce::ChildProcess process;

    if (! process.start (arguments, juce::ChildProcess::wantStdErr))
        return "Could not start ffmpeg";

    // With -loglevel error it says little, so its output cannot fill the
    // pipe and stall it while this waits.
    while (process.isRunning())
    {
        if (shouldStop != nullptr && shouldStop())
        {
            process.kill();
            destination.deleteFile();
            return "cancelled";
        }

        juce::Thread::sleep (20);
    }

    const auto said = process.readAllProcessOutput();

    if (process.getExitCode() != 0 || ! destination.existsAsFile())
    {
        destination.deleteFile();
        const auto tail = lastLines (said);
        return "ffmpeg could not write the file" + (tail.isNotEmpty() ? ":\n" + tail : juce::String());
    }

    return {};
}

} // namespace carve::app

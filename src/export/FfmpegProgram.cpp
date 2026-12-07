#include "FfmpegProgram.h"

#include "FfmpegVideoPlan.h"

#include <unistd.h>

namespace carve::app::ffmpeg
{

namespace
{
    bool isExecutable (const juce::File& file)
    {
        return file.existsAsFile() && ::access (file.getFullPathName().toRawUTF8(), X_OK) == 0;
    }

    juce::File findFfmpeg()
    {
        const auto chosen = juce::SystemStats::getEnvironmentVariable ("CARVE_FFMPEG", {});

        if (chosen.isNotEmpty())
            return juce::File::isAbsolutePath (chosen) && isExecutable (juce::File (chosen)) ? juce::File (chosen)
                                                                                             : juce::File();

        auto directories = juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("PATH", {}), ":", "");
        directories.addArray ({ "/usr/local/bin", "/usr/bin", "/snap/bin", "/opt/homebrew/bin" });

        for (const auto& directory : directories)
        {
            if (! juce::File::isAbsolutePath (directory))
                continue;

            const auto candidate = juce::File (directory).getChildFile ("ffmpeg");

            if (isExecutable (candidate))
                return candidate;
        }

        return {};
    }

    Installed find()
    {
        Installed result;
        const auto program = findFfmpeg();

        if (program == juce::File())
            return result;

        juce::ChildProcess process;

        if (! process.start (juce::StringArray { program.getFullPathName(), "-hide_banner", "-encoders" },
                             juce::ChildProcess::wantStdOut))
            return result;

        const auto listing = process.readAllProcessOutput();
        process.waitForProcessToFinish (5000);

        result.program = program;
        result.encoders = parseEncoders (listing);
        return result;
    }
} // namespace

// Asked for from the export window's constructor, on the message thread,
// and from an encode's: worked out once.
const Installed& getInstalled()
{
    static const Installed result = find();
    return result;
}

} // namespace carve::app::ffmpeg

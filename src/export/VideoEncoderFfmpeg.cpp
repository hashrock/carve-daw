#include "VideoEncoder.h"

#include "FfmpegVideoPlan.h"
#include "VideoEncoderCommon.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <pthread.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

// Linux has no encoder of its own to ask, and building one in brings either
// a patent pool (H.264, AAC) or a file no social site takes (WebM). So the
// video is written by the ffmpeg the user has, run as a separate program:
// frames down a pipe to its stdin, the mixdown WAV handed over as a file.
// See docs/video-export-xplat.md.
namespace carve::app
{

namespace
{
    bool isExecutable (const juce::File& file)
    {
        return file.existsAsFile() && ::access (file.getFullPathName().toRawUTF8(), X_OK) == 0;
    }

    // Where ffmpeg is: $CARVE_FFMPEG if it is set, else the first on the
    // PATH, else the usual places a desktop session's PATH may have missed.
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

    struct Probe
    {
        juce::File program;
        std::optional<ffmpeg::Plan> plan;
        juce::String reason;   // in English: translated where it is shown
    };

    Probe probe()
    {
        Probe result;
        result.program = findFfmpeg();

        if (result.program == juce::File())
        {
            result.reason = NEEDS_TRANS ("Install ffmpeg to export video");
            return result;
        }

        juce::ChildProcess process;

        if (! process.start (juce::StringArray { result.program.getFullPathName(), "-hide_banner", "-encoders" },
                             juce::ChildProcess::wantStdOut))
        {
            result.reason = NEEDS_TRANS ("Install ffmpeg to export video");
            return result;
        }

        const auto listing = process.readAllProcessOutput();
        process.waitForProcessToFinish (5000);

        result.plan = ffmpeg::choosePlan (ffmpeg::parseEncoders (listing));

        if (! result.plan)
            result.reason = NEEDS_TRANS ("This ffmpeg has no H.264 or VP9 encoder");

        return result;
    }

    // Asked for from the export window's constructor, on the message
    // thread, and from the encode's: worked out once.
    const Probe& getProbe()
    {
        static const Probe result = probe();
        return result;
    }

    // A write to a pipe whose reader has gone raises SIGPIPE, which would
    // end the whole app when ffmpeg stops early. Held off on this thread
    // while the pipe is written: the write fails with EPIPE instead.
    class SigpipeGuard
    {
    public:
        SigpipeGuard()
        {
            sigemptyset (&pipeOnly);
            sigaddset (&pipeOnly, SIGPIPE);

            sigset_t pending;
            sigpending (&pending);
            alreadyPending = sigismember (&pending, SIGPIPE) == 1;

            blocked = pthread_sigmask (SIG_BLOCK, &pipeOnly, &previous) == 0;
        }

        ~SigpipeGuard()
        {
            if (! blocked)
                return;

           #if defined (__linux__)
            // Take back a SIGPIPE this thread raised, before it is let
            // through. (The Mac has F_SETNOSIGPIPE, so none is raised.)
            if (! alreadyPending)
            {
                const timespec zero {};

                while (sigtimedwait (&pipeOnly, nullptr, &zero) == SIGPIPE)
                {
                }
            }
           #endif

            pthread_sigmask (SIG_SETMASK, &previous, nullptr);
        }

    private:
        sigset_t pipeOnly {}, previous {};
        bool blocked = false, alreadyPending = false;
    };

    // ffmpeg, running, with its stdin a pipe to us and its stderr a file.
    class FfmpegProcess
    {
    public:
        ~FfmpegProcess()
        {
            kill();
        }

        juce::String start (const juce::File& program, const juce::StringArray& arguments, const juce::File& log)
        {
            int fds[2];

            if (::pipe (fds) != 0)
                return "Could not start ffmpeg: " + juce::String (std::strerror (errno));

            ::fcntl (fds[1], F_SETFD, FD_CLOEXEC);
           #if defined (F_SETNOSIGPIPE)
            ::fcntl (fds[1], F_SETNOSIGPIPE, 1);
           #endif

            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init (&actions);
            posix_spawn_file_actions_adddup2 (&actions, fds[0], STDIN_FILENO);
            posix_spawn_file_actions_addclose (&actions, fds[0]);
            posix_spawn_file_actions_addclose (&actions, fds[1]);
            posix_spawn_file_actions_addopen (&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
            posix_spawn_file_actions_addopen (&actions, STDERR_FILENO, log.getFullPathName().toRawUTF8(),
                                              O_WRONLY | O_CREAT | O_TRUNC, 0600);

            const auto path = program.getFullPathName();
            std::vector<std::string> strings { path.toStdString() };

            for (const auto& argument : arguments)
                strings.push_back (argument.toStdString());

            std::vector<char*> argv;

            for (auto& s : strings)
                argv.push_back (s.data());

            argv.push_back (nullptr);

            const auto spawned = posix_spawn (&pid, strings[0].c_str(), &actions, nullptr, argv.data(), environ);
            posix_spawn_file_actions_destroy (&actions);
            ::close (fds[0]);

            if (spawned != 0)
            {
                ::close (fds[1]);
                pid = -1;
                return "Could not start ffmpeg: " + juce::String (std::strerror (spawned));
            }

            input = fds[1];
            return {};
        }

        // All of it, or false when ffmpeg has stopped reading.
        bool write (const void* data, size_t size)
        {
            auto* bytes = static_cast<const char*> (data);

            while (size > 0)
            {
                const auto written = ::write (input, bytes, size);

                if (written < 0)
                {
                    if (errno == EINTR)
                        continue;

                    return false;
                }

                bytes += written;
                size -= (size_t) written;
            }

            return true;
        }

        // No more frames: ffmpeg finishes the file. Its exit status.
        int finish()
        {
            closeInput();
            return wait();
        }

        void kill()
        {
            closeInput();

            if (pid > 0)
            {
                ::kill (pid, SIGKILL);
                wait();
            }
        }

    private:
        void closeInput()
        {
            if (input >= 0)
                ::close (input);

            input = -1;
        }

        int wait()
        {
            if (pid <= 0)
                return -1;

            int status = 0;

            while (::waitpid (pid, &status, 0) < 0 && errno == EINTR)
            {
            }

            pid = -1;
            return WIFEXITED (status) ? WEXITSTATUS (status) : -1;
        }

        pid_t pid = -1;
        int input = -1;
    };

    // The end of what ffmpeg said, for the error.
    juce::String tailOf (const juce::File& log)
    {
        auto lines = juce::StringArray::fromLines (log.loadFileAsString().trim());
        lines.removeEmptyStrings();

        if (lines.size() > 4)
            lines.removeRange (0, lines.size() - 4);

        return lines.joinIntoString ("\n");
    }
} // namespace

std::optional<VideoFormat> getVideoFormat()
{
    if (const auto& plan = getProbe().plan)
        return VideoFormat { plan->formatName, plan->extension };

    return std::nullopt;
}

juce::String getVideoUnavailableReason()
{
    return juce::translate (getProbe().reason);
}

juce::String encodeVideo (const VideoEncodeJob& job, std::atomic<float>& progress, std::function<bool()> shouldStop)
{
    const auto& found = getProbe();

    if (! found.plan)
        return getVideoUnavailableReason();

    video::MixdownReader mixdown (job.audioFile);

    if (! mixdown.isOpen())
        return "Could not read the rendered audio";

    // Written beside the destination under another name, and moved into
    // place only when ffmpeg says it is done: half a video plays nowhere.
    const auto partial = job.destination.getSiblingFile ("." + job.destination.getFileNameWithoutExtension()
                                                         + ".carve-partial" + job.destination.getFileExtension());
    const auto log = juce::File::createTempFile (".log");

    ffmpeg::Job command;
    command.width = video::width;
    command.height = video::height;
    command.fps = video::fps;
    command.audioFile = job.audioFile;
    command.audioChannels = mixdown.getNumChannels();
    command.output = partial;

    FfmpegProcess process;
    auto error = process.start (found.program, ffmpeg::buildArguments (*found.plan, command), log);

    if (error.isNotEmpty())
    {
        log.deleteFile();
        return error;
    }

    const auto totalFrames = video::totalFramesFor (job);
    video::FrameRenderer frames (job);
    std::vector<std::uint8_t> packed;
    bool cancelled = false;

    {
        const SigpipeGuard guard;

        for (int frame = 0; frame < totalFrames; ++frame)
        {
            if (shouldStop != nullptr && shouldStop())
            {
                cancelled = true;
                break;
            }

            const juce::Image::BitmapData pixels (frames.render (frame), juce::Image::BitmapData::readOnly);
            const auto rowBytes = (size_t) video::width * 4;
            bool written = true;

            if ((size_t) pixels.lineStride == rowBytes && pixels.pixelStride == 4)
            {
                written = process.write (pixels.data, rowBytes * (size_t) video::height);
            }
            else
            {
                packed.resize (rowBytes * (size_t) video::height);

                for (int y = 0; y < video::height; ++y)
                    std::memcpy (packed.data() + (size_t) y * rowBytes, pixels.getLinePointer (y), rowBytes);

                written = process.write (packed.data(), packed.size());
            }

            if (! written)
            {
                // ffmpeg stopped reading: it says why in its log.
                process.finish();
                error = "ffmpeg stopped";
                break;
            }

            // The sound is ffmpeg's to read and encode, in step with the
            // pictures; most of the work is drawing them.
            progress = 0.95f * (float) (frame + 1) / (float) totalFrames;
        }
    }

    if (cancelled)
    {
        process.kill();
        partial.deleteFile();
        log.deleteFile();
        return {};
    }

    if (error.isEmpty() && process.finish() != 0)
        error = "ffmpeg could not write the video";

    if (error.isNotEmpty())
    {
        const auto said = tailOf (log);

        if (said.isNotEmpty())
            error += ":\n" + said;
    }
    else if (! partial.moveFileTo (job.destination))
    {
        error = "Could not move the video into place";
    }

    partial.deleteFile();
    log.deleteFile();
    progress = 1.0f;
    return error;
}

} // namespace carve::app

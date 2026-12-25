#include "VideoEncoder.h"
#include "VideoEncoderCommon.h"

#include "MediaFoundationCommon.h"

// Windows' own encoders, through Media Foundation's Sink Writer: H.264 and
// AAC in an MP4, as the Mac writes, with nothing added to the build. The N
// editions have no Media Foundation until the Media Feature Pack is put in,
// so its DLLs are delay-loaded (see CMakeLists.txt) and looked for before
// anything in them is called.
namespace carve::app
{

namespace
{
    using namespace mf;

    struct Probe
    {
        bool available = false;
        juce::String reason;   // in English: translated where it is shown
    };

    Probe probe()
    {
        if (! hasMediaFoundation())
            return { false, NEEDS_TRANS ("Video export needs the Windows Media Feature Pack") };

        const Scope mediaFoundation;

        if (! mediaFoundation.ok())
            return { false, NEEDS_TRANS ("Video export needs the Windows Media Feature Pack") };

        if (! hasEncoder (MFT_CATEGORY_VIDEO_ENCODER, MFMediaType_Video, MFVideoFormat_H264)
            || ! hasEncoder (MFT_CATEGORY_AUDIO_ENCODER, MFMediaType_Audio, MFAudioFormat_AAC))
            return { false, NEEDS_TRANS ("This Windows has no H.264 or AAC encoder") };

        return { true, {} };
    }

    const Probe& getProbe()
    {
        static const Probe result = probe();
        return result;
    }

    ComPtr<IMFMediaType> videoType (const GUID& subtype, visual::VideoSize size)
    {
        ComPtr<IMFMediaType> type;
        check (::MFCreateMediaType (&type), "Could not describe the video");
        check (type->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Video), "Could not describe the video");
        check (type->SetGUID (MF_MT_SUBTYPE, subtype), "Could not describe the video");
        check (type->SetUINT32 (MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "Could not describe the video");
        check (::MFSetAttributeSize (type.Get(), MF_MT_FRAME_SIZE, (UINT32) size.width, (UINT32) size.height), "Could not describe the video");
        check (::MFSetAttributeRatio (type.Get(), MF_MT_FRAME_RATE, video::fps, 1), "Could not describe the video");
        check (::MFSetAttributeRatio (type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1), "Could not describe the video");
        return type;
    }

    ComPtr<IMFMediaType> audioType (const GUID& subtype, int sampleRate, int channels)
    {
        ComPtr<IMFMediaType> type;
        check (::MFCreateMediaType (&type), "Could not describe the sound");
        check (type->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio), "Could not describe the sound");
        check (type->SetGUID (MF_MT_SUBTYPE, subtype), "Could not describe the sound");
        check (type->SetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, 16), "Could not describe the sound");
        check (type->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32) sampleRate), "Could not describe the sound");
        check (type->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, (UINT32) channels), "Could not describe the sound");
        return type;
    }

    juce::String encode (const VideoEncodeJob& job, std::atomic<float>& progress, const std::function<bool()>& shouldStop)
    {
        video::MixdownReader mixdown (job.audioFile, video::silenceAfter (job));

        if (! mixdown.isOpen())
            return "Could not read the rendered audio";

        const auto sampleRate = juce::roundToInt (mixdown.getSampleRate());
        const auto channels = mixdown.getNumChannels();
        const auto totalSamples = mixdown.getTotalSamples();

        // Windows' AAC encoder takes 44.1 or 48 kHz and nothing else; the
        // export offers no other rate for a video.
        if (sampleRate != 44100 && sampleRate != 48000)
            return "A video's sound has to be 44.1 or 48 kHz";

        const Scope mediaFoundation;

        if (! mediaFoundation.ok())
            return "Could not start Media Foundation: " + describe (mediaFoundation.started);

        job.destination.deleteFile();

        ComPtr<IMFAttributes> attributes;
        check (::MFCreateAttributes (&attributes, 2), "Could not start the video file");
        // Not live: as fast as it goes. The software encoders only, left at
        // the default: a GPU's encoder handed RGB without a Direct3D device
        // fails on some drivers, and drawing the frames costs more than
        // encoding them anyway.
        attributes->SetUINT32 (MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        attributes->SetGUID (MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);

        ComPtr<IMFSinkWriter> writer;
        check (::MFCreateSinkWriterFromURL (job.destination.getFullPathName().toWideCharPointer(), nullptr,
                                            attributes.Get(), &writer),
               "Could not start the video file");

        // H.264 High at 720p30 (across or upright) and 8 Mbit/s, as the Mac's.
        DWORD videoStream = 0;
        {
            auto out = videoType (MFVideoFormat_H264, job.size);
            check (out->SetUINT32 (MF_MT_AVG_BITRATE, 8'000'000), "Could not describe the video");
            check (out->SetUINT32 (MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High), "Could not describe the video");
            check (writer->AddStream (out.Get(), &videoStream), "This system cannot write H.264");

            // What it is handed: BGRA, top row first (a positive stride).
            // The Sink Writer puts in the converter to the encoder's YUV.
            auto in = videoType (MFVideoFormat_RGB32, job.size);
            check (in->SetUINT32 (MF_MT_DEFAULT_STRIDE, (UINT32) (job.size.width * 4)), "Could not describe the video");
            check (writer->SetInputMediaType (videoStream, in.Get(), nullptr), "This system cannot convert the video for H.264");
        }

        // AAC-LC. Windows' encoder offers 96, 128, 160 and 192 kbit/s.
        DWORD audioStream = 0;
        {
            auto out = audioType (MFAudioFormat_AAC, sampleRate, channels);
            check (out->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, channels > 1 ? 24000 : 16000), "Could not describe the sound");
            check (writer->AddStream (out.Get(), &audioStream), "This system cannot write AAC");

            auto in = audioType (MFAudioFormat_PCM, sampleRate, channels);
            check (in->SetUINT32 (MF_MT_AUDIO_BLOCK_ALIGNMENT, (UINT32) (channels * 2)), "Could not describe the sound");
            check (in->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32) (sampleRate * channels * 2)), "Could not describe the sound");
            check (writer->SetInputMediaType (audioStream, in.Get(), nullptr), "This system cannot encode the sound as AAC");
        }

        check (writer->BeginWriting(), "Could not start the video file");

        const auto totalFrames = video::totalFramesFor (job);
        video::FrameRenderer frames (job);
        std::vector<std::uint8_t> packed ((size_t) job.size.width * 4 * (size_t) job.size.height);
        std::vector<std::int16_t> sound;

        // The sound up to `until` (in samples): written after each frame,
        // so the two arrive at the writer side by side.
        auto writeSound = [&] (std::int64_t until)
        {
            while (mixdown.getPosition() < until && ! mixdown.isFinished())
            {
                const auto start = mixdown.getPosition();
                const auto count = mixdown.read (sound, (int) juce::jmin ((std::int64_t) 4096, until - start));

                if (count <= 0)
                    break;

                const auto from = start * unitsPerSecond / sampleRate;
                const auto to = (start + count) * unitsPerSecond / sampleRate;
                auto sample = sampleOf (sound.data(), (DWORD) (sound.size() * sizeof (std::int16_t)), from, to - from);
                check (writer->WriteSample (audioStream, sample.Get()), "Could not write the sound");
            }
        };

        for (int frame = 0; frame < totalFrames; ++frame)
        {
            if (shouldStop != nullptr && shouldStop())
            {
                writer.Reset();
                job.destination.deleteFile();
                return {};
            }

            {
                const juce::Image::BitmapData pixels (frames.render (frame), juce::Image::BitmapData::readOnly);
                const auto rowBytes = (size_t) job.size.width * 4;

                for (int y = 0; y < job.size.height; ++y)
                    std::memcpy (packed.data() + (size_t) y * rowBytes, pixels.getLinePointer (y), rowBytes);
            }

            const auto from = video::frameTime (frame, unitsPerSecond);
            const auto to = video::frameTime (frame + 1, unitsPerSecond);
            auto sample = sampleOf (packed.data(), (DWORD) packed.size(), from, to - from);
            check (writer->WriteSample (videoStream, sample.Get()), "Could not write a video frame");

            writeSound ((std::int64_t) (frame + 1) * sampleRate / video::fps);
            progress = video::progressFor (frame + 1, totalFrames, mixdown.getPosition(), totalSamples);
        }

        writeSound (totalSamples);

        if (shouldStop != nullptr && shouldStop())
        {
            writer.Reset();
            job.destination.deleteFile();
            return {};
        }

        check (writer->Finalize(), "Could not finish the video");
        progress = 1.0f;
        return {};
    }
} // namespace

std::optional<VideoFormat> getVideoFormat()
{
    if (getProbe().available)
        return VideoFormat { "MP4 video (H.264 / AAC)", ".mp4" };

    return std::nullopt;
}

juce::String getVideoUnavailableReason()
{
    return juce::translate (getProbe().reason);
}

juce::String encodeVideo (const VideoEncodeJob& job, std::atomic<float>& progress, std::function<bool()> shouldStop)
{
    if (! getProbe().available)
        return getVideoUnavailableReason();

    try
    {
        return encode (job, progress, shouldStop);
    }
    catch (const Failure& failure)
    {
        // The writer is gone with the stack; what it left is not a video.
        job.destination.deleteFile();
        return failure.message;
    }
}

} // namespace carve::app

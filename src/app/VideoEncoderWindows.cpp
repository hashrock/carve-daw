#include "VideoEncoder.h"
#include "VideoEncoderCommon.h"

// After JUCE, so the system's macros never meet JUCE's declarations.
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#include <wrl/client.h>

#include <cstring>
#include <system_error>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
 #define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

// Windows' own encoders, through Media Foundation's Sink Writer: H.264 and
// AAC in an MP4, as the Mac writes, with nothing added to the build. The N
// editions have no Media Foundation until the Media Feature Pack is put in,
// so its DLLs are delay-loaded (see CMakeLists.txt) and looked for before
// anything in them is called.
namespace carve::app
{

namespace
{
    using Microsoft::WRL::ComPtr;

    juce::String describe (HRESULT hr)
    {
        return juce::String (std::system_category().message ((int) hr)).trim()
             + " (0x" + juce::String::toHexString ((int) hr) + ")";
    }

    bool hasSystemDll (const wchar_t* name)
    {
        if (auto* library = ::LoadLibraryExW (name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        {
            ::FreeLibrary (library);
            return true;
        }

        return false;
    }

    // COM and Media Foundation for as long as one of these lives. COM may
    // already be set up on this thread the other way (JUCE's message thread
    // is single-threaded); Media Foundation works either way.
    struct MediaFoundationScope
    {
        MediaFoundationScope()
        {
            const auto com = ::CoInitializeEx (nullptr, COINIT_MULTITHREADED);
            comStarted = SUCCEEDED (com);
            started = ::MFStartup (MF_VERSION, MFSTARTUP_LITE);
        }

        ~MediaFoundationScope()
        {
            if (SUCCEEDED (started))
                ::MFShutdown();

            if (comStarted)
                ::CoUninitialize();
        }

        bool ok() const  { return SUCCEEDED (started); }

        bool comStarted = false;
        HRESULT started = E_FAIL;
    };

    bool hasEncoder (const GUID& category, const GUID& majorType, const GUID& subtype)
    {
        MFT_REGISTER_TYPE_INFO output { majorType, subtype };
        IMFActivate** activates = nullptr;
        UINT32 count = 0;

        const auto hr = ::MFTEnumEx (category,
                                     MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE
                                         | MFT_ENUM_FLAG_SORTANDFILTER,
                                     nullptr, &output, &activates, &count);

        for (UINT32 i = 0; i < count; ++i)
            activates[i]->Release();

        ::CoTaskMemFree (activates);
        return SUCCEEDED (hr) && count > 0;
    }

    struct Probe
    {
        bool available = false;
        juce::String reason;   // in English: translated where it is shown
    };

    Probe probe()
    {
        if (! hasSystemDll (L"mfplat.dll") || ! hasSystemDll (L"mfreadwrite.dll"))
            return { false, NEEDS_TRANS ("Video export needs the Windows Media Feature Pack") };

        const MediaFoundationScope mf;

        if (! mf.ok())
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

    constexpr LONGLONG unitsPerSecond = 10'000'000;   // Media Foundation's 100 ns

    // Each step either does its part or says what failed.
    struct Failure
    {
        juce::String message;
    };

    void check (HRESULT hr, const char* what)
    {
        if (FAILED (hr))
            throw Failure { juce::String (what) + ": " + describe (hr) };
    }

    ComPtr<IMFMediaType> videoType (const GUID& subtype)
    {
        ComPtr<IMFMediaType> type;
        check (::MFCreateMediaType (&type), "Could not describe the video");
        check (type->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Video), "Could not describe the video");
        check (type->SetGUID (MF_MT_SUBTYPE, subtype), "Could not describe the video");
        check (type->SetUINT32 (MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "Could not describe the video");
        check (::MFSetAttributeSize (type.Get(), MF_MT_FRAME_SIZE, video::width, video::height), "Could not describe the video");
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

    ComPtr<IMFSample> sampleOf (const void* data, DWORD size, LONGLONG start, LONGLONG duration)
    {
        ComPtr<IMFMediaBuffer> buffer;
        check (::MFCreateMemoryBuffer (size, &buffer), "Out of memory");

        BYTE* destination = nullptr;
        check (buffer->Lock (&destination, nullptr, nullptr), "Out of memory");
        std::memcpy (destination, data, size);
        buffer->Unlock();
        check (buffer->SetCurrentLength (size), "Out of memory");

        ComPtr<IMFSample> sample;
        check (::MFCreateSample (&sample), "Out of memory");
        check (sample->AddBuffer (buffer.Get()), "Out of memory");
        check (sample->SetSampleTime (start), "Out of memory");
        check (sample->SetSampleDuration (duration), "Out of memory");
        return sample;
    }

    juce::String encode (const VideoEncodeJob& job, std::atomic<float>& progress, const std::function<bool()>& shouldStop)
    {
        video::MixdownReader mixdown (job.audioFile);

        if (! mixdown.isOpen())
            return "Could not read the rendered audio";

        const auto sampleRate = juce::roundToInt (mixdown.getSampleRate());
        const auto channels = mixdown.getNumChannels();
        const auto totalSamples = mixdown.getTotalSamples();

        // Windows' AAC encoder takes 44.1 or 48 kHz and nothing else; the
        // export offers no other rate for a video.
        if (sampleRate != 44100 && sampleRate != 48000)
            return "A video's sound has to be 44.1 or 48 kHz";

        const MediaFoundationScope mf;

        if (! mf.ok())
            return "Could not start Media Foundation: " + describe (mf.started);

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

        // H.264 High at 720p30 and 8 Mbit/s, as the Mac's.
        DWORD videoStream = 0;
        {
            auto out = videoType (MFVideoFormat_H264);
            check (out->SetUINT32 (MF_MT_AVG_BITRATE, 8'000'000), "Could not describe the video");
            check (out->SetUINT32 (MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High), "Could not describe the video");
            check (writer->AddStream (out.Get(), &videoStream), "This system cannot write H.264");

            // What it is handed: BGRA, top row first (a positive stride).
            // The Sink Writer puts in the converter to the encoder's YUV.
            auto in = videoType (MFVideoFormat_RGB32);
            check (in->SetUINT32 (MF_MT_DEFAULT_STRIDE, (UINT32) (video::width * 4)), "Could not describe the video");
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
        std::vector<std::uint8_t> packed ((size_t) video::width * 4 * (size_t) video::height);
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
                const auto rowBytes = (size_t) video::width * 4;

                for (int y = 0; y < video::height; ++y)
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

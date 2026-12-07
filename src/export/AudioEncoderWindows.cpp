#include "AudioEncoder.h"
#include "VideoEncoderCommon.h"

#include "MediaFoundationCommon.h"

// Windows' own AAC and MP3 encoders, through Media Foundation's Sink
// Writer, as the video's sound is written. The MP3 encoder came with
// Windows 8; both are absent from the N editions without the Media Feature
// Pack, and then neither is offered.
namespace carve::app
{

namespace
{
    using namespace mf;

    struct Probe
    {
        bool aac = false, mp3 = false;
    };

    Probe probe()
    {
        if (! hasMediaFoundation())
            return {};

        const Scope mediaFoundation;

        if (! mediaFoundation.ok())
            return {};

        return { hasEncoder (MFT_CATEGORY_AUDIO_ENCODER, MFMediaType_Audio, MFAudioFormat_AAC),
                 hasEncoder (MFT_CATEGORY_AUDIO_ENCODER, MFMediaType_Audio, MFAudioFormat_MP3) };
    }

    const Probe& getProbe()
    {
        static const Probe result = probe();
        return result;
    }

    bool has (AudioCodec codec)
    {
        return codec == AudioCodec::aac ? getProbe().aac : getProbe().mp3;
    }

    // What the encoder is asked to write. Windows' AAC encoder takes four
    // bitrates (96 to 192 kbit/s, mono or stereo alike); the MP3 encoder the
    // MPEG-1 Layer III ones.
    ComPtr<IMFMediaType> encodedType (AudioCodec codec, int sampleRate, int channels, int kbps)
    {
        ComPtr<IMFMediaType> type;
        check (::MFCreateMediaType (&type), "Could not describe the sound");
        check (type->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio), "Could not describe the sound");
        check (type->SetGUID (MF_MT_SUBTYPE, codec == AudioCodec::aac ? MFAudioFormat_AAC : MFAudioFormat_MP3),
               "Could not describe the sound");
        check (type->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32) sampleRate), "Could not describe the sound");
        check (type->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, (UINT32) channels), "Could not describe the sound");
        check (type->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32) (kbps * 1000 / 8)), "Could not describe the sound");

        if (codec == AudioCodec::aac)
            check (type->SetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, 16), "Could not describe the sound");
        else
            check (type->SetUINT32 (MF_MT_AUDIO_BLOCK_ALIGNMENT, 1), "Could not describe the sound");

        return type;
    }

    juce::String encode (AudioCodec codec, const juce::File& floatWav, const juce::File& destination,
                         int kbps, const std::function<bool()>& shouldStop)
    {
        video::MixdownReader mixdown (floatWav);

        if (! mixdown.isOpen())
            return "Could not read the rendered audio";

        const auto sampleRate = juce::roundToInt (mixdown.getSampleRate());
        const auto channels = mixdown.getNumChannels();

        if (sampleRate != 44100 && sampleRate != 48000)
            return "AAC and MP3 have to be 44.1 or 48 kHz";

        const Scope mediaFoundation;

        if (! mediaFoundation.ok())
            return "Could not start Media Foundation: " + describe (mediaFoundation.started);

        destination.deleteFile();

        ComPtr<IMFAttributes> attributes;
        check (::MFCreateAttributes (&attributes, 2), "Could not start the file");
        attributes->SetUINT32 (MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        attributes->SetGUID (MF_TRANSCODE_CONTAINERTYPE, codec == AudioCodec::aac ? MFTranscodeContainerType_MPEG4
                                                                                   : MFTranscodeContainerType_MP3);

        ComPtr<IMFSinkWriter> writer;
        check (::MFCreateSinkWriterFromURL (destination.getFullPathName().toWideCharPointer(), nullptr,
                                            attributes.Get(), &writer),
               "Could not start the file");

        DWORD stream = 0;
        check (writer->AddStream (encodedType (codec, sampleRate, channels, kbps).Get(), &stream),
               codec == AudioCodec::aac ? "This system cannot write AAC at these settings"
                                        : "This system cannot write MP3 at these settings");
        check (writer->SetInputMediaType (stream, pcmType (sampleRate, channels).Get(), nullptr),
               "This system cannot encode the sound");
        check (writer->BeginWriting(), "Could not start the file");

        std::vector<std::int16_t> sound;

        while (! mixdown.isFinished())
        {
            if (shouldStop != nullptr && shouldStop())
            {
                writer.Reset();
                destination.deleteFile();
                return "cancelled";
            }

            const auto start = mixdown.getPosition();
            const auto count = mixdown.read (sound, 4096);

            if (count <= 0)
                break;

            const auto from = start * unitsPerSecond / sampleRate;
            const auto to = (start + count) * unitsPerSecond / sampleRate;
            auto sample = sampleOf (sound.data(), (DWORD) (sound.size() * sizeof (std::int16_t)), from, to - from);
            check (writer->WriteSample (stream, sample.Get()), "Could not write the sound");
        }

        check (writer->Finalize(), "Could not finish the file");
        return {};
    }
} // namespace

std::optional<AudioCodecFormat> getAudioCodecFormat (AudioCodec codec)
{
    if (! has (codec))
        return std::nullopt;

    if (codec == AudioCodec::aac)
        return AudioCodecFormat { "AAC (.m4a)", ".m4a", { 96, 128, 160, 192 }, 192, 48000 };

    return AudioCodecFormat { "MP3", ".mp3", { 128, 192, 256, 320 }, 320, 48000 };
}

juce::String encodeAudio (AudioCodec codec, const juce::File& floatWav, const juce::File& destination,
                          int bitrateKbps, const std::function<bool()>& shouldStop)
{
    if (! has (codec))
        return codec == AudioCodec::aac ? "This Windows has no AAC encoder" : "This Windows has no MP3 encoder";

    try
    {
        return encode (codec, floatWav, destination, bitrateKbps, shouldStop);
    }
    catch (const Failure& failure)
    {
        destination.deleteFile();
        return failure.message;
    }
}

} // namespace carve::app

#include "AudioEncoder.h"

#import <AudioToolbox/AudioToolbox.h>

#include <vector>

#include "VideoEncoderCommon.h"

// AAC-LC in an .m4a through ExtAudioFile: the system's own encoder, the one
// the video export's sound goes through too. The Mac and the iPad have no
// MP3 encoder, so that is not offered here.
namespace carve::app
{

namespace
{
    juce::String describe (OSStatus status)
    {
        return "OSStatus " + juce::String ((int) status);
    }

    // The encoder's bitrates are a fixed list that depends on the rate and the
    // channels (mono stops lower). The one asked for if it is there, else the
    // nearest below it, else the lowest.
    void setBitrate (ExtAudioFileRef file, int kbps)
    {
        AudioConverterRef converter = nullptr;
        UInt32 size = sizeof (AudioConverterRef);   // the property is the pointer itself

        if (ExtAudioFileGetProperty (file, kExtAudioFileProperty_AudioConverter, &size, static_cast<void*> (&converter)) != noErr
            || converter == nullptr)
            return;

        UInt32 wanted = (UInt32) kbps * 1000;

        if (AudioConverterGetPropertyInfo (converter, kAudioConverterApplicableEncodeBitRates, &size, nullptr) == noErr
            && size >= sizeof (AudioValueRange))
        {
            std::vector<AudioValueRange> ranges (size / sizeof (AudioValueRange));

            if (AudioConverterGetProperty (converter, kAudioConverterApplicableEncodeBitRates, &size, ranges.data()) == noErr)
            {
                UInt32 below = 0, lowest = 0xffffffff;

                for (const auto& range : ranges)
                {
                    const auto rate = (UInt32) range.mMinimum;
                    lowest = juce::jmin (lowest, rate);

                    if (rate <= wanted)
                        below = juce::jmax (below, rate);
                }

                wanted = below > 0 ? below : lowest;
            }
        }

        AudioConverterSetProperty (converter, kAudioConverterEncodeBitRate, sizeof (wanted), &wanted);

        // The converter has been changed behind ExtAudioFile's back: it has
        // to be told to take the new settings.
        CFArrayRef config = nullptr;
        ExtAudioFileSetProperty (file, kExtAudioFileProperty_ConverterConfig, sizeof (CFArrayRef), static_cast<const void*> (&config));
    }
} // namespace

std::optional<AudioCodecFormat> getAudioCodecFormat (AudioCodec codec)
{
    if (codec != AudioCodec::aac)
        return std::nullopt;

    return AudioCodecFormat { "AAC (.m4a)", ".m4a", { 128, 192, 256, 320 }, 256, 48000 };
}

juce::String encodeAudio (AudioCodec codec, const juce::File& floatWav, const juce::File& destination,
                          int bitrateKbps, const std::function<bool()>& shouldStop)
{
    if (codec != AudioCodec::aac)
        return "This system cannot write MP3";

    video::MixdownReader mixdown (floatWav);

    if (! mixdown.isOpen())
        return "Could not read the rendered audio";

    const auto sampleRate = mixdown.getSampleRate();
    const auto channels = (UInt32) mixdown.getNumChannels();

    AudioStreamBasicDescription aac {};
    aac.mFormatID = kAudioFormatMPEG4AAC;
    aac.mSampleRate = sampleRate;
    aac.mChannelsPerFrame = channels;

    AudioStreamBasicDescription pcm {};
    pcm.mFormatID = kAudioFormatLinearPCM;
    pcm.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    pcm.mSampleRate = sampleRate;
    pcm.mChannelsPerFrame = channels;
    pcm.mBitsPerChannel = 32;
    pcm.mFramesPerPacket = 1;
    pcm.mBytesPerFrame = 4 * channels;
    pcm.mBytesPerPacket = 4 * channels;

    destination.deleteFile();

    const auto path = destination.getFullPathName();
    CFURLRef url = CFURLCreateFromFileSystemRepresentation (nullptr, (const UInt8*) path.toRawUTF8(),
                                                            (CFIndex) path.getNumBytesAsUTF8(), false);
    ExtAudioFileRef file = nullptr;
    auto status = ExtAudioFileCreateWithURL (url, kAudioFileM4AType, &aac, nullptr, kAudioFileFlags_EraseFile, &file);
    CFRelease (url);

    if (status != noErr || file == nullptr)
        return "This system cannot write AAC: " + describe (status);

    status = ExtAudioFileSetProperty (file, kExtAudioFileProperty_ClientDataFormat, sizeof (pcm), &pcm);

    if (status != noErr)
    {
        ExtAudioFileDispose (file);
        destination.deleteFile();
        return "This system cannot encode the sound as AAC: " + describe (status);
    }

    setBitrate (file, bitrateKbps);

    std::vector<float> samples;
    juce::String error;

    while (! mixdown.isFinished())
    {
        if (shouldStop != nullptr && shouldStop())
        {
            error = "cancelled";
            break;
        }

        const auto count = mixdown.read (samples, 4096);

        if (count <= 0)
            break;

        AudioBufferList buffers;
        buffers.mNumberBuffers = 1;
        buffers.mBuffers[0].mNumberChannels = channels;
        buffers.mBuffers[0].mDataByteSize = (UInt32) (samples.size() * sizeof (float));
        buffers.mBuffers[0].mData = samples.data();

        if ((status = ExtAudioFileWrite (file, (UInt32) count, &buffers)) != noErr)
        {
            error = "Could not write the sound: " + describe (status);
            break;
        }
    }

    // Disposing is what flushes the encoder and writes the file's index.
    if ((status = ExtAudioFileDispose (file)) != noErr && error.isEmpty())
        error = "Could not finish the file: " + describe (status);

    if (error.isNotEmpty())
        destination.deleteFile();

    return error;
}

} // namespace carve::app

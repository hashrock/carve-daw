#include "VideoEncoder.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_graphics/juce_graphics.h>

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include "visual/MediaCache.h"

// Built without ARC, as the rest of the app's Objective-C++ is: what is
// alloc'd here is released here, and everything else is autoreleased inside
// a pool per step of the loop.
namespace carve::app
{

namespace
{
    juce::String describe (NSError* error)
    {
        return error != nil ? juce::String::fromUTF8 (error.localizedDescription.UTF8String)
                            : juce::String ("unknown error");
    }

    // One frame of the song into a pixel buffer. A juce ARGB image is BGRA
    // in memory on every Apple machine, which is what the buffer is asked
    // to be, so this is a row-by-row copy.
    bool drawFrame (CVPixelBufferRef buffer, juce::Image& canvas, const visual::VisualScene& scene, double seconds)
    {
        {
            juce::Graphics g (canvas);
            visual::renderFrame (g, canvas.getBounds().toFloat(), scene, seconds, visual::getSharedMediaCache());
        }

        if (CVPixelBufferLockBaseAddress (buffer, 0) != kCVReturnSuccess)
            return false;

        auto* destination = static_cast<std::uint8_t*> (CVPixelBufferGetBaseAddress (buffer));
        const auto destinationStride = CVPixelBufferGetBytesPerRow (buffer);
        const juce::Image::BitmapData source (canvas, juce::Image::BitmapData::readOnly);
        const auto rowBytes = (size_t) canvas.getWidth() * 4;

        for (int y = 0; y < canvas.getHeight(); ++y)
            std::memcpy (destination + (size_t) y * destinationStride, source.getLinePointer (y), rowBytes);

        CVPixelBufferUnlockBaseAddress (buffer, 0);
        return true;
    }
} // namespace

bool canEncodeVideo()
{
    return true;
}

juce::String encodeVideo (const VideoEncodeJob& job, std::atomic<float>& progress, std::function<bool()> shouldStop)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (job.audioFile));

    if (reader == nullptr)
        return "Could not read the rendered audio";

    const auto sampleRate = reader->sampleRate;
    const int channels = juce::jlimit (1, 2, (int) reader->numChannels);
    const auto totalSamples = reader->lengthInSamples;

    constexpr int fps = visual::videoFps;
    const auto totalFrames = juce::jmax (1, (int) std::ceil (job.lengthSeconds * fps));

    job.destination.deleteFile();

    AVAssetWriter* writer = nil;
    CMAudioFormatDescriptionRef audioFormat = nullptr;
    juce::String error;

    @autoreleasepool
    {
        NSError* nsError = nil;
        NSString* path = [NSString stringWithUTF8String: job.destination.getFullPathName().toRawUTF8()];

        if (path == nil)
            return "Could not start the video file";

        NSURL* url = [NSURL fileURLWithPath: path];
        writer = [[AVAssetWriter alloc] initWithURL: url fileType: AVFileTypeMPEG4 error: &nsError];

        if (writer == nil)
            return "Could not start the video file: " + describe (nsError);

        // H.264 at 720p30, a generous bitrate: hand-drawn flat colour
        // compresses well, and a shaking picture needs the headroom.
        NSDictionary* videoSettings = @{
            AVVideoCodecKey: AVVideoCodecTypeH264,
            AVVideoWidthKey: @(visual::videoWidth),
            AVVideoHeightKey: @(visual::videoHeight),
            AVVideoCompressionPropertiesKey: @{
                AVVideoAverageBitRateKey: @(8000000),
                AVVideoExpectedSourceFrameRateKey: @(fps),
                AVVideoMaxKeyFrameIntervalKey: @(fps * 2),
            },
        };

        AVAssetWriterInput* videoInput = [AVAssetWriterInput assetWriterInputWithMediaType: AVMediaTypeVideo
                                                                            outputSettings: videoSettings];
        videoInput.expectsMediaDataInRealTime = NO;

        NSDictionary* pixelAttributes = @{
            (id) kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
            (id) kCVPixelBufferWidthKey: @(visual::videoWidth),
            (id) kCVPixelBufferHeightKey: @(visual::videoHeight),
        };

        AVAssetWriterInputPixelBufferAdaptor* adaptor =
            [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput: videoInput
                                                                               sourcePixelBufferAttributes: pixelAttributes];

        // AAC at the mixdown's own rate.
        AudioChannelLayout layout {};
        layout.mChannelLayoutTag = channels == 2 ? kAudioChannelLayoutTag_Stereo : kAudioChannelLayoutTag_Mono;

        NSDictionary* audioSettings = @{
            AVFormatIDKey: @(kAudioFormatMPEG4AAC),
            AVSampleRateKey: @(sampleRate),
            AVNumberOfChannelsKey: @(channels),
            AVEncoderBitRateKey: @(channels == 2 ? 256000 : 128000),
            AVChannelLayoutKey: [NSData dataWithBytes: &layout length: sizeof (layout)],
        };

        AVAssetWriterInput* audioInput = [AVAssetWriterInput assetWriterInputWithMediaType: AVMediaTypeAudio
                                                                            outputSettings: audioSettings];
        audioInput.expectsMediaDataInRealTime = NO;

        if (! [writer canAddInput: videoInput] || ! [writer canAddInput: audioInput])
        {
            [writer release];
            return "This system cannot write H.264 and AAC";
        }

        [writer addInput: videoInput];
        [writer addInput: audioInput];

        if (! [writer startWriting])
        {
            error = "Could not start the video file: " + describe (writer.error);
            [writer release];
            return error;
        }

        [writer startSessionAtSourceTime: kCMTimeZero];

        // What the samples handed to the writer are: float, interleaved.
        AudioStreamBasicDescription pcm {};
        pcm.mSampleRate = sampleRate;
        pcm.mFormatID = kAudioFormatLinearPCM;
        pcm.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        pcm.mBytesPerPacket = (UInt32) (4 * channels);
        pcm.mFramesPerPacket = 1;
        pcm.mBytesPerFrame = (UInt32) (4 * channels);
        pcm.mChannelsPerFrame = (UInt32) channels;
        pcm.mBitsPerChannel = 32;
        CMAudioFormatDescriptionCreate (kCFAllocatorDefault, &pcm, 0, nullptr, 0, nullptr, nullptr, &audioFormat);

        juce::Image canvas (juce::Image::ARGB, visual::videoWidth, visual::videoHeight, true,
                            juce::SoftwareImageType());
        juce::AudioBuffer<float> block (channels, 4096);
        std::vector<float> interleaved;

        int frame = 0;
        juce::int64 samplePosition = 0;
        bool videoDone = false, audioDone = totalSamples <= 0;
        bool cancelled = false;

        if (audioDone)
            [audioInput markAsFinished];

        // The writer interleaves the two as it goes and stops taking one that
        // runs too far ahead of the other, so they are fed side by side.
        while (! videoDone || ! audioDone)
        {
            if (shouldStop != nullptr && shouldStop())
            {
                cancelled = true;
                break;
            }

            bool fed = false;

            @autoreleasepool
            {
                const auto videoSeconds = (double) frame / fps;
                const auto audioSeconds = (double) samplePosition / sampleRate;

                if (! videoDone && videoInput.readyForMoreMediaData && (audioDone || videoSeconds <= audioSeconds + 0.5))
                {
                    CVPixelBufferRef buffer = nullptr;

                    CVPixelBufferPoolRef pool = adaptor.pixelBufferPool;

                    if (pool == nullptr
                         || CVPixelBufferPoolCreatePixelBuffer (kCFAllocatorDefault, (CVPixelBufferPoolRef _Nonnull) pool, &buffer) != kCVReturnSuccess)
                    {
                        error = "Could not make a video frame";
                        break;
                    }

                    const bool drawn = drawFrame (buffer, canvas, job.scene, job.startSeconds + videoSeconds);
                    const bool appended = drawn && [adaptor appendPixelBuffer: buffer withPresentationTime: CMTimeMake (frame, fps)];
                    CVPixelBufferRelease (buffer);

                    if (! appended)
                    {
                        error = "Could not write a video frame: " + describe (writer.error);
                        break;
                    }

                    if (++frame >= totalFrames)
                    {
                        videoDone = true;
                        [videoInput markAsFinished];
                    }

                    fed = true;
                }

                if (! audioDone && audioInput.readyForMoreMediaData)
                {
                    const auto count = (int) juce::jmin ((juce::int64) block.getNumSamples(), totalSamples - samplePosition);
                    reader->read (&block, 0, count, samplePosition, true, channels > 1);

                    interleaved.resize ((size_t) count * (size_t) channels);
                    for (int i = 0; i < count; ++i)
                        for (int c = 0; c < channels; ++c)
                            interleaved[(size_t) (i * channels + c)] = block.getSample (c, i);

                    const auto bytes = interleaved.size() * sizeof (float);
                    CMBlockBufferRef data = nullptr;
                    CMSampleBufferRef sample = nullptr;

                    bool appended = CMBlockBufferCreateWithMemoryBlock (kCFAllocatorDefault, nullptr, bytes, kCFAllocatorDefault,
                                                                        nullptr, 0, bytes, kCMBlockBufferAssureMemoryNowFlag, &data) == kCMBlockBufferNoErr
                                    && CMBlockBufferReplaceDataBytes (interleaved.data(), data, 0, bytes) == kCMBlockBufferNoErr
                                    && CMAudioSampleBufferCreateReadyWithPacketDescriptions (kCFAllocatorDefault, data, audioFormat, count,
                                                                                             CMTimeMake (samplePosition, (int32_t) sampleRate),
                                                                                             nullptr, &sample) == noErr
                                    && [audioInput appendSampleBuffer: sample];

                    if (sample != nullptr)
                        CFRelease (sample);

                    if (data != nullptr)
                        CFRelease (data);

                    if (! appended)
                    {
                        error = "Could not write the sound: " + describe (writer.error);
                        break;
                    }

                    samplePosition += count;

                    if (samplePosition >= totalSamples)
                    {
                        audioDone = true;
                        [audioInput markAsFinished];
                    }

                    fed = true;
                }
            }

            if (writer.status == AVAssetWriterStatusFailed)
            {
                error = "Could not write the video: " + describe (writer.error);
                break;
            }

            const auto videoPart = (float) frame / (float) totalFrames;
            const auto audioPart = totalSamples > 0 ? (float) samplePosition / (float) totalSamples : 1.0f;
            progress = 0.9f * videoPart + 0.1f * audioPart;

            if (! fed)
                juce::Thread::sleep (2);
        }

        if (cancelled || error.isNotEmpty())
        {
            [writer cancelWriting];
            job.destination.deleteFile();
        }
        else
        {
            auto finished = std::make_shared<juce::WaitableEvent>();
            [writer finishWritingWithCompletionHandler: ^{ finished->signal(); }];
            finished->wait();

            if (writer.status != AVAssetWriterStatusCompleted)
            {
                error = "Could not finish the video: " + describe (writer.error);
                job.destination.deleteFile();
            }

            progress = 1.0f;
        }
    }

    if (audioFormat != nullptr)
        CFRelease (audioFormat);

    [writer release];
    return error;
}

} // namespace carve::app

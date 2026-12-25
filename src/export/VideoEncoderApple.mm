#include "VideoEncoder.h"


#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include "VideoEncoderCommon.h"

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

    // One frame into a pixel buffer. The buffer is asked to be BGRA, which
    // is what the canvas is in memory, so this is a row-by-row copy.
    bool copyFrame (CVPixelBufferRef buffer, const juce::Image& canvas)
    {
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

std::optional<VideoFormat> getVideoFormat()
{
    return VideoFormat { "MP4 video (H.264 / AAC)", ".mp4" };
}

juce::String getVideoUnavailableReason()
{
    return {};
}

juce::String encodeVideo (const VideoEncodeJob& job, std::atomic<float>& progress, std::function<bool()> shouldStop)
{
    video::MixdownReader mixdown (job.audioFile, video::silenceAfter (job));

    if (! mixdown.isOpen())
        return "Could not read the rendered audio";

    const auto sampleRate = mixdown.getSampleRate();
    const int channels = mixdown.getNumChannels();
    const auto totalSamples = mixdown.getTotalSamples();

    constexpr int fps = video::fps;
    const auto totalFrames = video::totalFramesFor (job);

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

        // H.264 at 720p30, across or upright, and a generous bitrate:
        // hand-drawn flat colour compresses well, and a shaking picture
        // needs the headroom.
        NSDictionary* videoSettings = @{
            AVVideoCodecKey: AVVideoCodecTypeH264,
            AVVideoWidthKey: @(job.size.width),
            AVVideoHeightKey: @(job.size.height),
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
            (id) kCVPixelBufferWidthKey: @(job.size.width),
            (id) kCVPixelBufferHeightKey: @(job.size.height),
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

        video::FrameRenderer frames (job);
        std::vector<float> interleaved;

        int frame = 0;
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
                const auto audioSeconds = (double) mixdown.getPosition() / sampleRate;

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

                    const bool drawn = copyFrame (buffer, frames.render (frame));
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
                    const auto samplePosition = mixdown.getPosition();
                    const auto count = mixdown.read (interleaved, 4096);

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

                    if (mixdown.isFinished())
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

            progress = video::progressFor (frame, totalFrames, mixdown.getPosition(), totalSamples);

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

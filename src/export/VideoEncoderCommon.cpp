#include "VideoEncoderCommon.h"

#include <cmath>

#include "visual/MediaCache.h"

namespace carve::app::video
{

int totalFramesFor (const VideoEncodeJob& job)
{
    return juce::jmax (1, (int) std::ceil (job.lengthSeconds * fps));
}

std::int64_t frameTime (int frame, std::int64_t unitsPerSecond)
{
    return (std::int64_t) frame * unitsPerSecond / fps;
}

float progressFor (int frame, int totalFrames, std::int64_t sample, std::int64_t totalSamples)
{
    const auto videoPart = (float) frame / (float) juce::jmax (1, totalFrames);
    const auto audioPart = totalSamples > 0 ? (float) sample / (float) totalSamples : 1.0f;
    return juce::jlimit (0.0f, 1.0f, 0.9f * videoPart + 0.1f * audioPart);
}

FrameRenderer::FrameRenderer (const VideoEncodeJob& j)
    : job (j),
      canvas (juce::Image::ARGB, job.size.width, job.size.height, true, juce::SoftwareImageType())
{
}

const juce::Image& FrameRenderer::render (int frameIndex)
{
    const auto seconds = job.startSeconds + (double) frameIndex / fps;
    juce::Graphics g (canvas);
    const auto area = canvas.getBounds().toFloat();

    if (job.paint != nullptr)
        job.paint (g, area, seconds);
    else
    {
        const auto spectrum = job.scene.showsSpectrumAt (seconds) ? spectrumOf (seconds) : visual::SpectrumLevels {};
        visual::renderFrame (g, area, job.scene, seconds, visual::getSharedMediaCache(), &spectrum);
    }

    return canvas;
}

visual::SpectrumLevels FrameRenderer::spectrumOf (double seconds)
{
    if (! soundLookedFor)
    {
        soundLookedFor = true;
        formats.registerBasicFormats();
        sound.reset (formats.createReaderFor (job.audioFile));
    }

    if (sound == nullptr)
        return {};

    // The last window centred on the frame, so a hit shows as it is heard.
    // Outside the file reads as silence.
    constexpr auto count = visual::spectrumSamplesNeeded;
    const auto end = (juce::int64) ((seconds - job.startSeconds) * sound->sampleRate) + visual::spectrumWindow / 2;
    juce::AudioBuffer<float> samples (2, count);
    samples.clear();
    sound->read (&samples, 0, count, end - count, true, true);

    if (sound->numChannels > 1)
    {
        samples.applyGain (0.5f);
        samples.addFrom (0, 0, samples, 1, 0, count);
    }

    return visual::spectrumAt (samples.getReadPointer (0), count, sound->sampleRate);
}

MixdownReader::MixdownReader (const juce::File& file)
{
    formats.registerBasicFormats();
    reader.reset (formats.createReaderFor (file));

    if (reader != nullptr)
    {
        channels = juce::jlimit (1, 2, (int) reader->numChannels);
        block.setSize (channels, 4096);
    }
}

double MixdownReader::getSampleRate() const
{
    return reader != nullptr ? reader->sampleRate : 0.0;
}

std::int64_t MixdownReader::getTotalSamples() const
{
    return reader != nullptr ? (std::int64_t) reader->lengthInSamples : 0;
}

int MixdownReader::readBlock (int maxFrames)
{
    if (reader == nullptr)
        return 0;

    const auto count = (int) juce::jmin ((std::int64_t) juce::jmin (maxFrames, block.getNumSamples()),
                                         getTotalSamples() - position);

    if (count <= 0)
        return 0;

    reader->read (&block, 0, count, position, true, channels > 1);
    position += count;
    return count;
}

int MixdownReader::read (std::vector<float>& out, int maxFrames)
{
    const auto count = readBlock (maxFrames);
    out.resize ((size_t) count * (size_t) channels);

    for (int i = 0; i < count; ++i)
        for (int c = 0; c < channels; ++c)
            out[(size_t) (i * channels + c)] = block.getSample (c, i);

    return count;
}

int MixdownReader::read (std::vector<std::int16_t>& out, int maxFrames)
{
    const auto count = readBlock (maxFrames);
    out.resize ((size_t) count * (size_t) channels);

    for (int i = 0; i < count; ++i)
        for (int c = 0; c < channels; ++c)
            out[(size_t) (i * channels + c)]
                = (std::int16_t) juce::roundToInt (juce::jlimit (-1.0f, 1.0f, block.getSample (c, i)) * 32767.0f);

    return count;
}

} // namespace carve::app::video

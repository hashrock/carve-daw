#include "Spectrum.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <juce_dsp/juce_dsp.h>

namespace carve::visual
{

namespace
{
    constexpr int fftOrder = 12;
    static_assert ((1 << fftOrder) == spectrumWindow);

    constexpr double framesPerSecond = 30.0;
    constexpr float fallPerFrame = 0.14f;

    // What fills the height: a finished mix, whose highs are far quieter than
    // its lows, lifted by the tilt until it stands about level.
    constexpr float floorDb = -58.0f, ceilingDb = -14.0f, tiltDbPerOctave = 3.5f;

    struct Analyser
    {
        juce::dsp::FFT fft { fftOrder };
        std::array<float, spectrumWindow> window {};
        std::vector<float> data = std::vector<float> ((size_t) spectrumWindow * 2);

        Analyser()
        {
            for (int i = 0; i < spectrumWindow; ++i)
                window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / spectrumWindow));
        }

        SpectrumLevels analyse (const float* samples, double sampleRate)
        {
            std::fill (data.begin(), data.end(), 0.0f);

            for (int i = 0; i < spectrumWindow; ++i)
                data[(size_t) i] = samples[i] * window[(size_t) i];

            fft.performFrequencyOnlyForwardTransform (data.data());

            // A full-scale sine reads 0 dB (the window halves it).
            const auto norm = 4.0f / (float) spectrumWindow;
            const auto lastBin = spectrumWindow / 2 - 1;
            const auto magnitudeAt = [&] (double bin)
            {
                const auto b = juce::jlimit (0, lastBin - 1, (int) bin);
                const auto t = juce::jlimit (0.0f, 1.0f, (float) (bin - b));
                return (data[(size_t) b] * (1.0f - t) + data[(size_t) b + 1] * t) * norm;
            };

            SpectrumLevels levels {};
            const auto octaves = std::log2 (spectrumHighHz / spectrumLowHz);

            for (int band = 0; band < spectrumBands; ++band)
            {
                const auto lowHz = spectrumLowHz * std::exp2 (octaves * band / spectrumBands);
                const auto highHz = spectrumLowHz * std::exp2 (octaves * (band + 1) / spectrumBands);
                const auto lowBin = lowHz * spectrumWindow / sampleRate, highBin = highHz * spectrumWindow / sampleRate;

                if (lowBin >= lastBin)
                    break;

                // The loudest thing in the band; between two bins, down low
                // where a band is narrower than one.
                auto magnitude = magnitudeAt ((lowBin + highBin) * 0.5);

                for (auto b = (int) std::ceil (lowBin); b < highBin && b <= lastBin; ++b)
                    magnitude = juce::jmax (magnitude, data[(size_t) b] * norm);

                const auto db = juce::Decibels::gainToDecibels (magnitude, -120.0f)
                                    + tiltDbPerOctave * (float) std::log2 (std::sqrt (lowHz * highHz) / 1000.0);
                levels[(size_t) band] = juce::jlimit (0.0f, 1.0f, (db - floorDb) / (ceilingDb - floorDb));
            }

            return levels;
        }
    };
}

SpectrumLevels spectrumAt (const float* mono, int count, double sampleRate)
{
    SpectrumLevels levels {};

    if (mono == nullptr || sampleRate <= 0.0)
        return levels;

    // One a thread: an export draws on its own while the window draws on.
    thread_local Analyser analyser;
    const auto hop = juce::roundToInt (sampleRate / framesPerSecond);

    // Up at once, down a little a frame: each band is the highest it has been
    // of late, less how far it has fallen since.
    for (int back = 0; back * fallPerFrame < 1.0f; ++back)
    {
        const auto start = count - spectrumWindow - back * hop;

        if (start < 0)
            break;

        const auto then = analyser.analyse (mono + start, sampleRate);

        for (size_t band = 0; band < levels.size(); ++band)
            levels[band] = juce::jmax (levels[band], then[band] - (float) back * fallPerFrame);
    }

    return levels;
}

} // namespace carve::visual

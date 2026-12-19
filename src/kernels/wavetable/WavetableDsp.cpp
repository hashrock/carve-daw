#include "WavetableDsp.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>

#include <juce_dsp/juce_dsp.h>

namespace carve::kernels::wt
{

namespace
{
    constexpr double twoPi = juce::MathConstants<double>::twoPi;
    constexpr int fftOrder = 11;   // frameSize
    static_assert ((1 << fftOrder) == frameSize);

    // The band-limited copies keep up to this many harmonics at level 0.
    constexpr int topHarmonics = 512;
} // namespace

//==============================================================================
std::shared_ptr<const Table> Table::build (const juce::String& name, const std::vector<float>& frames)
{
    auto table = std::make_shared<Table>();
    table->name = name;

    const int n = juce::jlimit (1, maxFrames, (int) (frames.size() / (size_t) frameSize));
    table->numFrames = n;
    auto& raw = table->ownedRaw;
    raw.assign ((size_t) n * frameSize, 0.0f);
    std::copy_n (frames.begin(), std::min (frames.size(), raw.size()), raw.begin());

    // DC off each frame, then one gain for the whole table.
    float peak = 0.0f;

    for (int f = 0; f < n; ++f)
    {
        auto* x = raw.data() + (size_t) f * frameSize;
        double sum = 0.0;

        for (int i = 0; i < frameSize; ++i)
            sum += x[i];

        const auto dc = (float) (sum / frameSize);

        for (int i = 0; i < frameSize; ++i)
        {
            x[i] -= dc;
            peak = std::max (peak, std::abs (x[i]));
        }
    }

    if (peak > 1.0e-9f)
        for (auto& x : raw)
            x /= peak;

    table->raw = raw;

    table->mips.assign ((size_t) n * numLevels * stride, 0.0f);

    juce::dsp::FFT fft (fftOrder);
    std::vector<float> spectrum (2 * frameSize), work (2 * frameSize);

    for (int f = 0; f < n; ++f)
    {
        std::fill (spectrum.begin(), spectrum.end(), 0.0f);
        std::copy_n (raw.data() + (size_t) f * frameSize, frameSize, spectrum.begin());
        fft.performRealOnlyForwardTransform (spectrum.data(), true);
        spectrum[0] = spectrum[1] = 0.0f;

        for (int level = 0; level < numLevels; ++level)
        {
            const int keep = topHarmonics >> level;
            std::copy (spectrum.begin(), spectrum.end(), work.begin());
            std::fill (work.begin() + 2 * (keep + 1), work.end(), 0.0f);
            fft.performRealOnlyInverseTransform (work.data());

            auto* dest = table->mips.data() + ((size_t) f * numLevels + (size_t) level) * stride;
            dest[0] = work[frameSize - 1];
            std::copy_n (work.begin(), frameSize, dest + 1);
            dest[frameSize + 1] = work[0];
            dest[frameSize + 2] = work[1];
            dest[frameSize + 3] = work[2];
        }
    }

    return table;
}

int levelForIncrement (double increment, double sampleRate) noexcept
{
    const double hz = std::abs (increment) * sampleRate;

    if (hz <= 0.0)
        return 0;

    // Harmonics past Nyquist fold back down; let them only as far as they
    // land above 18 kHz.
    const double limit = std::max (0.5 * sampleRate, sampleRate - 18000.0);
    const double allowed = limit / hz;

    int level = 0;
    double harmonics = topHarmonics;

    while (level < numLevels - 1 && harmonics > allowed)
    {
        harmonics *= 0.5;
        ++level;
    }

    return level;
}

//==============================================================================
// The factory tables.
namespace
{
    using Frames = std::vector<float>;

    float morphOf (int frame, int numFrames)  { return numFrames > 1 ? (float) frame / (float) (numFrames - 1) : 0.0f; }

    // Harmonic amplitudes, as sines. amp (h, m) for h = 1..512, m 0..1 along the table.
    Frames additive (int numFrames, const std::function<float (int, float)>& amp)
    {
        juce::dsp::FFT fft (fftOrder);
        std::vector<float> spectrum (2 * frameSize);
        Frames out ((size_t) numFrames * frameSize);

        for (int f = 0; f < numFrames; ++f)
        {
            const float m = morphOf (f, numFrames);
            std::fill (spectrum.begin(), spectrum.end(), 0.0f);

            for (int h = 1; h <= topHarmonics; ++h)
                spectrum[(size_t) (2 * h + 1)] = -amp (h, m) * (float) frameSize * 0.5f;

            fft.performRealOnlyInverseTransform (spectrum.data());
            std::copy_n (spectrum.begin(), frameSize, out.begin() + (ptrdiff_t) f * frameSize);
        }

        return out;
    }

    // A waveform drawn in time, fn (phase, m), sampled finely and cut to the
    // harmonics a table keeps, so hard edges come out band-limited.
    Frames shaped (int numFrames, const std::function<float (double, float)>& fn)
    {
        constexpr int bigOrder = 13, bigSize = 1 << bigOrder;
        juce::dsp::FFT big (bigOrder), small (fftOrder);
        std::vector<float> buffer (2 * bigSize), spectrum (2 * frameSize);
        Frames out ((size_t) numFrames * frameSize);
        const float scale = (float) frameSize / (float) bigSize;

        for (int f = 0; f < numFrames; ++f)
        {
            const float m = morphOf (f, numFrames);
            std::fill (buffer.begin(), buffer.end(), 0.0f);

            for (int i = 0; i < bigSize; ++i)
                buffer[(size_t) i] = fn ((double) i / bigSize, m);

            big.performRealOnlyForwardTransform (buffer.data(), true);
            std::fill (spectrum.begin(), spectrum.end(), 0.0f);

            for (int h = 1; h <= topHarmonics; ++h)
            {
                spectrum[(size_t) (2 * h)] = buffer[(size_t) (2 * h)] * scale;
                spectrum[(size_t) (2 * h + 1)] = buffer[(size_t) (2 * h + 1)] * scale;
            }

            small.performRealOnlyInverseTransform (spectrum.data());
            std::copy_n (spectrum.begin(), frameSize, out.begin() + (ptrdiff_t) f * frameSize);
        }

        return out;
    }

    // Shapes, phase 0..1.
    double sine (double p)      { return std::sin (twoPi * p); }
    double saw (double p)       { return 2.0 * (p - std::floor (p)) - 1.0; }
    double square (double p)    { return (p - std::floor (p)) < 0.5 ? 1.0 : -1.0; }
    double triangle (double p)  { p -= std::floor (p); return p < 0.25 ? 4.0 * p : p < 0.75 ? 2.0 - 4.0 * p : 4.0 * p - 4.0; }
    double frac (double p)      { return p - std::floor (p); }
    double fold (double x)      { const double t = frac ((x + 1.0) * 0.25); return 1.0 - 4.0 * std::abs (t - 0.5); }
    float fadeIn (float x)      { return juce::jlimit (0.0f, 1.0f, x); }

    float gaussian (float x, float width)  { return std::exp (-(x * x) / (2.0f * width * width)); }

    // A spectral envelope of formant peaks over harmonics of `base` Hz.
    struct Formant { float hz, gain; };

    float formants (int h, float base, std::initializer_list<Formant> peaks, float width = 0.18f)
    {
        const float hz = base * (float) h;
        float sum = 0.0f;

        for (const auto& f : peaks)
            sum += f.gain * gaussian (std::log2 (hz / f.hz), width);

        return sum;
    }

    // Vowels as their first three formants.
    struct Vowel { float f1, f2, f3; };
    constexpr Vowel vowelA { 730, 1090, 2440 }, vowelE { 530, 1840, 2480 }, vowelI { 270, 2290, 3010 },
                    vowelO { 570, 840, 2410 }, vowelU { 300, 870, 2240 };

    Vowel mixVowels (const Vowel& a, const Vowel& b, float t)
    {
        auto lerpLog = [t] (float x, float y) { return std::exp2 (std::log2 (x) + (std::log2 (y) - std::log2 (x)) * t); };
        return { lerpLog (a.f1, b.f1), lerpLog (a.f2, b.f2), lerpLog (a.f3, b.f3) };
    }

    Vowel vowelPath (std::initializer_list<Vowel> path, float m)
    {
        const auto count = (int) path.size();
        const float x = m * (float) (count - 1);
        const int i = juce::jlimit (0, count - 2, (int) x);
        return mixVowels (*(path.begin() + i), *(path.begin() + i + 1), x - (float) i);
    }

    float vowelAmp (int h, float base, const Vowel& v, float tilt = 0.6f)
    {
        return std::pow ((float) h, -tilt) * (0.05f + formants (h, base, { { v.f1, 1.0f }, { v.f2, 0.6f }, { v.f3, 0.3f } }));
    }

    // A seeded random number in 0..1 for (seed, index).
    float hashed (int seed, int index)
    {
        auto x = ((std::uint32_t) seed * 0x9E3779B1u) ^ ((std::uint32_t) index * 0x85EBCA77u);
        x ^= x >> 15; x *= 0x2C1B3C6Du; x ^= x >> 12; x *= 0x297A2D39u; x ^= x >> 15;
        return (float) (x & 0xffffff) / (float) 0xffffff;
    }

    // Moves between `count` random spectra, smoothly.
    float randomSpectrum (int seed, int h, float m, int count, float tilt, float density)
    {
        const float x = m * (float) (count - 1);
        const int i = juce::jlimit (0, count - 2, (int) x);
        const float t = x - (float) i;

        auto at = [&] (int which)
        {
            const float r = hashed (seed + which * 7919, h);
            return r < density ? hashed (seed + which * 104729, h * 3 + 1) : 0.0f;
        };

        return std::pow ((float) h, -tilt) * (at (i) * (1.0f - t) + at (i + 1) * t);
    }

    struct Recipe
    {
        const char* name;
        const char* category;
        std::function<Frames()> make;
    };

    constexpr int defaultFrames = 32;

    const std::vector<Recipe>& recipes()
    {
        static const std::vector<Recipe> list
        {
            //================================================================== Basic
            { "Basic Shapes", "Basic", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double x = m * 3.0;
                const int s = juce::jlimit (0, 2, (int) x);
                const double t = x - s;
                const double shapes[] { sine (p), triangle (p), saw (p + 0.5), square (p) };
                return (float) (shapes[s] * (1.0 - t) + shapes[s + 1] * t); }); } },
            { "Sine to Saw", "Basic", [] { return additive (defaultFrames, [] (int h, float m) {
                return h == 1 ? 1.0f : fadeIn (m * 10.0f - std::log2 ((float) h)) / (float) h; }); } },
            { "Saw to Square", "Basic", [] { return additive (defaultFrames, [] (int h, float m) {
                return (h % 2 == 0 ? 1.0f - m : 1.0f) / (float) h; }); } },
            { "Pulse Width", "Basic", [] { return shaped (defaultFrames, [] (double p, float m) {
                return p < 0.5 - 0.47 * m ? 1.0f : -1.0f; }); } },
            { "Triangle to Saw", "Basic", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double s = 0.5 + 0.495 * m;
                return (float) (p < s ? 2.0 * p / s - 1.0 : 1.0 - 2.0 * (p - s) / (1.0 - s)); }); } },
            { "Sine Octaves", "Basic", [] { return additive (defaultFrames, [] (int h, float m) {
                const int octave = (int) std::round (std::log2 ((float) h));
                if ((1 << octave) != h || octave > 5) return 0.0f;
                return octave == 0 ? 1.0f : fadeIn (m * 6.0f - (float) octave + 1.0f) * std::pow (0.7f, (float) octave); }); } },
            { "Odd Harmonics", "Basic", [] { return additive (defaultFrames, [] (int h, float m) {
                return h % 2 == 0 ? 0.0f : (h == 1 ? 1.0f : fadeIn (m * 10.0f - std::log2 ((float) h) + 1.0f) / (float) h); }); } },
            { "Even Harmonics", "Basic", [] { return additive (defaultFrames, [] (int h, float m) {
                return h == 1 ? 1.0f : h % 2 != 0 ? 0.0f : fadeIn (m * 10.0f - std::log2 ((float) h) + 1.0f) / (float) h; }); } },

            //================================================================== Analog
            { "Organ Drawbars", "Analog", [] { return additive (defaultFrames, [] (int h, float m) {
                const int bars[] { 1, 2, 3, 4, 6, 8, 10, 12, 16 };
                for (int i = 0; i < 9; ++i)
                    if (bars[i] == h)
                        return i == 0 ? 1.0f : 0.8f * fadeIn (m * 9.0f - (float) i + 1.0f);
                return 0.0f; }); } },
            { "Spectral Tilt", "Analog", [] { return additive (defaultFrames, [] (int h, float m) {
                return std::pow ((float) h, -(2.4f - 1.8f * m)); }); } },
            { "Resonant Low Pass", "Analog", [] { return additive (defaultFrames, [] (int h, float m) {
                const float c = std::exp2 (m * 7.5f) + 1.0f, r = (float) h / c;
                return (1.0f / (1.0f + r * r * r * r) + 2.5f * gaussian (std::log2 (r), 0.12f)) / (float) h; }); } },
            { "Resonant High Pass", "Analog", [] { return additive (defaultFrames, [] (int h, float m) {
                const float c = std::exp2 (m * 7.0f) + 1.0f, r = (float) h / c;
                return (r * r * r * r / (1.0f + r * r * r * r) + 2.5f * gaussian (std::log2 (r), 0.12f)) / (float) h; }); } },
            { "Resonant Square", "Analog", [] { return additive (defaultFrames, [] (int h, float m) {
                if (h % 2 == 0) return 0.0f;
                const float c = std::exp2 (m * 7.5f) + 1.0f, r = (float) h / c;
                return (1.0f / (1.0f + r * r * r * r) + 3.0f * gaussian (std::log2 (r), 0.1f)) / (float) h; }); } },
            { "Comb Sweep", "Analog", [] { return additive (defaultFrames, [] (int h, float m) {
                const float d = 0.02f + 0.3f * m;
                return (0.5f + 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) h * d)) / (float) h; }); } },

            //================================================================== FM & Sync
            { "Sync Saw", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) saw (frac (p * (1.0 + 7.0 * m)) + 0.5); }); } },
            { "Sync Square", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) square (frac (p * (1.0 + 7.0 * m))); }); } },
            { "Sync Window", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) (sine (frac (p * (1.0 + 11.0 * m))) * std::sin (juce::MathConstants<double>::pi * p)); }); } },
            { "FM 1:1", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) std::sin (twoPi * p + 6.0 * m * std::sin (twoPi * p)); }); } },
            { "FM 2:1", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) std::sin (twoPi * p + 5.0 * m * std::sin (2.0 * twoPi * p)); }); } },
            { "FM 1:2", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) std::sin (2.0 * twoPi * p + 5.0 * m * std::sin (twoPi * p)); }); } },
            { "FM 3:2", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) std::sin (2.0 * twoPi * p + 4.0 * m * std::sin (3.0 * twoPi * p)); }); } },
            { "FM 7:1", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) std::sin (twoPi * p + 2.5 * m * std::sin (7.0 * twoPi * p)); }); } },
            { "FM Growl", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) std::sin (twoPi * p + 4.0 * m * std::sin (twoPi * p + 1.5 * m * std::sin (3.0 * twoPi * p))); }); } },
            { "Feedback FM", "FM & Sync", [] { return shaped (defaultFrames, [] (double p, float m) {
                // A sine fed back into its own phase: towards a saw.
                double y = 0.0, beta = 1.6 * m;
                for (int i = 0; i < 6; ++i)
                    y = std::sin (twoPi * p + beta * y);
                return (float) y; }); } },

            //================================================================== Drive
            { "Fold Sine", "Drive", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) fold (sine (p) * (1.0 + 7.0 * m)); }); } },
            { "Fold Triangle", "Drive", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) fold (triangle (p) * (1.0 + 7.0 * m)); }); } },
            { "Tanh Drive", "Drive", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double g = 1.0 + 19.0 * m;
                return (float) (std::tanh (g * sine (p)) / std::tanh (g)); }); } },
            { "Chebyshev", "Drive", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double x = m * 7.0;
                const int n = juce::jlimit (1, 7, (int) x + 1);
                const double t = x - (n - 1);
                const double c = std::cos (twoPi * p);
                return (float) (std::cos (n * std::acos (c)) * (1.0 - t) + std::cos ((n + 1) * std::acos (c)) * t); }); } },
            { "Bitcrush", "Drive", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double steps = std::exp2 (6.0 - 5.0 * m);
                return (float) (std::round (sine (p) * steps) / steps); }); } },
            { "Downsample", "Drive", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double steps = std::round (std::exp2 (7.0 - 5.0 * m));
                return (float) sine (std::floor (p * steps) / steps); }); } },
            { "Rectify", "Drive", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double s = sine (p);
                return (float) (s >= 0.0 ? s : s * (1.0 - 2.0 * m)); }); } },
            { "Dirty Square", "Drive", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) std::tanh (3.0 * (square (p) * 0.7 + 0.45 * m * sine (13.0 * p) + 0.3 * m * saw (5.0 * p))); }); } },

            //================================================================== Phase
            { "CZ Saw", "Phase", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double d = 0.5 - 0.49 * m;
                const double q = p < d ? 0.5 * p / d : 0.5 + 0.5 * (p - d) / (1.0 - d);
                return (float) -std::cos (twoPi * q); }); } },
            { "CZ Pulse", "Phase", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double d = 0.5 - 0.45 * m;
                const double q = p < d ? 0.0 : p < 0.5 ? 0.5 * (p - d) / (0.5 - d)
                               : p < 0.5 + d ? 0.5 : 0.5 + 0.5 * (p - 0.5 - d) / (0.5 - d);
                return (float) -std::cos (twoPi * q); }); } },
            { "CZ Resonance", "Phase", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) ((1.0 - p) * std::cos (twoPi * p * (1.0 + 15.0 * m)) - (1.0 - p) * 0.0); }); } },
            { "Phase Bend", "Phase", [] { return shaped (defaultFrames, [] (double p, float m) {
                return (float) sine (std::pow (p, 1.0 + 3.0 * m)); }); } },
            { "Mirror", "Phase", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double q = p < 0.5 ? 2.0 * p : 2.0 - 2.0 * p;
                return (float) sine (q * (0.5 + 2.5 * m)); }); } },
            { "Squeeze", "Phase", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double w = 0.5 - 0.45 * m;
                return (float) sine (p < w ? 0.5 * p / w : 0.5 + 0.5 * (p - w) / (1.0 - w)); }); } },

            //================================================================== Vocal
            { "Vowels", "Vocal", [] { return additive (defaultFrames, [] (int h, float m) {
                return vowelAmp (h, 110.0f, vowelPath ({ vowelA, vowelE, vowelI, vowelO, vowelU }, m)); }); } },
            { "Formant Sweep", "Vocal", [] { return additive (defaultFrames, [] (int h, float m) {
                return std::pow ((float) h, -0.5f) * (0.04f + formants (h, 110.0f, { { 200.0f * std::exp2 (m * 4.3f), 1.0f } }, 0.15f)); }); } },
            { "Talk Bass", "Vocal", [] { return additive (defaultFrames, [] (int h, float m) {
                return vowelAmp (h, 55.0f, vowelPath ({ vowelO, vowelA, vowelE }, m), 0.4f); }); } },
            { "Growl", "Vocal", [] { return additive (defaultFrames, [] (int h, float m) {
                return vowelAmp (h, 65.0f, vowelPath ({ vowelU, vowelO, vowelA }, m), 0.25f) * (1.0f + 0.5f * hashed (3, h)); }); } },
            { "Choir", "Vocal", [] { return additive (defaultFrames, [] (int h, float m) {
                return vowelAmp (h, 220.0f, vowelPath ({ vowelO, vowelA }, m), 0.8f); }); } },
            { "Yoy", "Vocal", [] { return additive (defaultFrames, [] (int h, float m) {
                return vowelAmp (h, 80.0f, vowelPath ({ vowelU, vowelI, vowelU }, m), 0.35f); }); } },
            { "Vocoder", "Vocal", [] { return additive (defaultFrames, [] (int h, float m) {
                const int step = juce::jlimit (0, 7, (int) (m * 8.0f));
                const float f1 = 250.0f + 600.0f * hashed (11, step), f2 = 900.0f + 1800.0f * hashed (12, step);
                return std::pow ((float) h, -0.3f) * (0.03f + formants (h, 110.0f, { { f1, 1.0f }, { f2, 0.7f } }, 0.12f)); }); } },
            { "Throat", "Vocal", [] { return additive (defaultFrames, [] (int h, float m) {
                return std::pow ((float) h, -0.6f) * (0.05f + formants (h, 60.0f, { { 180.0f + 300.0f * m, 1.0f }, { 600.0f + 500.0f * m, 0.7f } }, 0.2f)); }); } },

            //================================================================== Digital
            { "Spectra A", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                return randomSpectrum (101, h, m, 5, 1.0f, 0.8f); }); } },
            { "Spectra B", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                return randomSpectrum (202, h, m, 4, 0.6f, 0.25f); }); } },
            { "Harmonic Sweep", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                const float x = 1.0f + m * 31.0f;
                return std::max (0.0f, 1.0f - std::abs ((float) h - x)) + (h == 1 ? 0.3f : 0.0f); }); } },
            { "Partial Climb", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                return h <= 1 + (int) (m * 63.0f) ? 1.0f / std::sqrt ((float) h) : 0.0f; }); } },
            { "Bell", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                const struct { int h; float a; } partials[] { { 1, 1.0f }, { 3, 0.6f }, { 5, 0.45f }, { 7, 0.3f }, { 9, 0.35f }, { 12, 0.2f }, { 15, 0.18f }, { 19, 0.12f }, { 24, 0.1f } };
                for (const auto& p : partials)
                    if (p.h == h) return p.a * (h == 1 ? 1.0f : std::pow (m * 0.9f + 0.1f, std::log2 ((float) h) * 0.5f));
                return 0.0f; }); } },
            { "Glass", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                return (h == 1 ? 1.0f : (h % 4 == 1 ? 0.6f * fadeIn (m * 6.0f - std::log2 ((float) h) + 2.0f) / std::sqrt ((float) h) : 0.0f)); }); } },
            { "Hollow", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                const int skip = 3 + (int) (m * 3.0f);
                return h % skip == 0 ? 0.0f : 1.0f / (float) h; }); } },
            { "Digital Harsh", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                const float centre = 10.0f + 60.0f * m;
                return (h == 1 ? 0.8f : 0.0f) + gaussian (std::log2 ((float) h / centre), 0.25f) * (0.4f + 0.6f * hashed (9, h)); }); } },
            { "Hiss", "Digital", [] { return additive (defaultFrames, [] (int h, float m) {
                return (h == 1 ? 0.5f : 0.0f) + randomSpectrum (303, h, m, 8, 0.3f + 0.7f * (1.0f - m), 1.0f); }); } },
            { "Ring Mod", "Digital", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double x = 2.0 + 14.0 * m;
                const int r = (int) x;
                const double t = x - r;
                return (float) (sine (p) * (sine (r * p) * (1.0 - t) + sine ((r + 1) * p) * t)); }); } },

            //================================================================== Instrument
            { "Pluck Decay", "Instrument", [] { return additive (defaultFrames, [] (int h, float m) {
                return std::exp (-m * (float) (h - 1) * 0.35f) / (float) h; }); } },
            { "Brass", "Instrument", [] { return additive (defaultFrames, [] (int h, float m) {
                return std::exp (-(float) h / (1.0f + 30.0f * m)) / std::sqrt ((float) h); }); } },
            { "Strings", "Instrument", [] { return additive (defaultFrames, [] (int h, float m) {
                return (1.0f / (float) h) * (0.6f + formants (h, 220.0f, { { 450.0f, 0.5f }, { 1100.0f + 1500.0f * m, 0.6f }, { 3200.0f, 0.4f } }, 0.3f)); }); } },
            { "Flute", "Instrument", [] { return additive (defaultFrames, [] (int h, float m) {
                const float base[] { 1.0f, 0.12f, 0.08f, 0.03f };
                return h <= 4 ? base[h - 1] : 0.02f * m * hashed (17, h) / std::sqrt ((float) h); }); } },
            { "Clarinet", "Instrument", [] { return additive (defaultFrames, [] (int h, float m) {
                const float odd = h % 2 == 1 ? 1.0f : 0.08f;
                return odd * std::pow ((float) h, -(1.6f - 0.9f * m)) * (1.0f + formants (h, 147.0f, { { 1500.0f, 0.8f } })); }); } },
            { "Electric Piano", "Instrument", [] { return additive (defaultFrames, [] (int h, float m) {
                return h == 1 ? 1.0f : h == 2 ? 0.25f * (1.0f - m) : h == 3 ? 0.08f
                     : (h >= 7 && h <= 9) ? 0.35f * (1.0f - m) * (h == 8 ? 1.0f : 0.4f) : 0.0f; }); } },
            { "Clav", "Instrument", [] { return additive (defaultFrames, [] (int h, float m) {
                const float w = 0.08f + 0.25f * m;
                return std::sin (juce::MathConstants<float>::pi * (float) h * w) / (float) h * std::exp (-(float) h / 60.0f); }); } },
            { "Stepped", "Instrument", [] { return shaped (defaultFrames, [] (double p, float m) {
                const double steps = 2.0 + std::round (m * 14.0);
                return (float) (2.0 * std::floor (p * steps) / (steps - 1.0) - 1.0); }); } },
        };

        return list;
    }
} // namespace

int getNumFactoryTables()                       { return (int) recipes().size(); }
juce::String getFactoryTableName (int index)    { return juce::isPositiveAndBelow (index, getNumFactoryTables()) ? recipes()[(size_t) index].name : ""; }
juce::String getFactoryTableCategory (int index){ return juce::isPositiveAndBelow (index, getNumFactoryTables()) ? recipes()[(size_t) index].category : ""; }

std::shared_ptr<const Table> Table::view (const juce::String& name, int numFrames, const float* frames,
                                          std::shared_ptr<const void> owner)
{
    auto table = std::make_shared<Table>();
    table->name = name;
    table->numFrames = frames != nullptr ? juce::jlimit (0, maxFrames, numFrames) : 0;
    table->raw = { frames, (size_t) table->numFrames * frameSize };
    table->owner = std::move (owner);
    return table;
}

std::shared_ptr<const Table> getFactoryTable (int index)
{
    if (! juce::isPositiveAndBelow (index, getNumFactoryTables()))
        return {};

    // Shared while anyone holds it, then let go: 64 tables of 32 frames are
    // 2.6 MB each once laddered, and nobody plays them all at once.
    static std::mutex mutex;
    static std::map<int, std::weak_ptr<const Table>> cache;

    const std::lock_guard<std::mutex> lock (mutex);

    if (auto existing = cache[index].lock())
        return existing;

    const auto& recipe = recipes()[(size_t) index];
    auto table = Table::build (recipe.name, recipe.make());
    cache[index] = table;
    return table;
}

std::shared_ptr<const Table> getBasicShapes()
{
    static const std::shared_ptr<const Table> table = []
    {
        Frames frames ((size_t) 4 * frameSize);
        const auto shapes = shaped (4, [] (double p, float m)
        {
            const int which = juce::roundToInt (m * 3.0f);
            return (float) (which == 0 ? sine (p) : which == 1 ? triangle (p) : which == 2 ? saw (p + 0.5) : square (p) * 0.8);
        });

        return Table::build ("Basic", shapes);
    }();

    return table;
}

//==============================================================================
namespace
{
    // One periodic cycle of any length to frameSize samples, through its
    // harmonics, so nothing aliases on the way.
    void resampleCycle (const float* x, int length, float* out)
    {
        const int harmonics = std::min (topHarmonics, length / 2 - 1);
        std::vector<float> spectrum (2 * frameSize, 0.0f);

        for (int h = 1; h <= harmonics; ++h)
        {
            double re = 0.0, im = 0.0;
            const double w = twoPi * h / length;

            for (int i = 0; i < length; ++i)
            {
                re += x[i] * std::cos (w * i);
                im -= x[i] * std::sin (w * i);
            }

            const double scale = (double) frameSize / length;
            spectrum[(size_t) (2 * h)] = (float) (re * scale);
            spectrum[(size_t) (2 * h + 1)] = (float) (im * scale);
        }

        juce::dsp::FFT fft (fftOrder);
        fft.performRealOnlyInverseTransform (spectrum.data());
        std::copy_n (spectrum.begin(), frameSize, out);
    }
} // namespace

std::vector<float> framesFromAudio (const float* samples, int length)
{
    std::vector<float> frames;

    if (samples == nullptr || length < 8)
        return frames;

    // How far apart the cycles are: the smallest frame size at which every
    // frame's end runs on into its own start, the way a cycle does.
    int cycle = 0;

    if (length >= 2 * 256)
    {
        double step = 0.0;

        for (int i = 1; i < length; ++i)
            step += std::abs (samples[i] - samples[i - 1]);

        step /= (length - 1);

        for (int candidate : { 256, 512, 1024, 2048, 4096 })
        {
            if (length % candidate != 0 || length / candidate < 2)
                continue;

            double seam = 0.0;
            const int count = length / candidate;

            for (int f = 0; f < count; ++f)
                seam += std::abs (samples[f * candidate] - samples[f * candidate + candidate - 1]);

            if (seam / count <= 3.0 * step + 1.0e-4)
            {
                cycle = candidate;
                break;
            }
        }

        if (cycle == 0 && length % frameSize == 0)
            cycle = frameSize;
    }

    if (cycle == 0)
    {
        if (length <= 8192)
        {
            // One cycle, whatever its length.
            frames.resize (frameSize);
            resampleCycle (samples, length, frames.data());
            return frames;
        }

        // A long sound that is not a run of cycles: cut it in 2048s anyway.
        cycle = frameSize;
    }

    const int available = length / cycle;
    const int count = std::min (available, maxFrames);
    frames.resize ((size_t) count * frameSize);

    for (int f = 0; f < count; ++f)
    {
        const int source = count > 1 ? juce::roundToInt ((double) f * (available - 1) / (count - 1)) : 0;
        const float* x = samples + (size_t) source * (size_t) cycle;
        float* out = frames.data() + (size_t) f * frameSize;

        if (cycle == frameSize)
            std::copy_n (x, frameSize, out);
        else
            resampleCycle (x, cycle, out);
    }

    return frames;
}

//==============================================================================
juce::StringArray getWarpNames()        { return { "No Warp", "Sync", "Bend", "PWM", "Mirror", "FM (other)", "Feedback", "Fold" }; }
juce::StringArray getFilterTypeNames()  { return { "Off", "Low 12", "Low 24", "High 12", "High 24", "Band", "Notch" }; }
juce::StringArray getLfoShapeNames()    { return { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "S&H", "Smooth" }; }
juce::StringArray getModSourceNames()   { return { "-", "Env 2", "Env 3", "LFO 1", "LFO 2", "Velocity", "Note", "Mod Wheel", "Random" }; }

juce::StringArray getModDestNames()
{
    return { "-",
             "A Position", "A Warp", "A Pitch", "A Level", "A Detune",
             "B Position", "B Warp", "B Pitch", "B Level", "B Detune",
             "Sub Level", "Noise Level",
             "Cutoff", "Resonance", "Drive",
             "LFO 1 Rate", "LFO 2 Rate", "Pan", "Amp" };
}

//==============================================================================
// The voice.
namespace
{
    constexpr int controlBlock = 16;

    struct EnvCoefficients
    {
        float attack = 1.0f, decay = 1.0f, release = 1.0f, sustain = 1.0f;

        void set (const EnvSettings& s, double sampleRate)
        {
            // An exponential approach: the attack aims past 1 so it arrives on
            // time with a curve; decay and release cover 60 dB in their time.
            auto coef = [sampleRate] (double seconds, double timeConstants)
            {
                return (float) (1.0 - std::exp (-timeConstants / (seconds * sampleRate)));
            };

            attack = coef (std::max (0.0005f, s.attack), std::log (1.3 / 0.3));
            decay = coef (std::max (0.001f, s.decay), 6.9);
            release = coef (std::max (0.002f, s.release), 6.9);
            sustain = juce::jlimit (0.0f, 1.0f, s.sustain);
        }
    };

    struct Envelope
    {
        enum Stage { idle, attack, decay, sustain, release };
        Stage stage = idle;
        float level = 0.0f;

        void gateOn()   { stage = attack; }   // from wherever it is: no click on a retrigger
        void gateOff()  { if (stage != idle) stage = release; }

        float next (const EnvCoefficients& c)
        {
            switch (stage)
            {
                case attack:
                    level += (1.3f - level) * c.attack;
                    if (level >= 1.0f) { level = 1.0f; stage = decay; }
                    break;
                case decay:
                    level += (c.sustain - level) * c.decay;
                    if (std::abs (level - c.sustain) < 1.0e-4f) stage = sustain;
                    break;
                case sustain:
                    level += (c.sustain - level) * 0.002f;
                    break;
                case release:
                    level -= level * c.release;
                    if (level < 1.0e-5f) { level = 0.0f; stage = idle; }
                    break;
                case idle:
                    break;
            }

            return level;
        }

        float skip (const EnvCoefficients& c, int n)
        {
            for (int i = 0; i < n; ++i)
                next (c);

            return level;
        }
    };

    struct Lfo
    {
        double phase = 0.0;
        float held = 0.0f, previous = 0.0f;

        float value (LfoShape shape) const
        {
            const auto p = (float) phase;

            switch (shape)
            {
                case LfoShape::sine:          return std::sin (juce::MathConstants<float>::twoPi * p);
                case LfoShape::triangle:      return p < 0.25f ? 4.0f * p : p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f;
                case LfoShape::sawUp:         return 2.0f * p - 1.0f;
                case LfoShape::sawDown:       return 1.0f - 2.0f * p;
                case LfoShape::square:        return p < 0.5f ? 1.0f : -1.0f;
                case LfoShape::sampleHold:    return held;
                case LfoShape::smoothRandom:
                {
                    const float t = p * p * (3.0f - 2.0f * p);
                    return previous + (held - previous) * t;
                }
            }

            return 0.0f;
        }

        void advance (double increment, std::uint32_t& rng)
        {
            phase += increment;

            if (phase >= 1.0)
            {
                phase -= std::floor (phase);
                previous = held;
                rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                held = (float) (rng & 0xffff) / 32767.5f - 1.0f;
            }
        }
    };

    // Zavalishin's / Simper's trapezoidal state-variable filter.
    struct Svf
    {
        float ic1 = 0.0f, ic2 = 0.0f;

        void reset()  { ic1 = ic2 = 0.0f; }

        void run (float v0, float a1, float a2, float a3, float k, float& low, float& band, float& high)
        {
            const float v3 = v0 - ic2;
            const float v1 = a1 * ic1 + a2 * v3;
            const float v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0f * v1 - ic1;
            ic2 = 2.0f * v2 - ic2;
            low = v2;
            band = v1;
            high = v0 - k * v1 - v2;
        }
    };

    struct SvfCoefficients
    {
        float a1 = 0, a2 = 0, a3 = 0, k = 2;

        void set (float g, float damping)
        {
            k = damping;
            a1 = 1.0f / (1.0f + g * (g + k));
            a2 = g * a1;
            a3 = g * a2;
        }
    };

    inline float readCubic (const float* t, double phase) noexcept
    {
        const double x = phase * frameSize;
        const int i = std::min (frameSize - 1, (int) x);
        const float f = (float) (x - i);
        const float xm1 = t[i - 1], x0 = t[i], x1 = t[i + 1], x2 = t[i + 2];
        const float c = (x1 - xm1) * 0.5f;
        const float v = x0 - x1;
        const float w = c + v;
        const float a = w + v + (x2 - x0) * 0.5f;
        const float b = w + a;
        return ((a * f - b) * f + c) * f + x0;
    }

    inline double wrap (double p) noexcept  { return p - std::floor (p); }

    inline float softClip (float x) noexcept
    {
        x = juce::jlimit (-3.0f, 3.0f, x);
        return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
    }

    inline float triangleFold (float x) noexcept
    {
        const float t = x * 0.25f + 0.25f;
        return 1.0f - 4.0f * std::abs (t - std::floor (t) - 0.5f);
    }

    inline float noteToHz (float note) noexcept  { return 440.0f * std::exp2 ((note - 69.0f) / 12.0f); }
} // namespace

struct Synth::Voice
{
    bool active = false, gate = false, killing = false;
    int note = -1;
    float velocity = 0.0f, random = 0.0f;
    std::uint64_t order = 0;
    float pitch = 60.0f, targetPitch = 60.0f;
    float kill = 1.0f;

    Envelope amp, env2, env3;
    std::array<Lfo, 2> lfo;

    struct Osc
    {
        std::array<double, maxUnison> phase {};
        std::array<float, maxUnison> last {};
        float lastMono = 0.0f;
        float position = -1.0f, warp = 0.0f, level = 0.0f;   // as the last control block left them
    };

    std::array<Osc, 2> osc;
    double subPhase = 0.0;
    std::uint32_t noiseState[2] { 1u, 2u };
    float noiseLow[2] {};
    std::array<std::array<Svf, 2>, 2> svf;   // [stage][channel]
};

Synth::Synth()
{
    for (auto& p : livePosition)
        p = -1.0f;

    for (int i = 0; i < maxPolyphony + 8; ++i)
        voices.push_back (std::make_unique<Voice>());

    heldNotes.reserve (128);
}

Synth::~Synth() = default;

void Synth::prepare (double newSampleRate)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    basicShapes = getBasicShapes();
    allNotesOff();
}

void Synth::setSettings (const Settings& s) noexcept
{
    const bool turnedMono = s.polyphony <= 1 && settings.polyphony > 1;
    settings = s;

    if (turnedMono)
        keepNewest();
}

// Polyphony turned down to one with notes held: the newest is the one voice
// from here on, and the rest are let go, or each key let go would send another
// voice to the same note.
void Synth::keepNewest() noexcept
{
    Voice* newest = nullptr;

    for (auto& v : voices)
        if (v->active && v->gate && ! v->killing && (newest == nullptr || v->order > newest->order))
            newest = v.get();

    if (newest == nullptr)
        return;

    for (auto& v : voices)
    {
        if (v.get() != newest && v->active && v->gate)
        {
            v->gate = false;
            v->amp.gateOff();
            v->env2.gateOff();
            v->env3.gateOff();
        }
    }

    // Newer than a note already fading: the next key takes this one over.
    newest->order = ++noteCounter;
}

void Synth::allNotesOff()
{
    for (auto& v : voices)
    {
        v->active = v->gate = v->killing = false;
        v->amp = v->env2 = v->env3 = {};
    }

    heldNotes.clear();
    lastPitch = -1.0f;
    voiceCount = 0;

    for (auto& p : livePosition)
        p = -1.0f;
}

Synth::Voice* Synth::startVoice (int note, float velocity)
{
    Voice* chosen = nullptr;

    for (auto& v : voices)
        if (! v->active)
        {
            chosen = v.get();
            break;
        }

    // Every slot busy: the quietest way out is a voice already fading.
    if (chosen == nullptr)
    {
        for (auto& v : voices)
            if (v->killing && (chosen == nullptr || v->order < chosen->order))
                chosen = v.get();

        if (chosen == nullptr)
            for (auto& v : voices)
                if (chosen == nullptr || v->order < chosen->order)
                    chosen = v.get();
    }

    // No voices at all (not prepared yet): nothing to start.
    if (chosen == nullptr)
        return nullptr;

    auto& v = *chosen;
    auto nextRandom = [this]
    {
        randomState ^= randomState << 13; randomState ^= randomState >> 17; randomState ^= randomState << 5;
        return (float) (randomState & 0xffffff) / (float) 0xffffff;
    };

    v.active = true;
    v.gate = true;
    v.killing = false;
    v.kill = 1.0f;
    v.note = note;
    v.velocity = velocity;
    v.random = nextRandom() * 2.0f - 1.0f;
    v.order = ++noteCounter;
    v.targetPitch = (float) note;
    v.pitch = (settings.glide > 0.0f && lastPitch >= 0.0f) ? lastPitch : (float) note;

    v.amp = v.env2 = v.env3 = {};
    v.amp.gateOn();
    v.env2.gateOn();
    v.env3.gateOn();

    for (size_t i = 0; i < 2; ++i)
    {
        auto& lfo = v.lfo[i];
        lfo.phase = settings.lfo[i].retrigger ? 0.0 : freeLfoPhase[i];
        lfo.previous = lfo.held = nextRandom() * 2.0f - 1.0f;
    }

    for (size_t o = 0; o < 2; ++o)
    {
        auto& osc = v.osc[o];
        const auto& s = settings.osc[o];

        for (int u = 0; u < maxUnison; ++u)
        {
            osc.phase[(size_t) u] = wrap ((double) s.phase + (double) s.randomPhase * nextRandom());
            osc.last[(size_t) u] = 0.0f;
        }

        osc.lastMono = 0.0f;
        osc.position = -1.0f;
    }

    v.subPhase = 0.0;
    v.noiseState[0] = 0x12345u + (std::uint32_t) v.order * 7919u;
    v.noiseState[1] = 0x6789u + (std::uint32_t) v.order * 104729u;
    v.noiseLow[0] = v.noiseLow[1] = 0.0f;

    for (auto& stage : v.svf)
        for (auto& f : stage)
            f.reset();

    lastPitch = (float) note;
    return chosen;
}

void Synth::noteOn (int note, float velocity)
{
    velocity = juce::jlimit (0.0f, 1.0f, velocity);

    heldNotes.erase (std::remove (heldNotes.begin(), heldNotes.end(), note), heldNotes.end());
    heldNotes.push_back (note);

    if (settings.polyphony <= 1)
    {
        Voice* current = nullptr;

        for (auto& v : voices)
            if (v->active && ! v->killing && (current == nullptr || v->order > current->order))
                current = v.get();

        if (current != nullptr)
        {
            const bool slide = settings.legato && current->gate;
            current->note = note;
            current->targetPitch = (float) note;

            if (settings.glide <= 0.0f)
                current->pitch = (float) note;

            if (! slide)
            {
                current->velocity = velocity;
                current->amp.gateOn();
                current->env2.gateOn();
                current->env3.gateOn();

                for (size_t i = 0; i < 2; ++i)
                    if (settings.lfo[i].retrigger)
                        current->lfo[i].phase = 0.0;
            }

            current->gate = true;
            lastPitch = (float) note;
            return;
        }

        startVoice (note, velocity);
        return;
    }

    // Over the polyphony: the oldest note fades out quickly to make room,
    // a released one before a held one.
    int sounding = 0;
    Voice* oldestReleased = nullptr;
    Voice* oldest = nullptr;

    for (auto& v : voices)
    {
        if (! v->active || v->killing)
            continue;

        ++sounding;

        if (! v->gate && (oldestReleased == nullptr || v->order < oldestReleased->order))
            oldestReleased = v.get();

        if (oldest == nullptr || v->order < oldest->order)
            oldest = v.get();
    }

    if (sounding >= juce::jlimit (1, maxPolyphony, settings.polyphony))
        if (auto* victim = oldestReleased != nullptr ? oldestReleased : oldest)
            victim->killing = true;

    startVoice (note, velocity);
}

void Synth::noteOff (int note)
{
    heldNotes.erase (std::remove (heldNotes.begin(), heldNotes.end(), note), heldNotes.end());

    if (settings.polyphony <= 1)
    {
        for (auto& v : voices)
        {
            if (! v->active || ! v->gate || v->killing || v->note != note)
                continue;

            if (! heldNotes.empty())
            {
                // Back to the note still held, sliding there.
                v->note = heldNotes.back();
                v->targetPitch = (float) v->note;

                if (settings.glide <= 0.0f)
                    v->pitch = v->targetPitch;

                lastPitch = v->targetPitch;
            }
            else
            {
                v->gate = false;
                v->amp.gateOff();
                v->env2.gateOff();
                v->env3.gateOff();
            }
        }

        return;
    }

    for (auto& v : voices)
    {
        if (v->active && v->gate && v->note == note)
        {
            v->gate = false;
            v->amp.gateOff();
            v->env2.gateOff();
            v->env3.gateOff();
        }
    }
}

void Synth::process (float* left, float* right, int numSamples)
{
    if (numSamples <= 0)
        return;

    for (auto& v : voices)
        if (v->active)
            renderVoice (*v, left, right, numSamples);

    int count = 0;
    const Voice* newest = nullptr;

    for (auto& v : voices)
    {
        if (v->active)
        {
            ++count;

            if (! v->killing && (newest == nullptr || v->order > newest->order))
                newest = v.get();
        }
    }

    voiceCount.store (count, std::memory_order_relaxed);

    for (size_t o = 0; o < 2; ++o)
        livePosition[o].store (newest != nullptr ? newest->osc[o].position : -1.0f, std::memory_order_relaxed);

    for (size_t i = 0; i < 2; ++i)
        freeLfoPhase[i] = wrap (freeLfoPhase[i] + (double) settings.lfo[i].rateHz * numSamples / sampleRate);
}

void Synth::renderVoice (Voice& v, float* left, float* right, int numSamples)
{
    const auto& s = settings;
    const auto sr = (float) sampleRate;

    EnvCoefficients ampC, env2C, env3C;
    ampC.set (s.amp, sampleRate);
    env2C.set (s.env2, sampleRate);
    env3C.set (s.env3, sampleRate);

    const float velocityGain = 1.0f - s.velocity * (1.0f - std::pow (v.velocity, 1.3f));
    const float killStep = 1.0f / (0.004f * sr);

    for (int start = 0; start < numSamples && v.active; start += controlBlock)
    {
        const int len = std::min (controlBlock, numSamples - start);
        const float invLen = 1.0f / (float) len;

        // Glide, a little each block.
        if (std::abs (v.pitch - v.targetPitch) > 0.0f)
        {
            if (s.glide <= 0.0f)
                v.pitch = v.targetPitch;
            else
            {
                const float coef = 1.0f - std::exp (-(float) len / (s.glide * 0.25f * sr));
                v.pitch += (v.targetPitch - v.pitch) * coef;

                if (std::abs (v.targetPitch - v.pitch) < 0.001f)
                    v.pitch = v.targetPitch;
            }
        }

        // The modulation sources, and the matrix.
        std::array<float, numModSources> source {};
        source[srcEnv2] = v.env2.level;
        source[srcEnv3] = v.env3.level;
        source[srcLfo1] = v.lfo[0].value (s.lfo[0].shape);
        source[srcLfo2] = v.lfo[1].value (s.lfo[1].shape);
        source[srcVelocity] = v.velocity;
        source[srcNote] = ((float) v.note - 60.0f) / 48.0f;
        source[srcModWheel] = modWheel;
        source[srcRandom] = v.random;

        std::array<float, numModDests> mod {};

        for (const auto& slot : s.mod)
            if (slot.source > srcNone && slot.source < numModSources && slot.dest > dstNone && slot.dest < numModDests)
                mod[(size_t) slot.dest] += source[(size_t) slot.source] * slot.amount;

        v.env2.skip (env2C, len);
        v.env3.skip (env3C, len);

        for (size_t i = 0; i < 2; ++i)
        {
            const float rate = s.lfo[i].rateHz * std::exp2 (4.0f * mod[i == 0 ? dstLfo1Rate : dstLfo2Rate]);
            v.lfo[i].advance ((double) rate * len / sampleRate, randomState);
        }

        // The oscillators' settings for this block.
        struct OscBlock
        {
            const Table* table = nullptr;
            int level = 0, voices = 1;
            float pos0 = 0, pos1 = 0, warp0 = 0, warp1 = 0, gain0 = 0, gain1 = 0;
            std::array<double, maxUnison> increment {};
            std::array<float, maxUnison> gainL {}, gainR {};
        };

        std::array<OscBlock, 2> blocks;
        const float bend = pitchBend * s.bendRange;

        for (size_t o = 0; o < 2; ++o)
        {
            const auto& os = s.osc[o];
            auto& b = blocks[o];
            auto& state = v.osc[o];

            if (! os.on || tables[o] == nullptr || tables[o]->numFrames == 0)
                continue;

            const int base = o == 0 ? dstAPosition : dstBPosition;
            const float position = juce::jlimit (0.0f, 1.0f, os.position + mod[(size_t) base]);
            const float warpAmount = juce::jlimit (0.0f, 1.0f, os.warpAmount + mod[(size_t) base + 1]);
            const float pitch = v.pitch + bend + os.semitones + os.cents * 0.01f + 24.0f * mod[(size_t) base + 2];
            const float gain = juce::jlimit (0.0f, 1.5f, os.level + mod[(size_t) base + 3]);
            const float detune = juce::jlimit (0.0f, 1.0f, os.detune + mod[(size_t) base + 4]);

            b.table = tables[o];
            b.voices = juce::jlimit (1, maxUnison, os.voices);
            b.pos0 = state.position < 0.0f ? position : state.position;
            b.pos1 = position;
            b.warp0 = state.position < 0.0f ? warpAmount : state.warp;
            b.warp1 = warpAmount;
            b.gain0 = state.position < 0.0f ? gain : state.level;
            b.gain1 = gain;
            state.position = position;
            state.warp = warpAmount;
            state.level = gain;

            const double baseIncrement = noteToHz (pitch) / sampleRate;
            const float spread = 1.2f * detune * detune;   // semitones each way at the edges
            const float pan = os.pan + mod[dstPan];

            // Unison: detune evenly spread; pans dealt out from the edges
            // inwards, so neighbouring pitches land on opposite sides.
            float sumSquares = 0.0f;
            std::array<float, maxUnison> weight {};

            for (int u = 0; u < b.voices; ++u)
            {
                const float t = b.voices == 1 ? 0.0f : -1.0f + 2.0f * (float) u / (float) (b.voices - 1);
                weight[(size_t) u] = 1.0f - (1.0f - os.blend) * std::sqrt (std::abs (t));
                sumSquares += weight[(size_t) u] * weight[(size_t) u];
                b.increment[(size_t) u] = baseIncrement * std::exp2 (spread * t / 12.0f);
            }

            const float norm = 1.0f / std::sqrt (std::max (1.0e-6f, sumSquares));

            for (int u = 0; u < b.voices; ++u)
            {
                const int j = u % 2 == 0 ? u / 2 : b.voices - 1 - u / 2;
                const float t = b.voices == 1 ? 0.0f : -1.0f + 2.0f * (float) j / (float) (b.voices - 1);
                const float p = juce::jlimit (-1.0f, 1.0f, pan + t * os.width);
                const float angle = (p + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
                b.gainL[(size_t) u] = std::cos (angle) * juce::MathConstants<float>::sqrt2 * weight[(size_t) u] * norm;
                b.gainR[(size_t) u] = std::sin (angle) * juce::MathConstants<float>::sqrt2 * weight[(size_t) u] * norm;
            }

            double topIncrement = baseIncrement * std::exp2 (spread / 12.0f);

            if (os.warp == Warp::sync)
                topIncrement *= 1.0 + 7.0 * std::max (b.warp0, b.warp1);
            else if (os.warp == Warp::mirror)
                topIncrement *= 2.0;
            else if (os.warp == Warp::pwm)
                topIncrement *= 1.0 / (1.0 - 0.96 * std::max (b.warp0, b.warp1));

            b.level = levelForIncrement (topIncrement, sampleRate);
        }

        // Sub and noise.
        const bool subOn = s.subOn && basicShapes != nullptr;
        const float subGain = juce::jlimit (0.0f, 1.5f, s.subLevel + mod[dstSubLevel]);
        const double subIncrement = noteToHz (v.pitch + bend + 12.0f * (float) s.subOctave) / sampleRate;
        const float* subTable = subOn ? basicShapes->get (juce::jlimit (0, 3, s.subShape), levelForIncrement (subIncrement, sampleRate)) : nullptr;

        const bool noiseOn = s.noiseOn;
        const float noiseGain = juce::jlimit (0.0f, 1.5f, s.noiseLevel + mod[dstNoiseLevel]);
        const float noiseCoef = 1.0f - std::exp (-juce::MathConstants<float>::twoPi * 700.0f / sr);

        // The filter.
        const bool filterOn = s.filter != FilterType::off;
        SvfCoefficients first, second;
        float drive = 0.0f, driveNorm = 1.0f;

        if (filterOn)
        {
            const float octaves = s.keyTrack * ((float) v.note - 60.0f) / 12.0f
                                + s.envAmount * v.env2.level * 8.0f
                                + mod[dstCutoff] * 8.0f;
            const float cutoff = juce::jlimit (16.0f, 0.45f * sr, s.cutoff * std::exp2 (octaves));
            const float g = std::tan (juce::MathConstants<float>::pi * cutoff / sr);
            const float res = juce::jlimit (0.0f, 1.0f, s.resonance + mod[dstResonance]);
            const bool fourPole = s.filter == FilterType::lp24 || s.filter == FilterType::hp24;

            second.set (g, std::max (0.04f, 2.0f - 1.96f * res));
            first.set (g, fourPole ? 1.414f : second.k);

            drive = juce::jlimit (0.0f, 1.0f, s.drive + mod[dstDrive]);

            if (drive > 0.0f)
            {
                drive = 1.0f + 9.0f * drive;
                driveNorm = 1.0f / softClip (std::min (drive, 3.0f));
            }
        }

        const float ampMod = std::max (0.0f, 1.0f + mod[dstAmp]);

        for (int i = 0; i < len; ++i)
        {
            const float t = (float) (i + 1) * invLen;
            float l = 0.0f, r = 0.0f;

            for (size_t o = 0; o < 2; ++o)
            {
                auto& b = blocks[o];

                if (b.table == nullptr)
                    continue;

                auto& state = v.osc[o];
                const auto& os = s.osc[o];
                const float pos = b.pos0 + (b.pos1 - b.pos0) * t;
                const float wa = b.warp0 + (b.warp1 - b.warp0) * t;
                const float gain = b.gain0 + (b.gain1 - b.gain0) * t;

                const float framePos = pos * (float) (b.table->numFrames - 1);
                const int f0 = std::min ((int) framePos, b.table->numFrames - 1);
                const int f1 = std::min (f0 + 1, b.table->numFrames - 1);
                const float ff = framePos - (float) f0;
                const float* t0 = b.table->get (f0, b.level);
                const float* t1 = b.table->get (f1, b.level);
                const float other = v.osc[1 - o].lastMono;

                float oscL = 0.0f, oscR = 0.0f, mono = 0.0f;

                for (int u = 0; u < b.voices; ++u)
                {
                    const auto uu = (size_t) u;
                    const double ph = state.phase[uu];
                    double rp = ph;
                    float windowGain = 1.0f;

                    switch (os.warp)
                    {
                        case Warp::off:
                        case Warp::fold:
                            break;
                        case Warp::sync:
                            rp = wrap (ph * (1.0 + 7.0 * wa));
                            windowGain = 1.0f - std::min (1.0f, wa * 4.0f) * (1.0f - std::sin (juce::MathConstants<float>::pi * (float) ph));
                            break;
                        case Warp::bend:
                        {
                            const double e = 1.0 / (1.0 + 8.0 * wa);
                            rp = ph / (ph + (1.0 - ph) * e);
                            break;
                        }
                        case Warp::pwm:
                        {
                            const double w = 0.5 - 0.48 * wa;
                            rp = ph < w ? ph * 0.5 / w : 0.5 + (ph - w) * 0.5 / (1.0 - w);
                            break;
                        }
                        case Warp::mirror:
                        {
                            const double m = ph < 0.5 ? 2.0 * ph : 2.0 - 2.0 * ph;
                            rp = wrap (ph + (m - ph) * wa);
                            break;
                        }
                        case Warp::fm:
                            rp = wrap (ph + 2.0 * wa * other);
                            break;
                        case Warp::feedback:
                            rp = wrap (ph + 0.6 * wa * state.last[uu]);
                            break;
                    }

                    const float a = readCubic (t0, rp);
                    float x = f1 == f0 ? a : a + ff * (readCubic (t1, rp) - a);

                    if (os.warp == Warp::fold)
                        x = triangleFold (x * (1.0f + 6.0f * wa));

                    x *= windowGain;
                    state.last[uu] = x;
                    mono += x;
                    oscL += x * b.gainL[uu];
                    oscR += x * b.gainR[uu];

                    double next = ph + b.increment[uu];
                    state.phase[uu] = next >= 1.0 ? next - 1.0 : next;
                }

                state.lastMono = mono / (float) b.voices;
                l += oscL * gain;
                r += oscR * gain;
            }

            if (subTable != nullptr)
            {
                const float x = readCubic (subTable, v.subPhase) * subGain;
                l += x;
                r += x;
                v.subPhase += subIncrement;

                if (v.subPhase >= 1.0)
                    v.subPhase -= 1.0;
            }

            if (noiseOn)
            {
                for (int ch = 0; ch < 2; ++ch)
                {
                    auto& state = v.noiseState[ch];
                    state ^= state << 13; state ^= state >> 17; state ^= state << 5;
                    const float white = (float) (std::int32_t) state * (1.0f / 2147483648.0f);
                    v.noiseLow[ch] += (white - v.noiseLow[ch]) * noiseCoef;
                    const float c = s.noiseColour;
                    const float coloured = c < 0.5f ? v.noiseLow[ch] * 2.0f + (white - v.noiseLow[ch] * 2.0f) * (c * 2.0f)
                                                    : white - v.noiseLow[ch] * (c - 0.5f) * 2.0f;
                    (ch == 0 ? l : r) += coloured * noiseGain * 0.5f;
                }
            }

            if (filterOn)
            {
                float io[2] { l, r };

                for (int ch = 0; ch < 2; ++ch)
                {
                    float x = io[ch];

                    if (drive > 0.0f)
                        x = softClip (x * drive) * driveNorm;

                    float low, band, high;
                    v.svf[0][(size_t) ch].run (x, first.a1, first.a2, first.a3, first.k, low, band, high);

                    switch (s.filter)
                    {
                        case FilterType::lp12:  x = low; break;
                        case FilterType::hp12:  x = high; break;
                        case FilterType::bp12:  x = band * first.k; break;
                        case FilterType::notch: x = low + high; break;
                        case FilterType::lp24:
                            v.svf[1][(size_t) ch].run (low, second.a1, second.a2, second.a3, second.k, low, band, high);
                            x = low;
                            break;
                        case FilterType::hp24:
                            v.svf[1][(size_t) ch].run (high, second.a1, second.a2, second.a3, second.k, low, band, high);
                            x = high;
                            break;
                        case FilterType::off:
                            break;
                    }

                    io[ch] = x;
                }

                l = io[0];
                r = io[1];
            }

            float g = v.amp.next (ampC) * velocityGain * ampMod;

            if (v.killing)
            {
                v.kill -= killStep;

                if (v.kill <= 0.0f)
                {
                    v.kill = 0.0f;
                    v.active = false;
                }

                g *= v.kill;
            }

            left[start + i] += l * g;
            right[start + i] += r * g;
        }

        if (v.amp.stage == Envelope::idle)
            v.active = false;
    }

    if (! v.active)
    {
        v.gate = false;
        v.killing = false;
    }
}

} // namespace carve::kernels::wt

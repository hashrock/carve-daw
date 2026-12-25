#include "WavetableDsp.h"

#include <algorithm>
#include <cmath>

#include <juce_dsp/juce_dsp.h>

#include <carve_wavetable.h>

namespace carve::kernels::wt
{

//==============================================================================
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

int getNumFactoryTables()                       { return carve_wt_num_factory_tables(); }
juce::String getFactoryTableName (int index)    { return juce::String (juce::CharPointer_UTF8 (carve_wt_factory_table_name (index))); }
juce::String getFactoryTableCategory (int index){ return juce::String (juce::CharPointer_UTF8 (carve_wt_factory_table_category (index))); }

//==============================================================================
// Importing.
namespace
{
    constexpr double twoPi = juce::MathConstants<double>::twoPi;
    constexpr int fftOrder = 11;   // frameSize
    static_assert ((1 << fftOrder) == frameSize);

    // As many as carve-core's band-limited copies keep.
    constexpr int topHarmonics = 512;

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

std::vector<float> normaliseFrames (std::vector<float> frames)
{
    const auto n = juce::jlimit ((size_t) 1, (size_t) maxFrames, frames.size() / (size_t) frameSize);
    frames.resize (n * frameSize, 0.0f);

    // DC off each frame, then one gain for the whole table.
    float peak = 0.0f;

    for (size_t f = 0; f < n; ++f)
    {
        auto* x = frames.data() + f * frameSize;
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
        for (auto& x : frames)
            x /= peak;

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

} // namespace carve::kernels::wt

#include "GabberKickDsp.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace carve::plugins::gabber
{

namespace
{
    constexpr double pi = 3.14159265358979323846;

    // Non-finite input lands on the bottom of the range: a NaN must not get
    // past any clamp, or one bad sample would poison the whole render.
    double clamp (double v, double lo, double hi)
    {
        // std::max (lo, std::min (hi, x)), spelled out by value (the same
        // comparisons, so the same sign of zero). Through std::min and
        // std::max, which return references, MSVC 14.52's optimiser
        // dereferenced a double as a pointer here (a crash on Windows with
        // a random patch).
        const auto x = std::isfinite (v) ? v : lo;
        const auto below = x < hi ? x : hi;
        return lo < below ? below : lo;
    }

    double db (double v)  { return std::pow (10.0, v / 20.0); }

    std::array<double, 5> getPeakingCoefficients (double freq, double gain, double q, double rate)
    {
        const auto w = 2.0 * pi * clamp (freq, 20.0, std::min (18000.0, rate * 0.45)) / rate;
        const auto a = db (clamp (gain, -24.0, 24.0) / 2.0);
        const auto alpha = std::sin (w) / (2.0 * clamp (q, 0.2, 10.0));
        const auto c = std::cos (w);
        const auto a0 = 1.0 + alpha / a;

        return { (1.0 + alpha * a) / a0, -2.0 * c / a0, (1.0 - alpha * a) / a0,
                 -2.0 * c / a0, (1.0 - alpha / a) / a0 };
    }
} // namespace

//==============================================================================
const char* getShapeName (Shape shape)
{
    switch (shape)
    {
        case Shape::linear:     return "Linear";
        case Shape::softClip:   return "Soft Clip";
        case Shape::hardClip:   return "Hard Clip";
        case Shape::asymmetric: return "Asymmetric";
        case Shape::wavefold:   return "Wavefold";
        case Shape::rectifier:  return "Rectifier";
    }

    return "Linear";
}

std::vector<Point> getShapePoints (Shape shape)
{
    std::vector<Point> points (9);

    for (int i = 0; i < 9; ++i)
    {
        const auto x = (i - 4) / 4.0;
        double y = x;

        switch (shape)
        {
            case Shape::linear:     break;
            case Shape::softClip:   y = std::tanh (x * 2.5); break;
            case Shape::hardClip:   y = clamp (x * 4.0, -1.0, 1.0); break;
            case Shape::asymmetric: y = x < 0.0 ? std::tanh (x * 1.2) * 0.65 : std::tanh (x * 4.0); break;
            case Shape::wavefold:   y = std::sin (x * pi * 2.5) * 0.9; break;
            case Shape::rectifier:  y = std::abs (x) * 1.8 - 0.8; break;
        }

        points[(size_t) i] = { x, y };
    }

    return points;
}

Stage makeStage (Shape shape)
{
    Stage stage;
    stage.shape = shape;
    stage.points = getShapePoints (shape);
    return stage;
}

const char* getFactoryPresetName (int index)
{
    static const char* names[numFactoryPresets] { "Oldschool Gabber", "Industrial", "Modern Hardcore", "Raw / Folded",
                                                  "Hardstyle Long Tail", "Techno Punch (clean)", "Frenchcore Tight",
                                                  "Lo-Fi Crunch" };
    return names[juce::jlimit (0, numFactoryPresets - 1, index)];
}

Patch getFactoryPreset (int index)
{
    Patch p;
    p.stages = { makeStage(), makeStage (Shape::hardClip) };

    auto& low = p.stages[1];
    low.startFreq = 180.0;
    low.endFreq = 320.0;
    low.startGain = 7.0;
    low.endGain = 3.0;
    low.drive = 7.0;
    low.mix = 0.75;

    if (index == 1)
    {
        p.noise = 0.4;
        p.duration = 0.85;
        p.stages = { makeStage (Shape::asymmetric), makeStage (Shape::wavefold) };
        p.stages[1].mix = 0.55;
    }
    else if (index == 2)
    {
        p.click = 0.75;
        p.duration = 0.4;
        p.sweep = 300.0;
        auto third = makeStage();
        third.drive = 5.0;
        third.mix = 0.65;
        p.stages.push_back (third);
    }
    else if (index == 3)
    {
        p.click = 0.5;
        auto second = makeStage (Shape::asymmetric);
        second.drive = 5.0;
        second.mix = 0.55;
        p.stages = { makeStage (Shape::wavefold), second };
        p.stages[0].mix = 0.65;
    }
    else if (index == 4)
    {
        // A long, tonal tail: the pitch settles low and rings, a soft stage
        // for the body and a gentle asymmetric one for the hardstyle buzz.
        p.base = 50.0;
        p.sweep = 220.0;
        p.pitchDecay = 0.02;
        p.duration = 0.9;
        p.click = 0.35;
        p.noise = 0.05;
        auto body = makeStage();
        body.drive = 14.0;
        body.mix = 0.9;
        auto buzz = makeStage (Shape::asymmetric);
        buzz.startFreq = 150.0;
        buzz.endFreq = 250.0;
        buzz.startGain = 6.0;
        buzz.endGain = 3.0;
        buzz.drive = 6.0;
        buzz.mix = 0.6;
        p.stages = { body, buzz };
    }
    else if (index == 5)
    {
        // Hardly distorted at all: a short, round kick for four-to-the-floor.
        p.base = 52.0;
        p.sweep = 150.0;
        p.pitchDecay = 0.01;
        p.duration = 0.45;
        p.click = 0.3;
        p.noise = 0.05;
        auto stage = makeStage();
        stage.drive = 6.0;
        stage.mix = 0.6;
        stage.startGain = 6.0;
        stage.endGain = 0.0;
        p.stages = { stage };
    }
    else if (index == 6)
    {
        p.base = 58.0;
        p.sweep = 300.0;
        p.duration = 0.3;
        p.click = 0.6;
        p.stages[1].drive = 15.0;
    }
    else if (index == 7)
    {
        // Dirty and short of top: a rectifier half-mixed in, a lot of noise.
        p.base = 55.0;
        p.noise = 0.35;
        p.click = 0.1;
        p.duration = 0.55;
        auto crunch = makeStage (Shape::rectifier);
        crunch.mix = 0.4;
        crunch.startFreq = 300.0;
        crunch.endFreq = 500.0;
        auto soft = makeStage();
        soft.drive = 8.0;
        soft.mix = 0.7;
        p.stages = { crunch, soft };
    }

    return p;
}

//==============================================================================
// Cubic Hermite with flat tangents at local extrema, so a non-monotone curve
// goes through its points without overshooting them.
double evaluateCurve (const std::vector<Point>& points, double x)
{
    if (points.size() < 2)
        return clamp (x, -1.0, 1.0);

    size_t i = 0;

    while (i < points.size() - 2 && x > points[i + 1].x)
        ++i;

    const auto& a = points[i];
    const auto& b = points[i + 1];
    const auto width = std::max (1.0e-6, b.x - a.x);
    const auto t = clamp ((x - a.x) / width, 0.0, 1.0);

    auto slope = [&points] (size_t j)
    {
        return (points[j + 1].y - points[j].y) / std::max (1.0e-6, points[j + 1].x - points[j].x);
    };

    auto tangent = [&points, &slope] (size_t j)
    {
        if (j == 0)
            return slope (0);

        if (j == points.size() - 1)
            return slope (j - 1);

        const auto l = slope (j - 1), r = slope (j);
        return l * r <= 0.0 ? 0.0 : 2.0 * l * r / (l + r);
    };

    const auto t2 = t * t, t3 = t2 * t;

    return clamp ((2.0 * t3 - 3.0 * t2 + 1.0) * a.y
                    + (t3 - 2.0 * t2 + t) * width * tangent (i)
                    + (-2.0 * t3 + 3.0 * t2) * b.y
                    + (t3 - t2) * width * tangent (i + 1),
                  -1.0, 1.0);
}

double getEqResponseDb (double frequency, double centre, double gainDb, double q)
{
    constexpr double rate = 176400.0;   // a display rate; the shape barely depends on it

    const auto c = getPeakingCoefficients (centre, gainDb, q, rate);
    const auto w = 2.0 * pi * frequency / rate;

    auto magnitude = [w] (double a, double b, double d)
    {
        const auto re = a + b * std::cos (w) + d * std::cos (2.0 * w);
        const auto im = b * std::sin (w) + d * std::sin (2.0 * w);
        return re * re + im * im;
    };

    return 10.0 * std::log10 (magnitude (c[0], c[1], c[2]) / magnitude (1.0, c[3], c[4]));
}

//==============================================================================
juce::String stagesToJson (const std::vector<Stage>& stages)
{
    juce::Array<juce::var> list;

    for (const auto& stage : stages)
    {
        auto object = std::make_unique<juce::DynamicObject>();
        object->setProperty ("enabled", stage.enabled);
        object->setProperty ("startFreq", stage.startFreq);
        object->setProperty ("endFreq", stage.endFreq);
        object->setProperty ("startGain", stage.startGain);
        object->setProperty ("endGain", stage.endGain);
        object->setProperty ("q", stage.q);
        object->setProperty ("drive", stage.drive);
        object->setProperty ("mix", stage.mix);
        object->setProperty ("output", stage.output);
        object->setProperty ("shape", getShapeName (stage.shape));

        juce::Array<juce::var> points;

        for (const auto& point : stage.points)
            points.add (juce::Array<juce::var> { point.x, point.y });

        object->setProperty ("points", points);
        list.add (object.release());
    }

    return juce::JSON::toString (list, true);
}

std::vector<Stage> stagesFromJson (const juce::String& json)
{
    std::vector<Stage> stages;
    const auto parsed = juce::JSON::parse (json);

    if (const auto* list = parsed.getArray())
    {
        for (const auto& item : *list)
        {
            if (item.getDynamicObject() == nullptr)
                continue;

            Stage stage;

            auto number = [&item] (const char* name, double fallback)
            {
                const auto value = item.getProperty (name, fallback);
                return value.isDouble() || value.isInt() || value.isInt64() ? (double) value : fallback;
            };

            stage.enabled = item.getProperty ("enabled", true);
            stage.startFreq = number ("startFreq", stage.startFreq);
            stage.endFreq = number ("endFreq", stage.endFreq);
            stage.startGain = number ("startGain", stage.startGain);
            stage.endGain = number ("endGain", stage.endGain);
            stage.q = number ("q", stage.q);
            stage.drive = number ("drive", stage.drive);
            stage.mix = number ("mix", stage.mix);
            stage.output = number ("output", stage.output);

            const auto shapeName = item.getProperty ("shape", {}).toString();

            for (int i = 0; i < numShapes; ++i)
                if (shapeName == getShapeName ((Shape) i))
                    stage.shape = (Shape) i;

            stage.points = getShapePoints (stage.shape);

            if (const auto* points = item.getProperty ("points", {}).getArray(); points != nullptr && points->size() >= 2)
            {
                std::vector<Point> read;

                for (const auto& entry : *points)
                    if (const auto* pair = entry.getArray(); pair != nullptr && pair->size() == 2)
                        read.push_back ({ (double) (*pair)[0], (double) (*pair)[1] });

                if (read.size() >= 2)
                    stage.points = std::move (read);
            }

            stages.push_back (std::move (stage));
        }
    }

    return stages;
}

} // namespace carve::plugins::gabber

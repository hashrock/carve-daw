#include "SfzKernel.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>

namespace carve::kernels::sfz
{

namespace
{
    // The most the Attack knob, and the Release knob turned up, add.
    constexpr float maxAddedSeconds = 5.0f;

    juce::String secondsText (float seconds)
    {
        return seconds < 1.0f ? juce::String (juce::roundToInt (seconds * 1000.0f)) + " ms" : juce::String (seconds, 2) + " s";
    }

    // The Release knob: down from the middle it takes the instrument's own
    // release to nothing, up it adds time, slowly at first.
    float addedRelease (float amount)  { return maxAddedSeconds * (amount / 100.0f) * (amount / 100.0f); }

    std::array<ParameterInfo, SfzKernel::numParameters> makeParameters()
    {
        std::array<ParameterInfo, SfzKernel::numParameters> table {};

        table[SfzKernel::level] = { "level", "level", NEEDS_TRANS ("Level"), -60.0f, 12.0f, 0.0f, 1.0f, 0.0f,
                                    [] (float v)               { return juce::String (v, 1) + " dB"; },
                                    [] (const juce::String& s) { return s.getFloatValue(); } };
        table[SfzKernel::attackKnob] = { "attack", "attack", NEEDS_TRANS ("Attack"), 0.0f, maxAddedSeconds, 0.0f, 0.3f, 0.0f,
                                     [] (float v)               { return "+" + secondsText (v); },
                                     [] (const juce::String& s) { return s.getFloatValue() * (s.contains ("ms") ? 0.001f : 1.0f); } };
        table[SfzKernel::releaseKnob] = { "release", "release", NEEDS_TRANS ("Release"), -100.0f, 100.0f, 0.0f, 1.0f, 0.0f,
                                      [] (float v)
                                      {
                                          return v < 0.0f ? juce::String (juce::roundToInt (v)) + " %"
                                                          : "+" + secondsText (addedRelease (v));
                                      },
                                      [] (const juce::String& s)
                                      {
                                          if (! s.contains ("s"))
                                              return s.getFloatValue();
                                          const auto seconds = s.getFloatValue() * (s.contains ("ms") ? 0.001f : 1.0f);
                                          return 100.0f * std::sqrt (juce::jmax (0.0f, seconds) / maxAddedSeconds);
                                      } };
        table[SfzKernel::velocityKnob] = { "velocity", "velocity", NEEDS_TRANS ("Velocity"), 0.0f, 200.0f, 0.0f, 1.0f, 100.0f,
                                       [] (float v)               { return juce::String (juce::roundToInt (v)) + " %"; },
                                       [] (const juce::String& s) { return s.getFloatValue(); } };
        table[SfzKernel::tuneKnob] = { "tune", "tune", NEEDS_TRANS ("Tune"), -1200.0f, 1200.0f, 1.0f, 1.0f, 0.0f,
                                   [] (float v)               { return (v > 0.0f ? "+" : "") + juce::String (juce::roundToInt (v)) + " ct"; },
                                   [] (const juce::String& s) { return s.getFloatValue(); } };

        // The table holds pointers: the text they point at stays for good.
        static const auto names = []
        {
            std::array<std::pair<std::string, std::string>, 128> made;
            for (size_t cc = 0; cc < made.size(); ++cc)
                made[cc] = { "cc" + std::to_string (cc), "CC " + std::to_string (cc) };
            return made;
        }();

        for (size_t cc = 0; cc < names.size(); ++cc)
            table[SfzKernel::firstController + cc] = { names[cc].first.c_str(), names[cc].first.c_str(), names[cc].second.c_str(),
                                                       0.0f, 127.0f, 0.0f, 1.0f, SfzKernel::unset,
                                                       [] (float v)               { return juce::String (juce::roundToInt (v)); },
                                                       [] (const juce::String& s) { return s.getFloatValue(); } };
        return table;
    }
} // namespace

const std::array<ParameterInfo, SfzKernel::numParameters> SfzKernel::parameters = makeParameters();

namespace
{
    using namespace layout;

    constexpr Item sfzItems[] {
        section ("PLAY", 0, true),
            knob (SfzKernel::attackKnob, "Attack", Size::medium),
            knob (SfzKernel::releaseKnob, "Release", Size::medium),
            knob (SfzKernel::velocityKnob, "Velocity", Size::medium),
            knob (SfzKernel::tuneKnob, "Tune", Size::medium),
        section ("OUT", 0, true),
            knob (SfzKernel::level, "Level", Size::large),
    };
} // namespace

const layout::EditorLayout SfzKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = nullptr, .parameters = parameters, .items = sfzItems
};

//==============================================================================
RegionView RegionView::of (const Region& r, const sampler::AudioData* audio) noexcept
{
    RegionView v;
    if (audio != nullptr && audio->buffer.getNumSamples() > 0 && audio->buffer.getNumChannels() > 0)
    {
        const auto& buffer = audio->buffer;
        v.left = buffer.getReadPointer (0);
        v.right = buffer.getReadPointer (buffer.getNumChannels() > 1 ? 1 : 0);
        v.frames = buffer.getNumSamples();
        v.sampleRate = audio->sampleRate;
        v.channels = buffer.getNumChannels();
    }

    v.loKey = r.loKey;
    v.hiKey = r.hiKey;
    v.loVel = r.loVel;
    v.hiVel = r.hiVel;
    v.keyCenter = r.keyCenter;
    v.keyTrack = r.keyTrack;
    v.transpose = r.transpose;
    v.tune = r.tune;
    v.bendUp = r.bendUp;
    v.bendDown = r.bendDown;
    v.volume = r.volume;
    v.amplitude = r.amplitude;
    v.pan = r.pan;
    v.width = r.width;
    v.ampVelTrack = r.ampVelTrack;
    v.offset = r.offset;
    v.end = r.end;
    v.loopStart = r.loopStart;
    v.loopEnd = r.loopEnd;
    v.loopMode = (std::int32_t) r.loopMode;
    v.trigger = (std::int32_t) r.trigger;
    v.ampDelay = r.amp.delay;
    v.ampAttack = r.amp.attack;
    v.ampHold = r.amp.hold;
    v.ampDecay = r.amp.decay;
    v.ampSustain = r.amp.sustain;
    v.ampRelease = r.amp.release;
    v.seqLength = r.seqLength;
    v.seqPosition = r.seqPosition;
    v.loRand = r.loRand;
    v.hiRand = r.hiRand;
    v.swLast = r.swLast;
    v.swDown = r.swDown;
    v.swUp = r.swUp;
    v.swPrevious = r.swPrevious;
    v.group = r.group;
    v.offBy = r.offBy;
    v.offMode = (std::int32_t) r.offMode;
    return v;
}

void Source::index()
{
    regions.clear();
    controllers.clear();
    modulations.clear();
    curves.clear();
    view = {};

    if (instrument != nullptr)
    {
        // The format's curves first, at their own numbers, then each other
        // one something goes through. A library writes the same velocity
        // curve on thousands of regions: it is kept once.
        for (int i = 0; i < numBuiltInCurves; ++i)
            curves.push_back (builtInCurve (i));

        std::map<int, std::int32_t> placeOfCurve;
        const auto curvePlace = [&] (int index) -> std::int32_t
        {
            const auto written = instrument->curves.find (index);
            if (written == instrument->curves.end())
                return index >= 0 && index < numBuiltInCurves ? index : 0;

            const auto [place, isNew] = placeOfCurve.try_emplace (index, (std::int32_t) curves.size());
            if (isNew)
                curves.push_back (written->second);
            return place->second;
        };

        std::map<std::vector<std::pair<int, float>>, std::int32_t> placeOfVelocityCurve;
        const auto velocityCurvePlace = [&] (const std::vector<std::pair<int, float>>& points) -> std::int32_t
        {
            if (points.empty())
                return -1;

            const auto [place, isNew] = placeOfVelocityCurve.try_emplace (points, (std::int32_t) curves.size());
            if (isNew)
                curves.push_back (curveThrough (points));
            return place->second;
        };

        regions.reserve (instrument->regions.size());
        for (size_t i = 0; i < instrument->regions.size(); ++i)
        {
            const auto& r = instrument->regions[i];
            auto v = RegionView::of (r, i < audio.size() ? audio[i].get() : nullptr);
            v.firstController = (std::uint32_t) controllers.size();
            v.numControllers = (std::uint32_t) r.controllers.size();
            for (const auto& c : r.controllers)
                controllers.push_back ({ c.cc, c.lo, c.hi });

            v.velocityCurve = velocityCurvePlace (r.velocityCurve);
            v.firstModulation = (std::uint32_t) modulations.size();
            for (const auto& m : r.modulations)
                if (std::abs (m.depth) > 0.0f)
                    modulations.push_back ({ (std::int32_t) m.target, m.cc, m.depth, curvePlace (m.curve) });
            v.numModulations = (std::uint32_t) modulations.size() - v.firstModulation;
            regions.push_back (v);

            if (r.trigger == Trigger::release)
                for (int k = r.loKey; k <= r.hiKey; ++k)
                    view.releaseKeys[k] = 1;
        }

        for (int k = 0; k < 128; ++k)
        {
            view.initialControllers[k] = instrument->initialControllers[(size_t) k];
            view.switchKeys[k] = instrument->isSwitchKey (k) ? 1 : 0;
        }
        view.initialSwitch = instrument->initialSwitch();
    }

    view.regions = regions.data();
    view.numRegions = regions.size();
    view.controllers = controllers.data();
    view.numControllers = controllers.size();
    view.modulations = modulations.data();
    view.numModulations = modulations.size();
    view.curves = curves.data();
    view.numCurves = curves.size();
}

} // namespace carve::kernels::sfz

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

    // How long a voice cut short (a choke group, a stolen voice, a new
    // source, a stop) takes to fade: long enough not to click.
    constexpr float cutSeconds = 0.006f;

    // The shortest release, so a note-off never clicks either.
    constexpr float minReleaseSeconds = 0.002f;

    constexpr int sustainController = 64;

    // How long a sounding voice takes to follow a control: a step in level
    // or pitch would click, and a run of controller steps would buzz.
    constexpr float rampSeconds = 0.005f;

    float percentOf (float value, float low, float high)  { return juce::jlimit (low, high, value) / 100.0f; }

    // A curve between its steps.
    float curveAt (const CurveTable& table, float value) noexcept
    {
        const auto x = juce::jlimit (0.0f, 127.0f, value);
        const auto index = juce::jmin (126, (int) x);
        return table[(size_t) index] + (x - (float) index) * (table[(size_t) index + 1] - table[(size_t) index]);
    }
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

//==============================================================================
void SfzKernel::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate > 0.0 ? spec.sampleRate : 44100.0;
    scratch.assign ((size_t) juce::jmax (spec.maxBlockSize, 512) * 2, 0.0f);

    source = shared.source.get();
    view = source != nullptr ? &source->view : nullptr;
    for (auto& v : voices)
        v = {};

    held.fill (false);
    numHeld = 0;
    roundRobin.fill (0);
    releaseRobin.fill (0);
    pedal = false;
    bend = 0.0f;
    previousNote = -1;
    controllerParameters.fill (unset);

    if (view != nullptr)
    {
        std::copy (std::begin (view->initialControllers), std::end (view->initialControllers), controllers.begin());
        currentSwitch = view->initialSwitch;
    }
    else
    {
        controllers.fill (0.0f);
        currentSwitch = -1;
    }

    shared.currentSwitch.store (currentSwitch, std::memory_order_relaxed);
}

void SfzKernel::takeSource() noexcept
{
    const auto& latest = shared.source.pickUpShared();
    if (latest == nullptr || (source != nullptr && latest->serial <= source->serial))
        return;

    // Every voice reads the old source's regions and samples: they go now.
    // Letting go of the old source here frees nothing (Exchange keeps it).
    for (auto& v : voices)
        v = {};

    source = latest;
    view = &source->view;
    // The new instrument's controllers, then the parameters' again.
    controllerParameters.fill (unset);
    std::copy (std::begin (view->initialControllers), std::end (view->initialControllers), controllers.begin());
    currentSwitch = view->initialSwitch;
    shared.currentSwitch.store (currentSwitch, std::memory_order_relaxed);
}

float SfzKernel::nextRandom() noexcept
{
    randomState ^= randomState << 13;
    randomState ^= randomState >> 17;
    randomState ^= randomState << 5;
    return (float) (randomState >> 8) * (1.0f / 16777216.0f);
}

//==============================================================================
bool SfzKernel::meetsConditions (const RegionView& r, int note, int velocity) const noexcept
{
    if (note < r.loKey || note > r.hiKey || velocity < r.loVel || velocity > r.hiVel)
        return false;

    if (r.swLast >= 0 && r.swLast != currentSwitch)
        return false;
    if (r.swDown >= 0 && ! held[(size_t) r.swDown])
        return false;
    if (r.swUp >= 0 && held[(size_t) r.swUp])
        return false;
    if (r.swPrevious >= 0 && r.swPrevious != previousNote)
        return false;

    for (std::uint32_t i = 0; i < r.numControllers; ++i)
    {
        const auto& c = view->controllers[r.firstController + i];
        // Whole steps, so that no value falls between two ranges.
        const auto value = (int) controllers[(size_t) c.cc];
        if (value < c.lo || value > c.hi)
            return false;
    }

    return true;
}

void SfzKernel::startRegions (int note, int velocity, bool releaseTrigger) noexcept
{
    // One draw and one round-robin turn per note, shared by every region it
    // starts, so layers stay together.
    const auto draw = nextRandom();
    auto& robin = releaseTrigger ? releaseRobin : roundRobin;
    const auto turn = robin[(size_t) note]++;
    const bool othersHeld = numHeld - (held[(size_t) note] ? 1 : 0) > 0;

    // Every region, in the file's order: a library has a few thousand at
    // most, and a key's are a handful of comparisons each.
    for (size_t i = 0; i < view->numRegions; ++i)
    {
        const auto& r = view->regions[i];

        if ((r.trigger == (std::int32_t) Trigger::release) != releaseTrigger)
            continue;
        if (! meetsConditions (r, note, velocity))
            continue;
        if (draw < r.loRand || draw >= r.hiRand)
            continue;
        if (r.seqLength > 1 && (int) (turn % (std::uint32_t) r.seqLength) != r.seqPosition - 1)
            continue;
        if (r.trigger == (std::int32_t) Trigger::first && othersHeld)
            continue;
        if (r.trigger == (std::int32_t) Trigger::legato && ! othersHeld)
            continue;

        startVoice (r, note, velocity, releaseTrigger);
    }
}

void SfzKernel::noteOn (int note, int velocity) noexcept
{
    if (view == nullptr)
        return;

    if (view->switchKeys[note] != 0)
    {
        currentSwitch = note;
        shared.currentSwitch.store (note, std::memory_order_relaxed);
    }

    if (! held[(size_t) note])
        ++numHeld;
    held[(size_t) note] = true;
    heldVelocity[(size_t) note] = velocity;

    startRegions (note, velocity, false);
    previousNote = note;
}

void SfzKernel::noteOff (int note) noexcept
{
    if (view == nullptr)
        return;

    const bool wasHeld = held[(size_t) note];
    if (wasHeld)
        --numHeld;
    held[(size_t) note] = false;

    for (auto& v : voices)
        if (v.active() && v.note == note && v.stage != Stage::release && ! v.oneShot)
        {
            if (pedal)
                v.sustained = true;
            else
                release (v);
        }

    if (wasHeld && view->releaseKeys[note] != 0)
        startRegions (note, heldVelocity[(size_t) note], true);
}

void SfzKernel::startVoice (const RegionView& r, int note, int velocity, bool releaseTrigger) noexcept
{
    // A choke group: what this region's group switches off goes first,
    // whether or not the region has a sound of its own (*silence has none).
    if (r.group != 0)
        for (auto& v : voices)
            if (v.active() && v.region->offBy == r.group)
            {
                if (v.region->offMode == (std::int32_t) OffMode::normal)
                    release (v);
                else
                    cut (v, cutSeconds);
            }

    if (r.left == nullptr || r.frames <= 0)
        return;

    // A free voice, or the one furthest gone: releasing before playing,
    // then the oldest.
    Voice* voice = nullptr;
    for (auto& v : voices)
        if (! v.active())
        {
            voice = &v;
            break;
        }

    if (voice == nullptr)
    {
        voice = &voices[0];
        for (auto& v : voices)
        {
            const bool vReleasing = v.stage == Stage::release, bestReleasing = voice->stage == Stage::release;
            if ((vReleasing && ! bestReleasing) || (vReleasing == bestReleasing && v.age < voice->age))
                voice = &v;
        }
    }

    const auto frames = r.frames;
    Voice v;
    v.region = &r;
    v.note = releaseTrigger ? -1 : note;
    v.key = note;
    v.velocity = velocity;
    v.age = nextAge++;
    v.position = (double) std::clamp<std::int64_t> (r.offset, 0, frames - 1);
    v.end = r.end >= 0 ? std::clamp<std::int64_t> (r.end + 1, 1, frames) : frames;

    const auto mode = (LoopMode) r.loopMode;
    const bool hasLoop = r.loopEnd > r.loopStart && r.loopStart >= 0 && r.loopEnd < frames;
    v.loops = hasLoop && (mode == LoopMode::loopContinuous || mode == LoopMode::loopSustain);
    v.loopStart = r.loopStart;
    v.loopEnd = hasLoop ? r.loopEnd + 1 : 0;
    v.oneShot = mode == LoopMode::oneShot || releaseTrigger;

    // Where the controls have it now, with nowhere to come from.
    aim (v);
    v.baseStep = v.toBaseStep;
    v.gainLeft = v.toLeft;
    v.gainRight = v.toRight;
    v.width = v.toWidth;
    updatePitch (v);

    v.delay = modulated (r, ModTarget::ampDelay, r.ampDelay);
    v.attack = modulated (r, ModTarget::ampAttack, r.ampAttack) + attackAdded;
    v.hold = modulated (r, ModTarget::ampHold, r.ampHold);
    v.decay = modulated (r, ModTarget::ampDecay, r.ampDecay);
    v.release = modulated (r, ModTarget::ampRelease, r.ampRelease);
    v.sustainLevel = juce::jlimit (0.0f, 1.0f, modulated (r, ModTarget::ampSustain, r.ampSustain) / 100.0f);
    enterStage (v, Stage::delay);
    *voice = v;
}

// `base` with what the region's controllers add to it.
float SfzKernel::modulated (const RegionView& r, ModTarget target, float base) const noexcept
{
    auto value = base;
    for (std::uint32_t i = 0; i < r.numModulations; ++i)
    {
        const auto& m = view->modulations[r.firstModulation + i];
        if (m.target == (std::int32_t) target)
            value += m.depth * curveAt (view->curves[m.curve], controllers[(size_t) m.cc]);
    }
    return value;
}

// The pitch, level and width the voice should have, from its region, its note
// and the controls as they are now.
void SfzKernel::aim (Voice& v) const noexcept
{
    const auto& r = *v.region;

    // Pitch: the key's distance from the centre, scaled by the key track,
    // with the fixed offsets, at the sample's own rate.
    // Ten octaves either way at most: past that no sample says anything.
    const auto written = (float) (v.key - r.keyCenter) * r.keyTrack + (float) r.transpose * 100.0f + r.tune;
    const auto cents = juce::jlimit (-12000.0f, 12000.0f, modulated (r, ModTarget::pitch, written) + tuneCents);
    v.toBaseStep = std::exp2 ((double) cents / 1200.0) * r.sampleRate / sampleRate;

    // Level: the region's, and the velocity's through amp_veltrack (on the
    // region's own curve, or the format's: the square of the velocity).
    const auto normal = (float) v.velocity / 127.0f;
    const auto track = percentOf (r.ampVelTrack, -100.0f, 100.0f);
    float curve;
    if (r.velocityCurve >= 0)
    {
        const auto at = view->curves[r.velocityCurve][(size_t) v.velocity];
        curve = track >= 0.0f ? at : 1.0f - at;
    }
    else
        curve = track >= 0.0f ? normal * normal : (1.0f - normal) * (1.0f - normal);
    auto velocityGain = 1.0f + std::abs (track) * (curve - 1.0f);
    // The Velocity knob: so many times the decibels.
    if (! juce::exactlyEqual (velocityAmount, 1.0f))
        velocityGain = std::pow (juce::jmax (0.0f, velocityGain), velocityAmount);

    // A controller on the amplitude multiplies it: two of them (a
    // microphone's fader and a layer's) must both be up to be heard.
    auto amplitude = r.amplitude;
    for (std::uint32_t i = 0; i < r.numModulations; ++i)
    {
        const auto& m = view->modulations[r.firstModulation + i];
        if (m.target == (std::int32_t) ModTarget::amplitude)
            amplitude *= juce::jmax (0.0f, m.depth * curveAt (view->curves[m.curve], controllers[(size_t) m.cc]) / 100.0f);
    }

    const auto volume = juce::jlimit (-144.0f, 48.0f, modulated (r, ModTarget::volume, r.volume));
    const auto gain = juce::Decibels::decibelsToGain (volume) * juce::jlimit (0.0f, 1000.0f, amplitude) / 100.0f * velocityGain;

    // Pan: a balance for a stereo sample, equal power for a mono one.
    const auto pan = percentOf (modulated (r, ModTarget::pan, r.pan), -100.0f, 100.0f);
    if (r.channels > 1)
    {
        v.toLeft = gain * juce::jmin (1.0f, 1.0f - pan);
        v.toRight = gain * juce::jmin (1.0f, 1.0f + pan);
    }
    else
    {
        const auto angle = (pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        v.toLeft = gain * std::cos (angle) * juce::MathConstants<float>::sqrt2;
        v.toRight = gain * std::sin (angle) * juce::MathConstants<float>::sqrt2;
    }

    v.toWidth = percentOf (modulated (r, ModTarget::width, r.width), -100.0f, 100.0f);
}

// A control moved under a sounding voice: it goes there over a moment, from
// wherever it is.
void SfzKernel::retarget (Voice& v) noexcept
{
    aim (v);
    v.rampLeft = juce::jmax (1, samplesFor (rampSeconds));
    const auto samples = (float) v.rampLeft;
    v.baseStepRate = (v.toBaseStep - v.baseStep) / (double) v.rampLeft;
    v.leftRate = (v.toLeft - v.gainLeft) / samples;
    v.rightRate = (v.toRight - v.gainRight) / samples;
    v.widthRate = (v.toWidth - v.width) / samples;
}

void SfzKernel::advanceRamp (Voice& v) const noexcept
{
    if (--v.rampLeft > 0)
    {
        v.baseStep += v.baseStepRate;
        v.gainLeft += v.leftRate;
        v.gainRight += v.rightRate;
        v.width += v.widthRate;
    }
    else
    {
        v.baseStep = v.toBaseStep;
        v.gainLeft = v.toLeft;
        v.gainRight = v.toRight;
        v.width = v.toWidth;
    }
    v.step = v.baseStep * v.bendFactor;
}

void SfzKernel::updatePitch (Voice& v) const noexcept
{
    const auto range = bend >= 0.0f ? v.region->bendUp : -v.region->bendDown;
    v.bendFactor = std::exp2 ((double) (bend * range) / 1200.0);
    v.step = v.baseStep * v.bendFactor;
}

void SfzKernel::setController (int cc, float value) noexcept
{
    const bool moved = ! juce::exactlyEqual (controllers[(size_t) cc], value);
    controllers[(size_t) cc] = value;

    if (cc == sustainController)
    {
        const bool down = value >= 64.0f;
        if (pedal && ! down)
            for (auto& v : voices)
                if (v.active() && v.sustained)
                {
                    v.sustained = false;
                    release (v);
                }
        pedal = down;
    }

    if (! moved || view == nullptr)
        return;

    for (auto& v : voices)
        if (v.active())
            for (std::uint32_t i = 0; i < v.region->numModulations; ++i)
                if (view->modulations[v.region->firstModulation + i].cc == cc)
                {
                    retarget (v);
                    break;
                }
}

void SfzKernel::applyParameters (std::span<const float> values) noexcept
{
    const auto valueOf = [&values] (size_t index, float otherwise) { return index < values.size() ? values[index] : otherwise; };

    levelGain = juce::Decibels::decibelsToGain (valueOf (level, 0.0f), -60.0f);
    attackAdded = juce::jlimit (0.0f, maxAddedSeconds, valueOf (attackKnob, 0.0f));
    releaseAmount = juce::jlimit (-100.0f, 100.0f, valueOf (releaseKnob, 0.0f));

    const auto newVelocity = juce::jlimit (0.0f, 200.0f, valueOf (velocityKnob, 100.0f)) / 100.0f;
    const auto newTune = juce::jlimit (-1200.0f, 1200.0f, valueOf (tuneKnob, 0.0f));
    if (! juce::exactlyEqual (newVelocity, velocityAmount) || ! juce::exactlyEqual (newTune, tuneCents))
    {
        velocityAmount = newVelocity;
        tuneCents = newTune;
        for (auto& v : voices)
            if (v.active())
                retarget (v);
    }

    // A controller's parameter speaks when it changes, so that a controller
    // message between two changes is heard; back at `unset` (an undo), the
    // controller goes back to where the instrument starts it.
    for (int cc = 0; cc < 128; ++cc)
    {
        const auto value = juce::jlimit (unset, 127.0f, valueOf (firstController + (size_t) cc, unset));
        if (juce::exactlyEqual (value, controllerParameters[(size_t) cc]))
            continue;
        controllerParameters[(size_t) cc] = value;
        setController (cc, value >= 0.0f ? value : view != nullptr ? view->initialControllers[cc] : 0.0f);
    }
}

//==============================================================================
int SfzKernel::samplesFor (float seconds) const noexcept
{
    // The parser keeps an envelope's times finite and within a day.
    return (int) std::clamp<double> (std::round ((double) seconds * sampleRate), 0.0, 2147483647.0);
}

void SfzKernel::enterStage (Voice& v, Stage stage) noexcept
{
    for (;;)
    {
        v.stage = stage;

        switch (stage)
        {
            case Stage::delay:
                v.level = 0.0f;
                v.rate = 0.0f;
                v.stageLeft = samplesFor (v.delay);
                if (v.stageLeft > 0)
                    return;
                stage = Stage::attack;
                continue;

            case Stage::attack:
                v.stageLeft = samplesFor (v.attack);
                if (v.stageLeft > 0)
                {
                    v.rate = (1.0f - v.level) / (float) v.stageLeft;
                    return;
                }
                v.level = 1.0f;
                stage = Stage::hold;
                continue;

            case Stage::hold:
                v.rate = 0.0f;
                v.stageLeft = samplesFor (v.hold);
                if (v.stageLeft > 0)
                    return;
                stage = Stage::decay;
                continue;

            case Stage::decay:
                v.stageLeft = samplesFor (v.decay);
                if (v.stageLeft > 0)
                {
                    v.rate = (v.sustainLevel - v.level) / (float) v.stageLeft;
                    return;
                }
                v.level = v.sustainLevel;
                stage = Stage::sustain;
                continue;

            case Stage::sustain:
                v.rate = 0.0f;
                v.stageLeft = 0;
                // A one-shot plays on to the end of its sample whatever its
                // sustain; one that has decayed to nothing is done.
                if (v.level <= 0.0f && ! v.oneShot)
                    v.stage = Stage::done;
                return;

            case Stage::release:
            {
                // The Release knob as it is now, not as the note began.
                const auto seconds = releaseAmount < 0.0f   ? v.release * (1.0f + releaseAmount / 100.0f)
                                     : releaseAmount > 0.0f ? v.release + addedRelease (releaseAmount)
                                                            : v.release;
                v.stageLeft = juce::jmax (1, samplesFor (juce::jmax (minReleaseSeconds, seconds)));
                v.rate = -v.level / (float) v.stageLeft;
                return;
            }

            case Stage::done:
                return;
        }
    }
}

void SfzKernel::release (Voice& v) noexcept
{
    if (v.active() && v.stage != Stage::release)
        enterStage (v, Stage::release);
}

void SfzKernel::cut (Voice& v, float seconds) noexcept
{
    if (! v.active())
        return;

    v.stage = Stage::release;
    v.stageLeft = juce::jmax (1, samplesFor (seconds));
    v.rate = -v.level / (float) v.stageLeft;
}

void SfzKernel::advanceEnvelope (Voice& v) noexcept
{
    if (v.stage == Stage::sustain || v.stage == Stage::done)
        return;

    v.level += v.rate;

    if (--v.stageLeft > 0)
        return;

    switch (v.stage)
    {
        case Stage::delay:    enterStage (v, Stage::attack); break;
        case Stage::attack:   v.level = 1.0f; enterStage (v, Stage::hold); break;
        case Stage::hold:     enterStage (v, Stage::decay); break;
        case Stage::decay:    v.level = v.sustainLevel; enterStage (v, Stage::sustain); break;
        case Stage::release:  v.level = 0.0f; v.stage = Stage::done; break;
        case Stage::sustain:
        case Stage::done:     break;
    }
}

//==============================================================================
void SfzKernel::handleMidi (const juce::MidiMessage& m) noexcept
{
    // Read as the port reads the bytes (carve-core's sfz.rs): a key or
    // controller number past 127 is taken modulo 128.
    if (m.isNoteOn())
        noteOn (m.getNoteNumber() & 127, juce::jlimit (1, 127, (int) m.getVelocity()));
    else if (m.isNoteOff())
        noteOff (m.getNoteNumber() & 127);
    else if (m.isAllSoundOff())
    {
        for (auto& v : voices)
            cut (v, cutSeconds);
        held.fill (false);
        numHeld = 0;
    }
    else if (m.isAllNotesOff())
    {
        for (int note = 0; note < 128; ++note)
            if (held[(size_t) note])
                noteOff (note);
    }
    else if (m.isPitchWheel())
    {
        bend = juce::jlimit (-1.0f, 1.0f, (float) (m.getPitchWheelValue() - 8192) / 8192.0f);
        for (auto& v : voices)
            if (v.active())
                updatePitch (v);
    }
    else if (m.isController())
        setController (m.getControllerNumber() & 127, (float) m.getControllerValue());
}

void SfzKernel::renderVoice (Voice& v, float* left, float* right, int numSamples) noexcept
{
    const auto* inLeft = v.region->left;
    const auto* inRight = v.region->right;

    // Loop while the note holds a loop_sustain region; after its note-off
    // it plays on through the loop's end.
    const bool looping = v.loops && (v.region->loopMode == (std::int32_t) LoopMode::loopContinuous || v.stage != Stage::release);

    for (int i = 0; i < numSamples; ++i)
    {
        if (! v.active())
            return;

        auto index = (std::int64_t) v.position;

        if (looping && index >= v.loopEnd)
        {
            v.position -= (double) (v.loopEnd - v.loopStart);
            index = (std::int64_t) v.position;
        }

        // The loop's last frame leads to its first, not to the one after it
        // in the file, where there may be none.
        const bool atSeam = looping && index + 1 == v.loopEnd && index < v.end;

        if (! atSeam && index + 1 >= v.end)
        {
            v.stage = Stage::done;
            return;
        }

        const auto next = atSeam ? v.loopStart : index + 1;

        const auto frac = (float) (v.position - (double) index);
        auto l = inLeft[index] + frac * (inLeft[next] - inLeft[index]);
        auto r = inRight[index] + frac * (inRight[next] - inRight[index]);

        if (! juce::exactlyEqual (v.width, 1.0f))
        {
            const auto middle = (l + r) * 0.5f, side = (l - r) * 0.5f * v.width;
            l = middle + side;
            r = middle - side;
        }

        left[i] += l * v.gainLeft * v.level;
        right[i] += r * v.gainRight * v.level;

        v.position += v.step;
        if (v.rampLeft > 0)
            advanceRamp (v);
        advanceEnvelope (v);
    }
}

void SfzKernel::render (float* left, float* right, int numSamples) noexcept
{
    for (auto& v : voices)
        if (v.active())
            renderVoice (v, left, right, numSamples);
}

void SfzKernel::process (const ProcessBlock& block) noexcept
{
    for (int c = 0; c < block.numChannels; ++c)
        std::fill (block.channels[c], block.channels[c] + block.numSamples, 0.0f);

    takeSource();

    if (block.numChannels <= 0 || block.numSamples <= 0)
        return;

    if (block.allNotesOff)
    {
        for (auto& v : voices)
            cut (v, cutSeconds);
        held.fill (false);
        numHeld = 0;
        pedal = false;
    }

    const auto maxChunk = (int) scratch.size() / 2;
    auto* left = scratch.data();
    auto* right = scratch.data() + maxChunk;

    applyParameters (block.parameters);

    // Plain loops rather than FloatVectorOperations, whose vector code may
    // fuse the multiply and add: the port must add the same bits.
    auto renderTo = [&] (int start, int count)
    {
        while (count > 0)
        {
            const auto chunk = juce::jmin (count, maxChunk);
            std::fill (left, left + chunk, 0.0f);
            std::fill (right, right + chunk, 0.0f);
            render (left, right, chunk);

            auto* outLeft = block.channels[0] + start;
            auto* outRight = block.numChannels > 1 ? block.channels[1] + start : outLeft;
            for (int i = 0; i < chunk; ++i)
                outLeft[i] += left[i] * levelGain;
            for (int i = 0; i < chunk; ++i)
                outRight[i] += right[i] * levelGain;

            start += chunk;
            count -= chunk;
        }
    };

    // Up to each event, then the event, so a note lands on its own sample.
    int pos = 0;
    for (const auto& m : block.midi)
    {
        const auto at = (int) std::clamp<double> (std::round (m.getTimeStamp() * sampleRate), 0.0, (double) block.numSamples);
        if (at > pos)
        {
            renderTo (pos, at - pos);
            pos = at;
        }
        handleMidi (m);
    }

    if (pos < block.numSamples)
        renderTo (pos, block.numSamples - pos);
}

} // namespace carve::kernels::sfz

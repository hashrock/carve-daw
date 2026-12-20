#include "SfzKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::kernels::sfz
{

const std::array<ParameterInfo, 1> SfzKernel::parameters {{
    { "level", "level", NEEDS_TRANS ("Level"), -60.0f, 12.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)               { return juce::String (v, 1) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
}};

namespace
{
    using namespace layout;

    constexpr Item sfzItems[] {
        section ("OUT", 0, true),
            knob (SfzKernel::level, "Level", Size::large),
    };

    // How long a voice cut short (a choke group, a stolen voice, a new
    // source, a stop) takes to fade: long enough not to click.
    constexpr float cutSeconds = 0.006f;

    // The shortest release, so a note-off never clicks either.
    constexpr float minReleaseSeconds = 0.002f;

    constexpr int sustainController = 64;
} // namespace

const layout::EditorLayout SfzKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = nullptr, .parameters = parameters, .items = sfzItems
};

//==============================================================================
void Source::index()
{
    for (auto& keys : attackRegions)
        keys.clear();
    for (auto& keys : releaseRegions)
        keys.clear();

    if (instrument == nullptr)
        return;

    for (size_t i = 0; i < instrument->regions.size(); ++i)
    {
        const auto& r = instrument->regions[i];
        auto& table = r.trigger == Trigger::release ? releaseRegions : attackRegions;
        for (int k = r.loKey; k <= r.hiKey; ++k)
            table[(size_t) k].push_back ((int) i);
    }
}

//==============================================================================
void SfzKernel::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate > 0.0 ? spec.sampleRate : 44100.0;
    scratch.assign ((size_t) juce::jmax (spec.maxBlockSize, 512) * 2, 0.0f);

    source = shared.source.get();
    for (auto& v : voices)
        v = {};

    held.reset();
    roundRobin.fill (0);
    releaseRobin.fill (0);
    pedal = false;
    bend = 0.0f;
    previousNote = -1;

    if (source != nullptr && source->instrument != nullptr)
    {
        controllers = source->instrument->initialControllers;
        currentSwitch = source->instrument->initialSwitch();
    }
    else
    {
        controllers.fill (0);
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
    if (source->instrument != nullptr)
    {
        controllers = source->instrument->initialControllers;
        currentSwitch = source->instrument->initialSwitch();
    }
    shared.currentSwitch.store (currentSwitch, std::memory_order_relaxed);
}

//==============================================================================
bool SfzKernel::meetsConditions (const Region& r, int note, int velocity) const noexcept
{
    if (! r.covers (note, velocity))
        return false;

    if (r.swLast >= 0 && r.swLast != currentSwitch)
        return false;
    if (r.swDown >= 0 && ! held[(size_t) r.swDown])
        return false;
    if (r.swUp >= 0 && held[(size_t) r.swUp])
        return false;
    if (r.swPrevious >= 0 && r.swPrevious != previousNote)
        return false;

    for (const auto& c : r.controllers)
        if (controllers[(size_t) c.cc] < c.lo || controllers[(size_t) c.cc] > c.hi)
            return false;

    return true;
}

void SfzKernel::startRegions (const std::vector<int>& candidates, int note, int velocity, bool releaseTrigger) noexcept
{
    const auto& regions = source->instrument->regions;

    // One draw and one round-robin turn per note, shared by every region it
    // starts, so layers stay together.
    const auto draw = random.nextFloat();
    auto& robin = releaseTrigger ? releaseRobin : roundRobin;
    const auto turn = robin[(size_t) note]++;
    const bool othersHeld = (held.count() - (held[(size_t) note] ? 1u : 0u)) > 0;

    for (const auto index : candidates)
    {
        const auto& r = regions[(size_t) index];

        if (! meetsConditions (r, note, velocity))
            continue;
        if (draw < r.loRand || draw >= r.hiRand)
            continue;
        if (r.seqLength > 1 && (int) (turn % (std::uint32_t) r.seqLength) != r.seqPosition - 1)
            continue;
        if (r.trigger == Trigger::first && othersHeld)
            continue;
        if (r.trigger == Trigger::legato && ! othersHeld)
            continue;

        startVoice (index, note, velocity, releaseTrigger);
    }
}

void SfzKernel::noteOn (int note, int velocity) noexcept
{
    const auto* instrument = source != nullptr ? source->instrument.get() : nullptr;
    if (instrument == nullptr)
        return;

    if (instrument->isSwitchKey (note))
    {
        currentSwitch = note;
        shared.currentSwitch.store (note, std::memory_order_relaxed);
    }

    held[(size_t) note] = true;
    heldVelocity[(size_t) note] = velocity;

    startRegions (source->attackRegions[(size_t) note], note, velocity, false);
    previousNote = note;
}

void SfzKernel::noteOff (int note) noexcept
{
    if (source == nullptr || source->instrument == nullptr)
        return;

    const bool wasHeld = held[(size_t) note];
    held[(size_t) note] = false;

    for (auto& v : voices)
        if (v.active() && v.note == note && v.stage != Stage::release && ! v.oneShot)
        {
            if (pedal)
                v.sustained = true;
            else
                release (v);
        }

    if (wasHeld && ! source->releaseRegions[(size_t) note].empty())
        startRegions (source->releaseRegions[(size_t) note], note, heldVelocity[(size_t) note], true);
}

void SfzKernel::startVoice (int regionIndex, int note, int velocity, bool releaseTrigger) noexcept
{
    const auto& r = source->instrument->regions[(size_t) regionIndex];
    const auto* audio = source->audio[(size_t) regionIndex].get();
    if (audio == nullptr || audio->buffer.getNumSamples() == 0)
        return;

    // A choke group: what this region's group switches off goes first.
    if (r.group != 0)
        for (auto& v : voices)
            if (v.active() && v.region != nullptr && v.region->offBy == r.group)
            {
                if (v.region->offMode == OffMode::normal)
                    release (v);
                else
                    cut (v, cutSeconds);
            }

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

    const auto frames = (juce::int64) audio->buffer.getNumSamples();
    Voice v;
    v.region = &r;
    v.audio = audio;
    v.note = releaseTrigger ? -1 : note;
    v.age = nextAge++;
    v.position = (double) juce::jlimit<juce::int64> (0, frames - 1, r.offset);
    v.end = r.end >= 0 ? juce::jlimit<juce::int64> (1, frames, r.end + 1) : frames;

    const auto mode = r.loopMode;
    const bool hasLoop = r.loopEnd > r.loopStart && r.loopStart >= 0 && r.loopEnd < frames;
    v.loops = hasLoop && (mode == LoopMode::loopContinuous || mode == LoopMode::loopSustain);
    v.loopStart = r.loopStart;
    v.loopEnd = hasLoop ? r.loopEnd + 1 : 0;
    v.oneShot = mode == LoopMode::oneShot || releaseTrigger;

    // Pitch: the key's distance from the centre, scaled by the key track,
    // with the fixed offsets, at the sample's own rate.
    // Ten octaves either way at most: past that no sample says anything.
    const auto cents = juce::jlimit (-12000.0f, 12000.0f,
                                     (float) (note - r.keyCenter) * r.keyTrack + (float) r.transpose * 100.0f + r.tune);
    v.baseStep = std::exp2 (cents / 1200.0) * audio->sampleRate / sampleRate;
    updatePitch (v);

    // Level: the region's, and the velocity's through amp_veltrack (the
    // format's default curve, the square of the velocity).
    const auto normal = (float) velocity / 127.0f;
    const auto track = juce::jlimit (-100.0f, 100.0f, r.ampVelTrack) / 100.0f;
    const auto curve = track >= 0.0f ? normal * normal : (1.0f - normal) * (1.0f - normal);
    const auto velocityGain = 1.0f + std::abs (track) * (curve - 1.0f);
    const auto gain = juce::Decibels::decibelsToGain (r.volume) * juce::jmax (0.0f, r.amplitude) / 100.0f * velocityGain;

    // Pan: a balance for a stereo sample, equal power for a mono one.
    const auto pan = juce::jlimit (-1.0f, 1.0f, r.pan / 100.0f);
    if (audio->buffer.getNumChannels() > 1)
    {
        v.gainLeft = gain * juce::jmin (1.0f, 1.0f - pan);
        v.gainRight = gain * juce::jmin (1.0f, 1.0f + pan);
    }
    else
    {
        const auto angle = (pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        v.gainLeft = gain * std::cos (angle) * juce::MathConstants<float>::sqrt2;
        v.gainRight = gain * std::sin (angle) * juce::MathConstants<float>::sqrt2;
    }

    v.sustainLevel = juce::jlimit (0.0f, 1.0f, r.amp.sustain / 100.0f);
    enterStage (v, Stage::delay);
    *voice = v;
}

void SfzKernel::updatePitch (Voice& v) const noexcept
{
    const auto range = bend >= 0.0f ? v.region->bendUp : -v.region->bendDown;
    v.step = v.baseStep * std::exp2 (bend * range / 1200.0);
}

//==============================================================================
void SfzKernel::enterStage (Voice& v, Stage stage) noexcept
{
    const auto& env = v.region->amp;
    const auto samples = [this] (float seconds) { return juce::jmax (0, (int) std::lround (seconds * sampleRate)); };

    for (;;)
    {
        v.stage = stage;

        switch (stage)
        {
            case Stage::delay:
                v.level = 0.0f;
                v.rate = 0.0f;
                v.stageLeft = samples (env.delay);
                if (v.stageLeft > 0)
                    return;
                stage = Stage::attack;
                continue;

            case Stage::attack:
                v.stageLeft = samples (env.attack);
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
                v.stageLeft = samples (env.hold);
                if (v.stageLeft > 0)
                    return;
                stage = Stage::decay;
                continue;

            case Stage::decay:
                v.stageLeft = samples (env.decay);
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
                v.stageLeft = juce::jmax (1, samples (juce::jmax (minReleaseSeconds, env.release)));
                v.rate = -v.level / (float) v.stageLeft;
                return;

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
    v.stageLeft = juce::jmax (1, (int) std::lround (seconds * sampleRate));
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
    if (m.isNoteOn())
        noteOn (m.getNoteNumber(), juce::jlimit (1, 127, (int) m.getVelocity()));
    else if (m.isNoteOff())
        noteOff (m.getNoteNumber());
    else if (m.isAllSoundOff())
    {
        for (auto& v : voices)
            cut (v, cutSeconds);
        held.reset();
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
    {
        const auto cc = m.getControllerNumber();
        const auto value = m.getControllerValue();
        controllers[(size_t) cc] = value;

        if (cc == sustainController)
        {
            const bool down = value >= 64;
            if (pedal && ! down)
                for (auto& v : voices)
                    if (v.active() && v.sustained)
                    {
                        v.sustained = false;
                        release (v);
                    }
            pedal = down;
        }
    }
}

void SfzKernel::renderVoice (Voice& v, float* left, float* right, int numSamples) noexcept
{
    const auto& buffer = v.audio->buffer;
    const auto* inLeft = buffer.getReadPointer (0);
    const auto* inRight = buffer.getReadPointer (buffer.getNumChannels() > 1 ? 1 : 0);

    // Loop while the note holds a loop_sustain region; after its note-off
    // it plays on through the loop's end.
    const bool looping = v.loops && (v.region->loopMode == LoopMode::loopContinuous || v.stage != Stage::release);

    for (int i = 0; i < numSamples; ++i)
    {
        if (! v.active())
            return;

        auto index = (juce::int64) v.position;

        if (looping && index >= v.loopEnd)
        {
            v.position -= (double) (v.loopEnd - v.loopStart);
            index = (juce::int64) v.position;
        }

        if (index + 1 >= v.end)
        {
            v.stage = Stage::done;
            return;
        }

        const auto frac = (float) (v.position - (double) index);
        const auto l = inLeft[index] + frac * (inLeft[index + 1] - inLeft[index]);
        const auto r = inRight[index] + frac * (inRight[index + 1] - inRight[index]);

        left[i] += l * v.gainLeft * v.level;
        right[i] += r * v.gainRight * v.level;

        v.position += v.step;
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
        juce::FloatVectorOperations::clear (block.channels[c], block.numSamples);

    takeSource();

    if (block.numChannels <= 0 || block.numSamples <= 0)
        return;

    if (block.allNotesOff)
    {
        for (auto& v : voices)
            cut (v, cutSeconds);
        held.reset();
        pedal = false;
    }

    const auto maxChunk = (int) scratch.size() / 2;
    auto* left = scratch.data();
    auto* right = scratch.data() + maxChunk;

    const auto target = juce::Decibels::decibelsToGain (block.parameters.empty() ? 0.0f : block.parameters[level], -60.0f);

    auto renderTo = [&] (int start, int count)
    {
        while (count > 0)
        {
            const auto chunk = juce::jmin (count, maxChunk);
            juce::FloatVectorOperations::clear (left, chunk);
            juce::FloatVectorOperations::clear (right, chunk);
            render (left, right, chunk);

            juce::FloatVectorOperations::addWithMultiply (block.channels[0] + start, left, levelGain, chunk);
            if (block.numChannels > 1)
                juce::FloatVectorOperations::addWithMultiply (block.channels[1] + start, right, levelGain, chunk);
            else
                juce::FloatVectorOperations::addWithMultiply (block.channels[0] + start, right, levelGain, chunk);

            start += chunk;
            count -= chunk;
        }
    };

    levelGain = target;

    // Up to each event, then the event, so a note lands on its own sample.
    int pos = 0;
    for (const auto& m : block.midi)
    {
        const auto at = juce::jlimit (0, block.numSamples, (int) std::lround (m.getTimeStamp() * sampleRate));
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

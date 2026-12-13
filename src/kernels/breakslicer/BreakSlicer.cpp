#include "BreakSlicer.h"

#include <cmath>

namespace carve::kernels::breakslicer
{

const std::array<ParameterInfo, 0> BreakSlicer::parameters {};

const layout::EditorLayout BreakSlicer::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "break", .parameters = parameters, .items = {}
};

namespace
{
    using Mode = BreakSlicer::Mode;

    // Long enough that a cut mid-wave doesn't click, short enough that a hit
    // keeps its snap.
    constexpr double attackSeconds = 0.0005;
    constexpr double releaseSeconds = 0.003;

    // How far apart a trigger and its note-on may arrive. They are written at
    // the same beat, but the engine does not promise the same sample -- a
    // block boundary can fall between them -- so they are paired within a
    // short window either way. Shorter than any roll's restarts, so a
    // trigger can never be taken by the next note of the same slice.
    constexpr double pairingWindowSeconds = 0.02;
}

void BreakSlicer::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    attackStep = (float) (1.0 / juce::jmax (1.0, attackSeconds * sampleRate));
    releaseStep = (float) (1.0 / juce::jmax (1.0, releaseSeconds * sampleRate));
}

void BreakSlicer::applyMode (Voice& voice, const PendingTrigger& trigger) noexcept
{
    const auto mode = trigger.mode;
    voice.mode = mode;
    voice.duration = trigger.seconds > 0.0 ? trigger.seconds * sampleRate : 0.0;
    voice.buzzFrom = trigger.buzzFrom;
    voice.buzzTo = trigger.buzzTo;
    voice.cycle = 0.0;
    voice.tuneRate = std::pow (2.0, trigger.tune / 12.0);

    // Backwards starts from the far end of the slice; everything else from
    // its cut.
    voice.position = mode == Mode::reverse ? juce::jmax (voice.start, voice.end - 1.0) : voice.start;

    // A tape stop coasts on past the next cut: slowing to a halt over a
    // whole note takes more tape than one slice holds, and stopping dead at
    // the cut would be a stop of a different kind.
    if (mode == Mode::tapeStop && program != nullptr && program->audio != nullptr)
        voice.end = (double) program->audio->buffer.getNumSamples();
}

void BreakSlicer::startSlice (int note, float velocity) noexcept
{
    const int slice = note - firstNote;
    const auto& starts = program->sliceStartFrames;

    if (slice < 0 || slice >= (int) starts.size() || program->audio == nullptr)
        return;

    // Choke whatever is sounding.
    releaseAll();

    // A free voice, or failing that the one furthest into its fade.
    Voice* chosen = &voices[0];

    for (auto& voice : voices)
    {
        if (! voice.active)
        {
            chosen = &voice;
            break;
        }

        if (voice.envelope < chosen->envelope)
            chosen = &voice;
    }

    auto& voice = *chosen;
    voice.active = true;
    voice.note = note;
    voice.slice = slice;
    voice.start = starts[(size_t) slice];
    voice.end = slice + 1 < (int) starts.size() ? starts[(size_t) slice + 1]
                                                : (double) program->audio->buffer.getNumSamples();
    voice.elapsed = 0.0;
    voice.gain = velocity;
    voice.envelope = 0.0f;
    voice.envelopeStep = attackStep;

    auto& trigger = pending[(size_t) note];
    applyMode (voice, trigger.set ? trigger : PendingTrigger {});
    trigger.set = false;
}

void BreakSlicer::handleTrigger (const juce::MidiMessage& m) noexcept
{
    const auto* data = m.getSysExData();

    const auto size = m.getSysExDataSize();

    if ((size != 9 && size != 13) || data[0] != sysexId[0] || data[1] != sysexId[1] || data[2] != sysexId[2])
        return;

    auto threeBytes = [data] (int at)
    {
        return ((data[at] & 0x7f) << 14) | ((data[at + 1] & 0x7f) << 7) | (data[at + 2] & 0x7f);
    };

    PendingTrigger trigger;
    trigger.set = true;
    trigger.mode = (Mode) juce::jlimit (0, 6, (int) data[3]);
    trigger.seconds = threeBytes (5) / 1000.0;
    trigger.tune = juce::jlimit (-maxTune, maxTune, (data[8] & 0x7f) - 64);

    // Gone from the modes since: such a trigger plays forward.
    if ((int) data[3] == 3)
        trigger.mode = Mode::forward;

    const int note = data[4] & 0x7f;

    if (trigger.mode == Mode::buzz)
    {
        if (size != 13)
            return;

        trigger.buzzTo = juce::MidiMessage::getMidiNoteInHertz (data[9] & 0x7f);
        trigger.buzzFrom = threeBytes (10) / 10.0;
    }

    // After its note-on: the voice it is for has only just started.
    for (auto& voice : voices)
        if (voice.active && voice.note == note && voice.elapsed < pairingWindowSeconds * sampleRate
             && voice.isHeld())
        {
            applyMode (voice, trigger);
            return;
        }

    trigger.age = 0.0;
    pending[(size_t) note] = trigger;
    anyPending = true;
}

void BreakSlicer::releaseNote (int note) noexcept
{
    for (auto& voice : voices)
        if (voice.active && voice.note == note && voice.isHeld())
            voice.envelopeStep = -releaseStep;
}

void BreakSlicer::releaseAll() noexcept
{
    for (auto& voice : voices)
        if (voice.active && voice.isHeld())
            voice.envelopeStep = -releaseStep;
}

void BreakSlicer::handleMidi (const juce::MidiMessage& m) noexcept
{
    if (m.isNoteOn())
        startSlice (m.getNoteNumber(), m.getFloatVelocity());
    else if (m.isNoteOff())
        releaseNote (m.getNoteNumber());
    else if (m.isSysEx())
        handleTrigger (m);
    else if (m.isAllNotesOff() || m.isAllSoundOff())
        releaseAll();
}

namespace
{
    // How fast a voice moves through its slice, as a multiple of normal
    // speed, `progress` of the way through its note (0..1).
    double speedFor (Mode mode, double progress)
    {
        switch (mode)
        {
            case Mode::reverse:
                return -1.0;

            case Mode::tapeStop:
                // The motor losing power: slowing all the way to nothing by
                // the note's end, faster at first, the way a platter coasts.
                return std::pow (juce::jmax (0.0, 1.0 - progress), 1.6);

            case Mode::fadeIn:
            case Mode::fadeOut:
            case Mode::buzz:
            case Mode::forward:
                break;
        }

        return 1.0;
    }

    // How loud a voice is, `progress` of the way through its note: a fade in
    // rises from silence to full over the note, a fade out falls the other
    // way; everything else is at full throughout.
    float fadeGainFor (Mode mode, double progress)
    {
        if (mode == Mode::fadeIn)
            return (float) progress;

        if (mode == Mode::fadeOut)
            return (float) (1.0 - progress);

        return 1.0f;
    }

    // A tape stop or a fade whose note length no trigger gave: what a
    // sixteenth at a breakbeat tempo lasts, give or take.
    constexpr double defaultEffectSeconds = 0.25;
}

void BreakSlicer::renderSegment (float* outL, float* outR, int numSamples) noexcept
{
    if (numSamples <= 0)
        return;

    // A trigger nothing has claimed for a moment was for a note that never
    // came; it must not wait for a later one.
    if (anyPending)
    {
        anyPending = false;

        for (auto& trigger : pending)
            if (trigger.set)
            {
                trigger.age += numSamples;
                trigger.set = trigger.age < pairingWindowSeconds * sampleRate;
                anyPending = anyPending || trigger.set;
            }
    }

    const auto& source = program->audio->buffer;
    const int sourceFrames = source.getNumSamples();
    const float* inL = source.getReadPointer (0);
    const float* inR = source.getReadPointer (1);

    const double step = program->audio->sampleRate / sampleRate * program->rate;

    for (auto& voice : voices)
    {
        if (! voice.active)
            continue;

        const double duration = voice.duration > 0.0 ? voice.duration : defaultEffectSeconds * sampleRate;

        for (int i = 0; i < numSamples; ++i)
        {
            const double progress = juce::jmin (1.0, voice.elapsed / duration);
            const double speed = speedFor (voice.mode, progress);
            const double move = step * speed * voice.tuneRate;

            // Fade out in time to reach silence at the slice's edge in the
            // direction of travel -- the next cut going forwards, this one
            // going backwards -- rather than being cut off there. A buzz
            // keeps going back to its head, so it fades only at its note's
            // end; a tape stop fades as it comes to rest.
            if (voice.isHeld())
            {
                const double fadeSamples = 1.0 / juce::jmax (1.0e-6, (double) releaseStep);
                bool fade = false;

                if (voice.mode == Mode::buzz)
                    fade = voice.elapsed >= duration - fadeSamples;
                else if (move > 0.0)
                    fade = voice.position + move * fadeSamples >= voice.end;
                else if (move < 0.0)
                    fade = voice.position + move * fadeSamples <= voice.start;

                if (voice.mode == Mode::tapeStop && progress >= 1.0 - 1.0e-3)
                    fade = true;

                if (fade)
                    voice.envelopeStep = -releaseStep;
            }

            voice.envelope += voice.envelopeStep;

            if (voice.envelope >= 1.0f)
            {
                voice.envelope = 1.0f;
                voice.envelopeStep = 0.0f;
            }

            const bool outside = voice.mode == Mode::buzz
                                    ? false
                                    : (voice.position >= voice.end || voice.position < voice.start);

            // A buzz is its slice's head over and over, `period` output
            // samples at a time, each restart faded in and out over a few
            // samples so the buzz is the slice's colour rather than a click
            // train. With a ramp the rate climbs from where it starts to
            // where it ends evenly in pitch, so a roll speeding up into a
            // note sounds like it is heading there.
            float grainGain = 1.0f;
            double period = 0.0;

            if (voice.mode == Mode::buzz)
            {
                const auto to = juce::jmax (1.0, voice.buzzTo);
                const auto from = voice.buzzFrom > 0.0 ? voice.buzzFrom : to;
                const auto rate = juce::jlimit (1.0, 4000.0, from * std::pow (to / from, progress));
                period = sampleRate / rate;

                const auto grainFade = juce::jmax (1.0, juce::jmin (32.0, period / 4.0));
                grainGain = (float) (juce::jmin (1.0, voice.cycle / grainFade)
                                       * juce::jmin (1.0, (period - voice.cycle) / grainFade));

                // A restart longer than the slice runs out of slice: the rest
                // of it is silence, not the next hit.
                if (voice.position >= voice.end - 1.0)
                    grainGain = 0.0f;
            }

            if (voice.envelope <= 0.0f || outside || voice.position >= sourceFrames - 1 || voice.position < 0.0)
            {
                voice.active = false;
                break;
            }

            const int index = (int) voice.position;
            const auto fraction = (float) (voice.position - index);
            const float gain = voice.envelope * voice.gain * fadeGainFor (voice.mode, progress) * grainGain;

            const float left = inL[index] + (inL[index + 1] - inL[index]) * fraction;
            const float right = inR[index] + (inR[index + 1] - inR[index]) * fraction;

            if (outR != nullptr)
            {
                outL[i] += left * gain;
                outR[i] += right * gain;
            }
            else
            {
                outL[i] += 0.5f * (left + right) * gain;
            }

            voice.position += move;
            voice.elapsed += 1.0;

            if (voice.mode == Mode::buzz)
            {
                voice.position = juce::jmin (voice.position, juce::jmax (voice.start, voice.end - 1.0));
                voice.cycle += 1.0;

                // Back to the head, keeping the fraction of a sample the
                // period overshot by: a restart rounded to whole samples
                // would wobble the pitch of any note whose period is not
                // a whole number of them.
                if (voice.cycle >= period)
                {
                    voice.cycle -= period;
                    voice.position = voice.start + voice.cycle * step * voice.tuneRate;
                }
            }

        }
    }
}

void BreakSlicer::process (const ProcessBlock& block) noexcept
{
    for (int c = 0; c < block.numChannels; ++c)
        std::fill_n (block.channels[c], block.numSamples, 0.0f);

    if (block.numChannels <= 0)
        return;

    // A new loop or new cuts: what was sounding was a slice of the old loop,
    // if the loop changed. The one being let go of is not the last copy (the
    // exchange keeps it), so nothing is freed here.
    if (const auto& latest = shared.program.pickUpShared(); latest != program)
    {
        if (program == nullptr || latest == nullptr || latest->audio != program->audio)
            for (auto& voice : voices)
                voice.active = false;

        program = latest;
    }

    if (program == nullptr || program->audio == nullptr)
        return;

    if (block.allNotesOff)
        for (auto& voice : voices)
            voice.active = false;

    float* left = block.channels[0];
    float* right = block.numChannels > 1 ? block.channels[1] : nullptr;

    // Up to each event, then the event, so a note lands on its own sample
    // rather than at the head of the block. Timestamps are seconds from the
    // start of the block.
    int pos = 0;

    for (const auto& m : block.midi)
    {
        const int at = juce::jlimit (0, block.numSamples, juce::roundToInt (m.getTimeStamp() * sampleRate));

        if (at > pos)
        {
            renderSegment (left + pos, right != nullptr ? right + pos : nullptr, at - pos);
            pos = at;
        }

        handleMidi (m);
    }

    if (pos < block.numSamples)
        renderSegment (left + pos, right != nullptr ? right + pos : nullptr, block.numSamples - pos);

    // The sounding slice for the editor: the one fading in or held, not the
    // ones choked.
    int slice = -1;
    double seconds = 0.0;

    for (const auto& voice : voices)
        if (voice.active && voice.envelopeStep >= 0.0f)
        {
            slice = voice.slice;
            seconds = voice.position / program->audio->sampleRate;
        }

    shared.playingSlice.store (slice, std::memory_order_relaxed);
    shared.playingSeconds.store (seconds, std::memory_order_relaxed);
}

} // namespace carve::kernels::breakslicer

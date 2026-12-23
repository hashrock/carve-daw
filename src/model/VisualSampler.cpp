#include "VisualSampler.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace carve::model
{

namespace
{
    // The stored spellings: what goes in the file, so never renamed. Kept in
    // enum order.
    const char* const effectKeys[]   = { "none", "shake", "bounce", "zoom", "flash", "spin", "strobe", "wobble" };
    const char* const intervalKeys[] = { "bar", "1/2", "1/4", "1/8" };
    const char* const playModeKeys[] = { "loop", "once", "pingpong" };
    const char* const rateKeys[]     = { "1/16", "1/8", "1/4", "8fps", "12fps", "source" };

    template <typename Enum, size_t n>
    Enum fromKey (const juce::var& stored, const char* const (&keys)[n], Enum fallback)
    {
        const auto text = stored.toString();

        for (size_t i = 0; i < n; ++i)
            if (text == keys[i])
                return (Enum) i;

        return fallback;
    }

    template <typename Enum, size_t n>
    void storeKey (juce::ValueTree& state, const juce::Identifier& id, Enum value, Enum fallback,
                   const char* const (&keys)[n], juce::UndoManager* um)
    {
        if (value == fallback)
            state.removeProperty (id, um);
        else
            state.setProperty (id, juce::String (keys[(size_t) value]), um);
    }

    void storeUnit (juce::ValueTree& state, const juce::Identifier& id, float value, float fallback,
                    juce::UndoManager* um)
    {
        value = juce::jlimit (0.0f, 1.0f, value);

        if (std::abs (value - fallback) < 1.0e-6f)
            state.removeProperty (id, um);
        else
            state.setProperty (id, value, um);
    }

    float readUnit (const juce::ValueTree& state, const juce::Identifier& id, float fallback)
    {
        return juce::jlimit (0.0f, 1.0f, (float) state.getProperty (id, fallback));
    }

    void sortHits (std::vector<VisualHit>& hits)
    {
        std::stable_sort (hits.begin(), hits.end(), [] (const VisualHit& x, const VisualHit& y)
        {
            return x.startBeat < y.startBeat;
        });
    }
}

juce::StringArray VisualLook::getEffectNames()
{
    return { "None", "Shake", "Bounce", "Zoom", "Flash", "Spin", "Strobe", "Wobble" };
}

juce::StringArray VisualLook::getIntervalNames()  { return { "1 bar", "1/2", "1/4", "1/8" }; }
juce::StringArray VisualLook::getPlayModeNames()  { return { "Loop", "Once", "Ping-pong" }; }
juce::StringArray VisualLook::getRateNames()      { return { "1/16", "1/8", "1/4", "8 fps", "12 fps", "GIF" }; }

VisualLook::Effect VisualLook::getEffect() const
{
    return fromKey (state[ids::visualEffect], effectKeys, Effect::none);
}

void VisualLook::setEffect (Effect e, juce::UndoManager* um)
{
    storeKey (state, ids::visualEffect, e, Effect::none, effectKeys, um);
}

VisualLook::Interval VisualLook::defaultIntervalOf (Effect e)
{
    return e == Effect::strobe ? Interval::eighth : Interval::quarter;
}

VisualLook::Interval VisualLook::getInterval() const
{
    return fromKey (state[ids::visualInterval], intervalKeys, defaultIntervalOf (getEffect()));
}

void VisualLook::setInterval (Interval i, juce::UndoManager* um)
{
    storeKey (state, ids::visualInterval, i, defaultIntervalOf (getEffect()), intervalKeys, um);
}

float VisualLook::getAmount() const            { return readUnit (state, ids::amount, defaultAmount); }
void VisualLook::setAmount (float a, juce::UndoManager* um)   { storeUnit (state, ids::amount, a, defaultAmount, um); }

float VisualLook::getOpacity() const           { return readUnit (state, ids::opacity, 1.0f); }
void VisualLook::setOpacity (float o, juce::UndoManager* um)  { storeUnit (state, ids::opacity, o, 1.0f, um); }

VisualLook::PlayMode VisualLook::getPlayMode() const
{
    return fromKey (state[ids::playMode], playModeKeys, PlayMode::loop);
}

void VisualLook::setPlayMode (PlayMode m, juce::UndoManager* um)
{
    storeKey (state, ids::playMode, m, PlayMode::loop, playModeKeys, um);
}

VisualLook::Rate VisualLook::getRate() const
{
    return fromKey (state[ids::rate], rateKeys, Rate::eighth);
}

void VisualLook::setRate (Rate r, juce::UndoManager* um)
{
    storeKey (state, ids::rate, r, Rate::eighth, rateKeys, um);
}

EffectRound effectRoundAt (const Song& song, double beat, VisualLook::Interval interval)
{
    // A frame on the beat can come out of the tempo map a hair before it,
    // which would be the end of the round before.
    constexpr double hair = 1.0e-6;
    beat = juce::jmax (0.0, beat) + hair;

    double before = 0.0;   // rounds in the stretches gone by

    // One stretch of the song in one signature: from its start to the next's.
    const auto within = [&] (double from, double until, TimeSignature sig) -> std::optional<EffectRound>
    {
        const auto bar = sig.getBeatsPerBar();
        const auto length = interval == VisualLook::Interval::bar    ? bar
                          : interval == VisualLook::Interval::half    ? 2.0
                          : interval == VisualLook::Interval::quarter ? 1.0 : 0.5;
        const auto roundsIn = [length] (double beats) { return std::ceil (beats / length - hair); };

        if (beat >= until)
        {
            const auto bars = std::floor ((until - from) / bar + hair);
            before += bars * roundsIn (bar) + juce::jmax (0.0, roundsIn (until - from - bars * bar));
            return std::nullopt;
        }

        const auto bars = std::floor ((beat - from) / bar);
        const auto barStart = from + bars * bar;
        const auto rounds = std::floor ((beat - barStart) / length);
        const auto start = barStart + rounds * length;
        const auto end = std::min ({ start + length, barStart + bar, until });

        return EffectRound { before + bars * roundsIn (bar) + rounds,
                             juce::jlimit (0.0, 1.0, (beat - hair - start) / juce::jmax (hair, end - start)) };
    };

    double from = 0.0;
    TimeSignature sig;   // 4/4 until the first change

    for (const auto& change : song.getTimeSigChanges())
    {
        if (const auto at = change.getStartBeat(); at > from)
        {
            if (const auto found = within (from, at, sig))
                return *found;

            from = at;
        }

        sig = change.getSignature();
    }

    return within (from, std::numeric_limits<double>::infinity(), sig).value_or (EffectRound {});
}

std::vector<VisualHit> getVisualHits (const Song& song, const Generator& generator)
{
    std::vector<VisualHit> hits;

    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (clip.getGeneratorId() == generator.getId())
            hits.push_back ({ VisualLook (clip.state), clip.getStart(), clip.getEnd() });

    sortHits (hits);
    return hits;
}

std::vector<VisualHit> getShownVisualHits (const std::vector<VisualHit>& hits, double beat)
{
    std::vector<VisualHit> shown;

    for (const auto& hit : hits)
    {
        if (hit.startBeat > beat)
            break;

        if (beat < hit.endBeat)
            shown.push_back (hit);
    }

    return shown;
}

PictureSlot findPictureSlot (const Song& song, const Generator& generator, double beat)
{
    const auto barBeats = song.getTimeSigAt (beat).getBeatsPerBar();
    auto start = std::floor (juce::jmax (0.0, beat) / barBeats) * barBeats;

    auto taken = [&] (double from)
    {
        for (const auto& clip : song.getPlaylist().getVisualClips())
            if (clip.getGeneratorId() == generator.getId()
                 && clip.getStart() < from + barBeats - 1.0e-6 && clip.getEnd() > from + 1.0e-6)
                return true;

        return false;
    };

    while (taken (start))
        start += barBeats;

    return { start, barBeats };
}

} // namespace carve::model

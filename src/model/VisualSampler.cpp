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

    const char* const tintKeys[]     = { "auto", "white", "pink", "orange", "yellow", "green", "cyan", "violet" };
    const char* const styleKeys[]    = { "bars", "mirror", "line" };
    const char* const alignKeys[]    = { "left", "centre", "right" };
    const char* const fitKeys[]      = { "whole", "fill" };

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

juce::StringArray VisualLook::getTintNames()      { return { "Auto", "White", "Pink", "Orange", "Yellow", "Green", "Cyan", "Violet" }; }
// "Bar", not "Bars": that is the word for bars of music, which reads otherwise in Japanese.
juce::StringArray VisualLook::getStyleNames()     { return { "Bar", "Mirror", "Line" }; }
juce::StringArray VisualLook::getAlignNames()     { return { "Left", "Centre", "Right" }; }
juce::StringArray VisualLook::getFitNames()       { return { "Whole", "Fill the Frame" }; }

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

VisualLook::Place VisualLook::defaultPlaceOf (VisualContent content, Song::VideoShape shape)
{
    const bool upright = shape == Song::VideoShape::portrait;

    switch (content)
    {
        case VisualContent::pianoRoll:  return upright ? Place { 0.47f, 0.4f } : Place { 0.5f, 0.5f };
        case VisualContent::spectrum:   return upright ? Place { 0.74f, 0.1f } : Place { 0.86f, 0.18f };
        case VisualContent::text:       return upright ? Place { 0.2f, 0.06f } : Place { 0.14f, 0.1f };
        case VisualContent::none:
        case VisualContent::colour:
        case VisualContent::portrait:
        case VisualContent::pictures:   break;
    }

    return {};
}

VisualLook::Place VisualLook::getPlace (VisualContent content, Song::VideoShape shape) const
{
    const auto usual = defaultPlaceOf (content, shape);
    return { readUnit (state, ids::visualPosition, usual.position),
             juce::jmax (minSize, readUnit (state, ids::visualSize, usual.size)) };
}

// Stored whatever they are: what they would be left out for depends on the
// frame's shape, which can change under them.
void VisualLook::setPosition (float p, juce::UndoManager* um)  { state.setProperty (ids::visualPosition, juce::jlimit (0.0f, 1.0f, p), um); }
void VisualLook::setSize (float s, juce::UndoManager* um)      { state.setProperty (ids::visualSize, juce::jlimit (minSize, 1.0f, s), um); }

VisualLook::Tint VisualLook::getTint() const    { return fromKey (state[ids::visualTint], tintKeys, Tint::automatic); }
void VisualLook::setTint (Tint t, juce::UndoManager* um)    { storeKey (state, ids::visualTint, t, Tint::automatic, tintKeys, um); }

VisualLook::Style VisualLook::getStyle() const  { return fromKey (state[ids::visualStyle], styleKeys, Style::bars); }
void VisualLook::setStyle (Style s, juce::UndoManager* um)  { storeKey (state, ids::visualStyle, s, Style::bars, styleKeys, um); }

VisualLook::Align VisualLook::getAlign() const  { return fromKey (state[ids::visualAlign], alignKeys, Align::centre); }
void VisualLook::setAlign (Align a, juce::UndoManager* um)  { storeKey (state, ids::visualAlign, a, Align::centre, alignKeys, um); }

VisualLook::Fit VisualLook::getFit() const      { return fromKey (state[ids::visualFit], fitKeys, Fit::whole); }
void VisualLook::setFit (Fit f, juce::UndoManager* um)      { storeKey (state, ids::visualFit, f, Fit::whole, fitKeys, um); }

VisualLook::Portrait VisualLook::getPortrait() const
{
    return { state[ids::portraitHash].toString(), state[ids::portraitPath].toString(), state[ids::portraitFile].toString(),
             state[ids::portraitName].toString(), (juce::int64) state[ids::portraitBytes] };
}

void VisualLook::setPortrait (const Portrait& p, juce::UndoManager* um)
{
    if (p == getPortrait())
        return;

    if (p.isEmpty())
    {
        for (const auto& id : { ids::portraitHash, ids::portraitPath, ids::portraitFile, ids::portraitName, ids::portraitBytes })
            state.removeProperty (id, um);

        return;
    }

    state.setProperty (ids::portraitHash, p.hash, um);
    state.setProperty (ids::portraitPath, p.path, um);
    state.setProperty (ids::portraitFile, p.fileName, um);
    state.setProperty (ids::portraitName, p.name, um);
    state.setProperty (ids::portraitBytes, p.bytes, um);
}

float VisualLook::getPortraitSize() const
{
    return juce::jlimit (smallestPortrait, largestPortrait, (float) state.getProperty (ids::visualSize, defaultPortraitSize));
}

void VisualLook::setPortraitSize (float size, juce::UndoManager* um)
{
    state.setProperty (ids::visualSize, juce::jlimit (smallestPortrait, largestPortrait, size), um);
}

float VisualLook::getAcross() const                               { return readUnit (state, ids::visualAcross, 0.5f); }
void VisualLook::setAcross (float a, juce::UndoManager* um)       { storeUnit (state, ids::visualAcross, a, 0.5f, um); }

float VisualLook::getDown() const                                 { return readUnit (state, ids::visualPosition, 0.5f); }
void VisualLook::setDown (float d, juce::UndoManager* um)         { storeUnit (state, ids::visualPosition, d, 0.5f, um); }

void VisualLook::setShowsLyrics (bool shows, juce::UndoManager* um)
{
    if (shows)
        state.removeProperty (ids::visualLyrics, um);
    else
        state.setProperty (ids::visualLyrics, false, um);
}

std::uint32_t VisualLook::getColour() const
{
    const auto stored = state[ids::visualColour].toString();
    return stored.isEmpty() ? defaultColour : (std::uint32_t) stored.getHexValue32() | 0xff000000u;
}

void VisualLook::setColour (std::uint32_t argb, juce::UndoManager* um)
{
    state.setProperty (ids::visualColour, juce::String::toHexString ((juce::int64) (argb | 0xff000000u)), um);
}

void VisualLook::setSourceId (const juce::String& id, juce::UndoManager* um)
{
    if (id.isEmpty())
        state.removeProperty (ids::visualSource, um);
    else
        state.setProperty (ids::visualSource, id, um);
}

void VisualLook::setBeats (int beats, juce::UndoManager* um)
{
    if (beats <= 0)
        state.removeProperty (ids::visualBeats, um);
    else
        state.setProperty (ids::visualBeats, juce::jmin (beats, maxBeats), um);
}

void VisualLook::setText (const juce::String& text, juce::UndoManager* um)  { state.setProperty (ids::visualText, text, um); }

void VisualLook::setFont (const juce::String& name, juce::UndoManager* um)
{
    if (name.isEmpty())
        state.removeProperty (ids::visualFont, um);
    else
        state.setProperty (ids::visualFont, name, um);
}

void VisualLook::setWeight (int weight, juce::UndoManager* um)
{
    if (weight == defaultWeight)
        state.removeProperty (ids::visualWeight, um);
    else
        state.setProperty (ids::visualWeight, juce::jlimit (lightestWeight, heaviestWeight, weight), um);
}

float VisualLook::getOutline() const                              { return readUnit (state, ids::visualOutline, defaultOutline); }
void VisualLook::setOutline (float o, juce::UndoManager* um)      { storeUnit (state, ids::visualOutline, o, defaultOutline, um); }

float VisualLook::getShadow() const                               { return readUnit (state, ids::visualShadow, defaultShadow); }
void VisualLook::setShadow (float s, juce::UndoManager* um)       { storeUnit (state, ids::visualShadow, s, defaultShadow, um); }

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

bool outlastsSong (const Generator& generator)
{
    return generator.state.hasProperty (ids::quickVideo);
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

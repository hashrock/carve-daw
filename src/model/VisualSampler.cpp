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
        std::stable_sort (hits.begin(), hits.end(), [] (const VisualHit& a, const VisualHit& b)
        {
            if (a.startBeat < b.startBeat) return true;
            if (b.startBeat < a.startBeat) return false;

            return a.note < b.note;
        });
    }
}

juce::StringArray VisualPad::getEffectNames()
{
    return { "None", "Shake", "Bounce", "Zoom", "Flash", "Spin", "Strobe", "Wobble" };
}

juce::StringArray VisualPad::getPlayModeNames()  { return { "Loop", "Once", "Ping-pong" }; }
juce::StringArray VisualPad::getRateNames()      { return { "1/16", "1/8", "1/4", "8 fps", "12 fps", "GIF" }; }

VisualPad::Effect VisualPad::getEffect() const
{
    return fromKey (state[ids::visualEffect], effectKeys, Effect::none);
}

void VisualPad::setEffect (Effect e, juce::UndoManager* um)
{
    storeKey (state, ids::visualEffect, e, Effect::none, effectKeys, um);
}

float VisualPad::getAmount() const            { return readUnit (state, ids::amount, defaultAmount); }
void VisualPad::setAmount (float a, juce::UndoManager* um)   { storeUnit (state, ids::amount, a, defaultAmount, um); }

float VisualPad::getOpacity() const           { return readUnit (state, ids::opacity, 1.0f); }
void VisualPad::setOpacity (float o, juce::UndoManager* um)  { storeUnit (state, ids::opacity, o, 1.0f, um); }

VisualPad::PlayMode VisualPad::getPlayMode() const
{
    return fromKey (state[ids::playMode], playModeKeys, PlayMode::loop);
}

void VisualPad::setPlayMode (PlayMode m, juce::UndoManager* um)
{
    storeKey (state, ids::playMode, m, PlayMode::loop, playModeKeys, um);
}

VisualPad::Rate VisualPad::getRate() const
{
    return fromKey (state[ids::rate], rateKeys, Rate::eighth);
}

void VisualPad::setRate (Rate r, juce::UndoManager* um)
{
    storeKey (state, ids::rate, r, Rate::eighth, rateKeys, um);
}

std::vector<VisualHit> getVisualHits (const Song& song, const Generator& generator)
{
    std::vector<VisualHit> hits;

    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (clip.getGeneratorId() == generator.getId())
            hits.push_back ({ clip.getNote(), clip.getStart(), clip.getEnd() });

    sortHits (hits);
    return hits;
}

std::vector<VisualPad> getVisualPads (const Generator& generator)
{
    std::vector<VisualPad> pads;

    for (const auto& sound : generator.getSounds())
        if (sound.getMinNote() == sound.getMaxNote())
            pads.emplace_back (sound.state);

    return pads;
}

std::optional<int> getCurrentPadNote (const Generator& generator)
{
    const auto pads = getVisualPads (generator);

    if (pads.empty())
        return std::nullopt;

    if (generator.state.hasProperty (ids::currentPad))
        if (const auto pad = findVisualPad (pads, generator.state[ids::currentPad]))
            return pad->getNote();

    // The lowest note, which is the first pad of the grid.
    return std::min_element (pads.begin(), pads.end(),
                             [] (const VisualPad& a, const VisualPad& b) { return a.getNote() < b.getNote(); })
        ->getNote();
}

void setCurrentPadNote (Generator& generator, int note)
{
    generator.state.setProperty (ids::currentPad, note, nullptr);
}

std::optional<VisualPad> findVisualPad (const std::vector<VisualPad>& pads, int note)
{
    for (const auto& pad : pads)
        if (pad.getNote() == note)
            return pad;

    return std::nullopt;
}

std::vector<VisualHit> getShownVisualHits (const std::vector<VisualHit>& hits, double beat,
                                           const std::vector<VisualPad>& pads)
{
    std::vector<VisualHit> shown;

    for (const auto& hit : hits)
    {
        if (hit.startBeat > beat)
            break;

        if (beat < hit.endBeat && findVisualPad (pads, hit.note))
            shown.push_back (hit);
    }

    return shown;
}

} // namespace carve::model

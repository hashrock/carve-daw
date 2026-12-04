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

    void addPatternHits (std::vector<VisualHit>& hits, const Pattern& pattern, double patternLength,
                         double clipStart, double clipLength, int transpose)
    {
        // As the sync places them (wantedNotesFor): repeated to fill the
        // placement, cut off at its end, with the same cap on repeats.
        constexpr int maxRepeats = 512;
        const auto notes = pattern.getNotes();

        for (int repeat = 0; repeat < maxRepeats; ++repeat)
        {
            const auto offset = repeat * patternLength;

            if (offset >= clipLength - 1.0e-9)
                break;

            for (const auto& note : notes)
            {
                const auto start = offset + note.getStart();

                if (start >= clipLength - 1.0e-9)
                    continue;

                const auto length = std::min (note.getLength(), clipLength - start);
                hits.push_back ({ Note::clampPitch (note.getPitch() + transpose),
                                  clipStart + start, clipStart + start + length, note.getVelocity() });
            }
        }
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

bool VisualPad::isOneShot() const             { return state.getProperty (ids::oneShot, false); }

void VisualPad::setOneShot (bool oneShot, juce::UndoManager* um)
{
    if (oneShot) state.setProperty (ids::oneShot, true, um);
    else         state.removeProperty (ids::oneShot, um);
}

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

    for (const auto& placement : song.getPlaylist().getClips())
    {
        if (placement.getGeneratorId() != generator.getId())
            continue;

        const auto pattern = generator.findPattern (placement.getPatternId());

        if (! pattern)
            continue;

        const auto patternLength = pattern->getLengthBeats();
        const auto clipLength = placement.getLength (patternLength);

        if (patternLength <= 0.0 || clipLength <= 0.0)
            continue;

        addPatternHits (hits, *pattern, patternLength, placement.getStart(), clipLength, placement.getTranspose());
    }

    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (clip.getGeneratorId() == generator.getId())
            hits.push_back ({ clip.getNote(), clip.getStart(), clip.getEnd(), 100, true });

    sortHits (hits);
    return hits;
}

std::vector<VisualHit> getVisualHits (const Pattern& auditioned, double loopBeats)
{
    std::vector<VisualHit> hits;
    const auto length = auditioned.getLengthBeats();

    if (length > 0.0 && loopBeats > 0.0)
        addPatternHits (hits, auditioned, length, 0.0, loopBeats, 0);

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

    // Where the next hit on this generator starts, for each hit: what ends a
    // one-shot. Hits are sorted by start, so it is the first later start.
    for (size_t i = 0; i < hits.size(); ++i)
    {
        const auto& hit = hits[i];

        if (hit.startBeat > beat)
            break;

        const auto pad = findVisualPad (pads, hit.note);

        if (! pad)
            continue;

        double end = hit.endBeat;

        if (pad->isOneShot() && ! hit.placed)
        {
            end = std::numeric_limits<double>::infinity();

            for (size_t j = i + 1; j < hits.size(); ++j)
                if (hits[j].startBeat > hit.startBeat)
                {
                    end = hits[j].startBeat;
                    break;
                }
        }

        if (beat < end)
            shown.push_back (hit);
    }

    return shown;
}

} // namespace carve::model

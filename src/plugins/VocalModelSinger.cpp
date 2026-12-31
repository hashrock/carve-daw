#include "VocalModelSinger.h"
#include "InstrumentData.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace vocal = voice::vocal;

namespace
{
    // A part no longer in the song keeps its ids this long, so an undo straight
    // after an edit gets the same ones back and the clips need no rewrite.
    constexpr double keepUnwantedMs = 20000.0;

    // A replaced plan is freed only after this long: the audio thread reads a
    // plan for as long as one trigger takes to copy it.
    constexpr double retireGraceMs = 5000.0;

    double nowMs()  { return juce::Time::getMillisecondCounterHiRes(); }

    std::string lyricText (const juce::String& lyric)
    {
        return lyric.trim().toStdString();
    }
}

VocalModelSinger::VocalModelSinger (std::shared_ptr<K::Shared> sharedToFill) : shared (std::move (sharedToFill))
{
    jassert (shared != nullptr);
    useEnglishDictionary();
    setLiveLyric ({});
    plannedCenter = currentCenter();
    plannedStrength = knob (K::strength);
    plannedSpeed = knob (K::speed);
    startTimer (250);
}

VocalModelSinger::~VocalModelSinger()
{
    stopTimer();
}

std::shared_ptr<VocalModelSinger> VocalModelSinger::forKey (const juce::String& key)
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (auto kept = LiveShared::findObject<VocalModelSinger> (key))
        return kept;

    auto made = std::make_shared<VocalModelSinger> (LiveShared::obtain<K> (key));
    LiveShared::addObject (key, made);
    return made;
}

double VocalModelSinger::currentCenter() const
{
    return vocal::centerFor ((double) knob (K::fold));
}

void VocalModelSinger::retire (std::shared_ptr<const Plan> plan)
{
    if (plan != nullptr)
        retired.emplace_back (std::move (plan), nowMs());
}

void VocalModelSinger::beginPreparing()
{
    ++generation;
}

std::vector<VocalModelSinger::Prepared> VocalModelSinger::preparePart (const juce::String& partKey,
                                                                        const std::vector<vocal::PartNote>& notes,
                                                                        const std::vector<vocal::Bend>& drawn)
{
    JUCE_ASSERT_MESSAGE_THREAD

    plannedCenter = currentCenter();
    plannedStrength = knob (K::strength);
    plannedSpeed = knob (K::speed);

    const auto planned = vocal::planPart (notes, plannedCenter, plannedStrength, plannedSpeed, english, drawn);
    auto& part = parts[partKey];
    const auto previousIds = part.ids;
    part.notes = notes;
    part.drawn = drawn;
    part.ids.assign (notes.size(), -1);
    part.generation = generation;

    std::vector<Prepared> result (notes.size());

    for (size_t i = 0; i < notes.size(); ++i)
    {
        if (planned[i].empty())
            continue;

        auto plan = std::make_shared<Plan>();
        plan->events = planned[i];

        // Relative to the note, and the trigger as far ahead as its first move.
        double earliest = 0.0;

        for (auto& e : plan->events)
        {
            e.t -= notes[i].start;
            earliest = std::min (earliest, e.t);
        }

        plan->leadSec = -earliest;
        plan->seal();

        const auto key = partKey + ":" + juce::String ((int) i);
        int id = -1;

        if (const auto it = idsByKey.find (key); it != idsByKey.end())
        {
            id = it->second;
        }
        else
        {
            for (int tries = 0; tries < maxPlans; ++tries)
            {
                const auto candidate = nextId;
                nextId = (nextId + 1) % maxPlans;

                if (slots.find (candidate) == slots.end())
                {
                    id = candidate;
                    break;
                }
            }

            if (id < 0)
                continue;

            idsByKey[key] = id;
        }

        auto& slot = slots[id];
        slot.key = key;
        slot.unwantedSinceMs = 0.0;
        retire (slot.plan);
        slot.plan = plan;
        getShared().table[(size_t) id].store (plan.get());

        part.ids[i] = id;
        result[i] = { id, plan->leadSec };
    }

    // Notes the part had and no longer has.
    const auto now = nowMs();

    for (auto id : previousIds)
        if (id >= 0 && std::find (part.ids.begin(), part.ids.end(), id) == part.ids.end())
            markUnwanted (id, now);

    return result;
}

void VocalModelSinger::markUnwanted (int id, double now)
{
    if (const auto it = slots.find (id); it != slots.end() && juce::exactlyEqual (it->second.unwantedSinceMs, 0.0))
        it->second.unwantedSinceMs = now;
}

void VocalModelSinger::endPreparing()
{
    const auto now = nowMs();

    for (auto& [key, part] : parts)
        if (part.generation != generation)
            for (auto id : part.ids)
                markUnwanted (id, now);
}

// The folds' size or the expression has moved since the notes were planned:
// plan every part again, keeping each note's id and where its trigger is.
void VocalModelSinger::replanAll()
{
    plannedCenter = currentCenter();
    plannedStrength = knob (K::strength);
    plannedSpeed = knob (K::speed);

    for (auto& [key, part] : parts)
    {
        const auto planned = vocal::planPart (part.notes, plannedCenter, plannedStrength, plannedSpeed, english, part.drawn);

        for (size_t i = 0; i < part.ids.size() && i < planned.size(); ++i)
        {
            const auto it = slots.find (part.ids[i]);

            if (it == slots.end() || it->second.plan == nullptr)
                continue;

            auto plan = std::make_shared<Plan>();
            plan->events = planned[i];
            plan->leadSec = it->second.plan->leadSec;   // the clip's trigger stays where it is

            for (auto& e : plan->events)
                e.t -= part.notes[i].start;
            plan->seal();

            retire (it->second.plan);
            it->second.plan = plan;
            getShared().table[(size_t) it->first].store (plan.get());
        }
    }
}

void VocalModelSinger::timerCallback()
{
    if (std::abs (currentCenter() - plannedCenter) > 1.0e-6
         || std::abs (knob (K::strength) - plannedStrength) > 1.0e-6
         || std::abs (knob (K::speed) - plannedSpeed) > 1.0e-6)
        replanAll();

    if (const auto lyric = state["liveLyric"].toString(); lyric != parsedLiveLyric)
        setLiveLyric (lyric);

    const auto now = nowMs();

    // Notes gone from the song for a while: their ids are free again.
    for (auto it = slots.begin(); it != slots.end();)
    {
        if (it->second.unwantedSinceMs > 0.0 && now - it->second.unwantedSinceMs > keepUnwantedMs)
        {
            getShared().table[(size_t) it->first].store (nullptr);
            retire (it->second.plan);
            idsByKey.erase (it->second.key);

            // The id may be handed out again: nothing else may refer to it.
            for (auto& [key, part] : parts)
                std::replace (part.ids.begin(), part.ids.end(), it->first, -1);

            it = slots.erase (it);
        }
        else
        {
            ++it;
        }
    }

    for (auto it = parts.begin(); it != parts.end();)
    {
        const bool gone = it->second.generation != generation
                           && std::none_of (it->second.ids.begin(), it->second.ids.end(),
                                            [] (int id) { return id >= 0; });
        it = gone ? parts.erase (it) : std::next (it);
    }

    retired.erase (std::remove_if (retired.begin(), retired.end(), [now] (const auto& r)
    {
        return now - r.second > retireGraceMs;
    }), retired.end());

    getShared().collectLiveLyrics (now);
}

//==============================================================================
// Live keys

void VocalModelSinger::setEnglish (bool isEnglish)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (english == isEnglish)
        return;

    english = isEnglish;
    setLiveLyric (state["liveLyric"].toString());
    replanAll();
}

void VocalModelSinger::setState (juce::ValueTree pluginState)
{
    JUCE_ASSERT_MESSAGE_THREAD
    state = std::move (pluginState);

    // The live lyric as the song has it now, rather than at the timer's next
    // look: the keys after a song is handed over sing it.
    if (const auto lyric = state["liveLyric"].toString(); lyric != parsedLiveLyric)
        setLiveLyric (lyric);
}

float VocalModelSinger::knob (size_t index) const
{
    const auto& p = K::parameters[index];
    return (float) state.getProperty (p.property, p.defaultValue);
}

void VocalModelSinger::setLiveLyric (const juce::String& lyric)
{
    parsedLiveLyric = lyric;
    auto moras = english ? vocal::parseEnglish (lyricText (lyric)) : vocal::parseLyrics (lyricText (lyric));

    getShared().setLiveLyric (moras, nowMs());
}

} // namespace carve::plugins

#include "VocalModelPlugin.h"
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

VocalModelPlugin::VocalModelPlugin (te::PluginCreationInfo info) : KernelPlugin (info)
{
    liveLyric.referTo (state, "liveLyric", getUndoManager(), {});
    englishValue.referTo (state, "english", nullptr, false);

    // The pronouncing dictionary, compiled in; read into a table the first
    // time an English word is looked up.
    useEnglishDictionary();

    setLiveLyric (liveLyric.get());
    plannedCenter = currentCenter();
    plannedStrength = strength->getCurrentValue();
    plannedSpeed = speed->getCurrentValue();

    // The breath and the expression are planned with the folds' size and the
    // expression knob as they were when a note was prepared; this notices
    // either moving, and plans the song again.
    startTimer (250);
}

VocalModelPlugin::~VocalModelPlugin()
{
    // Before the members go, as KernelPlugin's own call would be too late
    // for a listener that looks at this class.
    notifyListenersOfDeletion();
    stopTimer();
}

void VocalModelPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    te::copyPropertiesToCachedValues (v, englishValue);

    // Not through copyPropertiesToCachedValues: its String (var) cast is
    // ambiguous under MSVC, which stops the Windows build.
    if (auto p = v.getPropertyPointer (liveLyric.getPropertyID()))
        liveLyric = p->toString();
    else
        liveLyric.resetToDefault();

    KernelPlugin::restorePluginStateFromValueTree (v);
    setLiveLyric (liveLyric.get());
}

//==============================================================================
// Characters

std::vector<std::pair<juce::Identifier, double>> VocalModelPlugin::getCharacterSettings (int index)
{
    const auto& c = vocal::getCharacter (index);

    return { { "tractLength", c.tractLength }, { "fold", c.fold }, { "resonance", c.resonance },
             { "breath", c.breath }, { "press", c.press }, { "register", c.registerMix },
             { "jitter", c.jitter }, { "shimmer", c.shimmer }, { "throat", c.throat },
             { "pharynx", c.pharynx }, { "twang", c.twang }, { "nasal", c.nasal },
             { "clarity", c.clarity }, { "vibrato", c.vibrato }, { "vibratoRate", c.vibratoRate },
             { "drift", c.drift }, { "brightness", c.brightness }, { "body", c.body },
             { "ring", c.ring }, { "air", c.air } };
}

namespace
{
    te::AutomatableParameter* findParameter (te::Plugin& plugin, const juce::Identifier& id)
    {
        for (auto* parameter : plugin.getAutomatableParameters())
            if (parameter != nullptr && parameter->paramID == id.toString())
                return parameter;

        jassertfalse;   // a character names a knob this plugin does not have
        return nullptr;
    }
}

void VocalModelPlugin::applyCharacter (int index)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (auto um = getUndoManager())
        um->beginNewTransaction ("Character");

    for (const auto& [id, value] : getCharacterSettings (index))
    {
        if (auto* parameter = findParameter (*this, id))
        {
            parameter->parameterChangeGestureBegin();
            parameter->setParameter ((float) value, juce::sendNotification);
            parameter->parameterChangeGestureEnd();
        }
    }
}

int VocalModelPlugin::findCurrentCharacter() const
{
    auto& self = const_cast<VocalModelPlugin&> (*this);   // getAutomatableParameters is not const

    for (int i = 0; i < vocal::numCharacters; ++i)
    {
        const auto settings = getCharacterSettings (i);

        if (std::all_of (settings.begin(), settings.end(), [&self] (const auto& setting)
                         {
                             auto* parameter = findParameter (self, setting.first);
                             return parameter != nullptr
                                     && std::abs ((double) parameter->getCurrentValue() - setting.second) < 1.0e-3;
                         }))
            return i;
    }

    return -1;
}

//==============================================================================
// Preparing (message thread)

double VocalModelPlugin::currentCenter() const
{
    return vocal::centerFor ((double) fold->getCurrentValue());
}

void VocalModelPlugin::retire (std::shared_ptr<const Plan> plan)
{
    if (plan != nullptr)
        retired.emplace_back (std::move (plan), nowMs());
}

void VocalModelPlugin::beginPreparing()
{
    ++generation;
}

std::vector<VocalModelPlugin::Prepared> VocalModelPlugin::preparePart (const juce::String& partKey,
                                                                        const std::vector<vocal::PartNote>& notes)
{
    JUCE_ASSERT_MESSAGE_THREAD

    plannedCenter = currentCenter();
    plannedStrength = strength->getCurrentValue();
    plannedSpeed = speed->getCurrentValue();

    const auto planned = vocal::planPart (notes, plannedCenter, plannedStrength, plannedSpeed, isEnglish());
    auto& part = parts[partKey];
    const auto previousIds = part.ids;
    part.notes = notes;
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

void VocalModelPlugin::markUnwanted (int id, double now)
{
    if (const auto it = slots.find (id); it != slots.end() && juce::exactlyEqual (it->second.unwantedSinceMs, 0.0))
        it->second.unwantedSinceMs = now;
}

void VocalModelPlugin::endPreparing()
{
    const auto now = nowMs();

    for (auto& [key, part] : parts)
        if (part.generation != generation)
            for (auto id : part.ids)
                markUnwanted (id, now);
}

// The folds' size or the expression has moved since the notes were planned:
// plan every part again, keeping each note's id and where its trigger is.
void VocalModelPlugin::replanAll()
{
    plannedCenter = currentCenter();
    plannedStrength = strength->getCurrentValue();
    plannedSpeed = speed->getCurrentValue();

    for (auto& [key, part] : parts)
    {
        const auto planned = vocal::planPart (part.notes, plannedCenter, plannedStrength, plannedSpeed, isEnglish());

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

            retire (it->second.plan);
            it->second.plan = plan;
            getShared().table[(size_t) it->first].store (plan.get());
        }
    }
}

void VocalModelPlugin::timerCallback()
{
    if (std::abs (currentCenter() - plannedCenter) > 1.0e-6
         || std::abs (strength->getCurrentValue() - plannedStrength) > 1.0e-6
         || std::abs (speed->getCurrentValue() - plannedSpeed) > 1.0e-6)
        replanAll();

    if (liveLyric.get() != parsedLiveLyric)
        setLiveLyric (liveLyric.get());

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
}

//==============================================================================
// Live keys

void VocalModelPlugin::setEnglish (bool english)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (englishValue.get() == english)
        return;

    englishValue = english;
    setLiveLyric (liveLyric.get());
    replanAll();
}

void VocalModelPlugin::setLiveLyric (const juce::String& lyric)
{
    parsedLiveLyric = lyric;
    auto moras = isEnglish() ? vocal::parseEnglish (lyricText (lyric)) : vocal::parseLyrics (lyricText (lyric));

    auto& shared = getShared();
    const juce::SpinLock::ScopedLockType sl (shared.liveLock);
    shared.numLiveMoras = (int) std::min (moras.size(), shared.liveMoras.size());
    std::copy_n (moras.begin(), shared.numLiveMoras, shared.liveMoras.begin());
    shared.liveIndex = 0;
}

} // namespace carve::plugins

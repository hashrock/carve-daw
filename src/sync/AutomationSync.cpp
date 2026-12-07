#include "AutomationSync.h"

#include <map>

#include "EffectSync.h"
#include "InstrumentSync.h"

namespace carve::sync::detail
{

// Applies the model's automation lanes to the live plugins' curves.
//
// Points go through AutomatableParameter::getCurve() rather than into the
// state tree directly: the parameter binds its curve child at construction
// and would never notice a tree appended behind its back -- the API's
// addPoint parents the curve node and wakes the parameter's listeners.
//
// The model stores beats, because a curve in seconds detaches from the
// music at the first tempo change; the conversion happens here, and again
// whenever the tempo map changes.
void syncAutomation (const model::Song& song, te::Edit& edit,
                     const juce::Array<te::AudioTrack*>& tracks)
{
    struct WantedPoint { double seconds; float value, curve; };

    const auto generators = song.getSoundingGenerators();
    juce::ignoreUnused (edit);

    for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
    {
        const auto& generator = generators[(size_t) i];
        auto& track = *tracks[i];

        auto resolve = [&] (const model::AutomationLane& lane)
            -> std::pair<te::Plugin*, juce::String>
        {
            const auto target = lane.getTarget();

            if (target == model::AutomationLane::volumeTarget)
                return { track.getVolumePlugin(), "volume" };

            if (target == model::AutomationLane::panTarget)
                return { track.getVolumePlugin(), "pan" };

            if (target == model::AutomationLane::instrumentTarget)
                return { findInstrument (track), lane.getParam() };

            return { findEffectPlugin (track, target), lane.getParam() };
        };

        std::map<te::AutomatableParameter*, std::vector<WantedPoint>> wanted;

        for (const auto& lane : generator.getAutomationLanes())
        {
            auto [plugin, paramId] = resolve (lane);

            if (plugin == nullptr || paramId.isEmpty())
                continue;

            auto param = plugin->getAutomatableParameterByID (paramId);
            if (param == nullptr)
                continue;

            auto& points = wanted[param.get()];

            for (const auto& point : lane.getPoints())
                points.push_back ({ song.secondsFromBeats (point.getBeat()),
                                    point.getValue(), point.getCurve() });
        }

        // Every parameter automation can sit on: the fader pair, the
        // instrument's, and each insert effect's.
        std::vector<te::Plugin*> candidates;
        candidates.push_back (track.getVolumePlugin());
        candidates.push_back (findInstrument (track));

        for (auto plugin : track.pluginList.getPlugins())
            if (isEffect (*plugin))
                candidates.push_back (plugin);

        for (auto plugin : candidates)
        {
            if (plugin == nullptr)
                continue;

            for (auto param : plugin->getAutomatableParameters())
            {
                const auto found = wanted.find (param);
                const auto* points = found != wanted.end() ? &found->second : nullptr;
                auto& curve = param->getCurve();

                // Compare before rewriting: a curve rebuild per resync
                // would re-trigger the parameter machinery constantly.
                const auto matches = [&]
                {
                    const auto count = points != nullptr ? (int) points->size() : 0;

                    if (curve.getNumPoints() != count)
                        return false;

                    for (int n = 0; n < count; ++n)
                    {
                        const auto& want = (*points)[(size_t) n];

                        if (std::abs (curve.getPointTime (n).inSeconds() - want.seconds) > 1.0e-6
                             || std::abs (curve.getPointValue (n) - want.value) > 1.0e-6f
                             || std::abs (curve.getPointCurve (n) - want.curve) > 1.0e-6f)
                            return false;
                    }

                    return true;
                }();

                if (matches)
                    continue;

                curve.clear();

                if (points != nullptr)
                    for (const auto& want : *points)
                        curve.addPoint (te::TimePosition::fromSeconds (want.seconds),
                                        want.value, want.curve);

                // Curve edits arm the parameter through a 10ms timer,
                // which never fires without a message loop -- the CLI
                // renders long before it would. This is the synchronous
                // version of the same update.
                param->updateStream();
            }
        }
    }
}

// Applies the model's modifiers: one live LFOModifier per model MODIFIER,
// stamped with its id like effects are, its settings mirrored one to one,
// and its assignments reconciled through the parameter API -- assignments
// store the modifier's session-local itemID, so they are never captured
// and always rebuilt from the model.
void syncModifiers (const model::Song& song,
                    const juce::Array<te::AudioTrack*>& tracks)
{
    static const juce::Identifier modifierIdProperty ("carveModifierId");
    static const juce::Identifier lfoType ("LFO");

    const auto generators = song.getSoundingGenerators();

    for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
    {
        const auto& generator = generators[(size_t) i];
        auto& track = *tracks[i];
        auto* modifierList = track.getModifierList();

        if (modifierList == nullptr)
            continue;

        const auto modifiers = generator.getModifiers();

        auto findLive = [&] (const juce::String& id) -> te::Modifier*
        {
            for (auto m : modifierList->getModifiers())
                if (m->state.getProperty (modifierIdProperty).toString() == id)
                    return m;

            return nullptr;
        };

        // Copy: removal mutates the list. Anything the model no longer
        // wants goes, which also drops its assignments.
        for (auto live : modifierList->getModifiers())
        {
            const auto id = live->state.getProperty (modifierIdProperty).toString();
            const auto wanted = std::any_of (modifiers.begin(), modifiers.end(),
                                             [&id] (const model::GenModifier& m)
                                             { return m.getId() == id; });

            if (! wanted)
                live->remove();
        }

        for (const auto& modifier : modifiers)
        {
            if (modifier.getKind() != model::GenModifier::lfoKind)
                continue;   // the only kind so far

            auto* live = findLive (modifier.getId());

            if (live == nullptr)
            {
                juce::ValueTree v (lfoType);
                v.setProperty (modifierIdProperty, modifier.getId(), nullptr);

                if (auto inserted = modifierList->insertModifier (v, -1, nullptr))
                    live = inserted.get();
            }

            if (live == nullptr)
                continue;

            // Mirror the settings, compare-before-set. The property names
            // are tracktion's own, so this is a straight copy.
            auto mirror = [&] (const juce::Identifier& prop, const juce::var& value)
            {
                if (live->state.getProperty (prop) != value)
                    live->state.setProperty (prop, value, nullptr);
            };

            mirror (juce::Identifier ("rate"), modifier.getRate());
            mirror (juce::Identifier ("rateType"), modifier.getRateType());
            mirror (juce::Identifier ("depth"), modifier.getDepth());
            mirror (juce::Identifier ("wave"), modifier.getWave());
            mirror (juce::Identifier ("syncType"), modifier.getSyncType());
            mirror (juce::Identifier ("bipolar"), modifier.isBipolar());
            mirror (juce::Identifier ("phase"), modifier.getPhase());
            mirror (juce::Identifier ("offset"), modifier.getOffset());

            // The settings are exposed as AutomatableParameters attached
            // to those properties, and processing reads the parameter, not
            // the tree -- the same lesson the Distortion restore taught:
            // without this the LFO runs at its construction defaults.
            for (auto param : live->getAutomatableParameters())
                param->updateFromAttachedValue();

            // Assignments: same target addressing as automation lanes.
            auto resolve = [&] (const model::ModifierAssign& assign)
                -> te::AutomatableParameter::Ptr
            {
                const auto target = assign.getTarget();
                te::Plugin* plugin = nullptr;
                juce::String paramId;

                if (target == model::AutomationLane::volumeTarget)
                    { plugin = track.getVolumePlugin(); paramId = "volume"; }
                else if (target == model::AutomationLane::panTarget)
                    { plugin = track.getVolumePlugin(); paramId = "pan"; }
                else if (target == model::AutomationLane::instrumentTarget)
                    { plugin = findInstrument (track); paramId = assign.getParam(); }
                else
                    { plugin = findEffectPlugin (track, target); paramId = assign.getParam(); }

                if (plugin == nullptr || paramId.isEmpty())
                    return {};

                return plugin->getAutomatableParameterByID (paramId);
            };

            for (const auto& assign : modifier.getAssigns())
            {
                if (auto param = resolve (assign))
                {
                    // addModifier answers the existing assignment if one
                    // is already there, so this is idempotent by itself.
                    if (auto assignment = param->addModifier (*live, assign.getAmount()))
                        if (std::abs (assignment->value.get() - assign.getAmount()) > 1.0e-6f)
                            assignment->value = assign.getAmount();

                    param->updateStream();
                }
            }
        }
    }
}

} // namespace carve::sync::detail

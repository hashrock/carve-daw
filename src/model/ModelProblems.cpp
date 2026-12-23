#include "ModelProblems.h"

#include <map>
#include <set>

namespace carve::model
{

namespace
{
    // The PLUGIN child an INSTRUMENT holds: the plugin's own tree, named as
    // tracktion named it in songs from the start (see Generator::getInternalState).
    const juce::Identifier pluginStateType ("PLUGIN");

    // How a node is named in a problem: its type and its id, or its name too
    // where it has one a person would recognise.
    juce::String describe (const juce::ValueTree& node)
    {
        auto text = node.getType().toString();

        if (const auto name = node[ids::name].toString(); name.isNotEmpty())
            text << " \"" << name << "\"";

        if (const auto id = node[ids::id].toString(); id.isNotEmpty())
            text << " (" << id << ")";

        return text;
    }

    struct Checker
    {
        const Song& song;
        std::vector<juce::String> problems;

        void report (const juce::String& problem)  { problems.push_back (problem); }

        // Read-only views of the song. Several of Song's own accessors make
        // the node they return on first use (getPlaylist, getMasterBus), and
        // a check must never be what changes the song it checks.
        juce::ValueTree child (const juce::ValueTree& parent, const juce::Identifier& type) const
        {
            return parent.getChildWithName (type);
        }

        // Each container a reader finds with getChildWithName at most once:
        // a second would be ignored by every reader, and whatever is in it
        // with it.
        void requireAtMostOne (const juce::ValueTree& parent, std::initializer_list<juce::Identifier> types)
        {
            for (const auto& type : types)
            {
                int count = 0;

                for (const auto& c : parent)
                    if (c.hasType (type))
                        ++count;

                if (count > 1)
                    report (describe (parent) + " has " + juce::String (count) + " " + type.toString()
                             + " nodes; only the first is read");
            }
        }

        // An id that something finds a node by: present, and the only one of
        // its kind. `seen` spans whatever the lookup spans.
        void requireUniqueId (std::set<juce::String>& seen, const juce::ValueTree& node, const juce::String& scope)
        {
            const auto id = node[ids::id].toString();

            if (id.isEmpty())
                report (describe (node) + " has no id");
            else if (! seen.insert (id).second)
                report (describe (node) + " shares its id with another " + node.getType().toString()
                         + " " + scope);
        }

        //======================================================================
        void run()
        {
            const auto& root = song.state;

            if (! root.hasType (ids::SONG))
            {
                report ("the song's root is " + root.getType().toString() + ", not SONG");
                return;
            }

            requireAtMostOne (root, { ids::GENERATORS, ids::PLAYLIST, ids::RETURNS, ids::GROUPS,
                                      ids::MASTER, ids::TEMPOS, ids::TIMESIGS });

            checkTimeline();
            checkBusses();
            checkGenerators();
            checkEffects();
            checkPlaylist();
        }

        //======================================================================
        // Tempo, signature and loop: everything that turns beats into time.
        void checkTimeline()
        {
            const auto& root = song.state;

            // Every beats-to-seconds walk divides by it. Read as stored rather
            // than through getTempo, which floors what it returns.
            if (const auto tempo = (double) root[ids::tempo];
                tempo < TempoChange::minBpm || tempo > TempoChange::maxBpm)
                report ("the song's tempo " + juce::String (tempo) + " is outside "
                         + juce::String (TempoChange::minBpm) + ".." + juce::String (TempoChange::maxBpm));

            auto checkChanges = [this] (const juce::ValueTree& parent, const juce::Identifier& type,
                                        const juce::String& what)
            {
                std::vector<double> beats;

                for (const auto& change : parent)
                {
                    if (! change.hasType (type))
                        continue;

                    const auto beat = (double) change[ids::start];

                    if (beat < 0.0)
                        report ("a " + what + " sits before the start of the song, at beat " + juce::String (beat));

                    // One per beat: two would fight over which is in force,
                    // decided by nothing the user can see.
                    for (auto other : beats)
                        if (isSameBeat (other, beat))
                            report ("two " + what + "s share beat " + juce::String (beat));

                    beats.push_back (beat);
                }
            };

            checkChanges (child (root, ids::TEMPOS), ids::TEMPO, "tempo change");
            checkChanges (child (root, ids::TIMESIGS), ids::TIMESIG, "time signature change");

            for (const auto& change : song.getTempoChanges())
                if (const auto bpm = (double) change.state[ids::bpm];
                    bpm < TempoChange::minBpm || bpm > TempoChange::maxBpm)
                    report ("a tempo change at beat " + juce::String (change.getStartBeat()) + " plays at "
                             + juce::String (bpm) + " BPM, outside the tempo range");

            // The bar walks divide by a bar's length.
            for (const auto& change : song.getTimeSigChanges())
                if ((int) change.state[ids::numerator] < 1 || (int) change.state[ids::denominator] < 1)
                    report ("the time signature change at beat " + juce::String (change.getStartBeat())
                             + " has no bar length");

            if (song.getLoopStart() < 0.0 || song.getLoopEnd() < song.getLoopStart())
                report ("the loop range " + juce::String (song.getLoopStart()) + ".."
                         + juce::String (song.getLoopEnd()) + " is inverted or starts before the song");
        }

        //======================================================================
        // Returns and groups: what a generator names by id.
        std::set<juce::String> returnIds, groupIds, generatorIds, effectIds;

        void checkBusses()
        {
            const auto& root = song.state;
            std::set<int> busNumbers;

            for (const auto& ret : child (root, ids::RETURNS))
            {
                if (! ret.hasType (ids::RETURN))
                    continue;

                requireUniqueId (returnIds, ret, "in the song");
                requireAtMostOne (ret, { ids::EFFECTS });

                // What an AuxSend and its AuxReturn find each other by.
                if (const auto bus = Return (ret).getBusNumber(); bus <= 0)
                    report (describe (ret) + " has bus number " + juce::String (bus));
                else if (! busNumbers.insert (bus).second)
                    report (describe (ret) + " shares bus number " + juce::String (bus) + " with another return");
            }

            for (const auto& group : child (root, ids::GROUPS))
            {
                if (! group.hasType (ids::GROUP))
                    continue;

                requireUniqueId (groupIds, group, "in the song");
                requireAtMostOne (group, { ids::EFFECTS });
            }

            if (const auto master = child (root, ids::MASTER); master.isValid())
            {
                requireAtMostOne (master, { ids::EFFECTS, ids::MASTERING });

                if (const auto mastering = child (master, ids::MASTERING); mastering.isValid())
                    requireAtMostOne (mastering, { ids::EFFECTS });
            }
        }

        //======================================================================
        void checkGenerators()
        {
            const auto& root = song.state;
            std::set<juce::String> patternIds, modifierIds, soundIds;
            int soloedReferences = 0;

            for (const auto& node : child (root, ids::GENERATORS))
                if (node.hasType (ids::GENERATOR))
                    requireUniqueId (generatorIds, node, "in the song");

            for (const auto& generator : song.getGenerators())
            {
                const auto& state = generator.state;
                const auto name = describe (state);

                requireAtMostOne (state, { ids::PATTERNS, ids::PLUGIN, ids::SOUNDS, ids::SLICES, ids::EFFECTS,
                                           ids::AUTOMATION, ids::MODIFIERS, ids::SENDS });

                // Its patterns: an audio row has none to play, and none a
                // gesture can make (PlaylistComponent::patternForRow).
                if (generator.isAudio() && generator.getNumPatterns() > 0)
                    report (name + " is an audio row but holds patterns");

                for (const auto& pattern : generator.getPatterns())
                {
                    // Unique across the song, not only the generator: a copy
                    // renews every id inside it (Song::duplicateGenerator).
                    requireUniqueId (patternIds, pattern.state, "in the song");

                    if (pattern.getLengthBeats() < Pattern::minLengthBeats)
                        report (describe (pattern.state) + " in " + name + " is "
                                 + juce::String (pattern.getLengthBeats()) + " beats long");

                    checkNotes (pattern, name);
                    checkControllers (pattern, name);
                }

                checkInstrumentStates (generator, name);
                checkSounds (generator, name, soundIds);

                // Mixed into a group that exists (removeGroup empties it first).
                if (const auto group = generator.getGroupId(); group.isNotEmpty() && groupIds.count (group) == 0)
                    report (name + " is in group " + group + ", which the song does not have");

                // One send per return, into a return that exists (removeReturn
                // takes the sends with it). setSendGain clamps the gain.
                std::set<juce::String> sentTo;

                for (const auto& send : generator.getSends())
                {
                    const auto target = send.getReturnId();

                    if (returnIds.count (target) == 0)
                        report (name + " sends into return " + target + ", which the song does not have");

                    if (! sentTo.insert (target).second)
                        report (name + " has two sends into return " + target);

                    if (send.state.hasProperty (ids::gainDb)
                         && (send.getGainDb() < -60.0f || send.getGainDb() > 12.0f))
                        report (name + "'s send into " + target + " is at " + juce::String (send.getGainDb()) + " dB");
                }

                for (const auto& modifier : generator.getModifiers())
                    requireUniqueId (modifierIds, modifier.state, "in the song");

                // A reference's solo is the A/B switch between the mix and one
                // reference, so Generator::setSoloed keeps it to one.
                if (generator.isReference() && generator.isSoloed())
                    ++soloedReferences;
            }

            if (soloedReferences > 1)
                report (juce::String (soloedReferences) + " reference tracks are soloed at once");
        }

        void checkNotes (const Pattern& pattern, const juce::String& generatorName)
        {
            // What a note may be (Note's clamps), held on every write and
            // brought back inside on every load (Song::clampValues).
            for (const auto& note : pattern.getNotes())
            {
                if (note.getStart() < 0.0 || note.getLength() < Note::minLengthBeats
                     || note.getPitch() < Note::lowestMidiNote || note.getPitch() > Note::highestMidiNote
                     || note.getVelocity() < Note::quietestVelocity || note.getVelocity() > Note::loudestVelocity)
                    report ("a note in " + describe (pattern.state) + " of " + generatorName + " is out of range: "
                             + "start " + juce::String (note.getStart()) + ", length " + juce::String (note.getLength())
                             + ", pitch " + juce::String (note.getPitch()) + ", velocity "
                             + juce::String (note.getVelocity()));
            }
        }

        void checkControllers (const Pattern& pattern, const juce::String& generatorName)
        {
            // Each curve kept in beat order by every write
            // (replaceControllerPoints inserts in place), which a stroke
            // replacing a stretch of it relies on.
            std::map<juce::String, double> lastBeat;

            for (const auto& point : pattern.state)
            {
                if (! point.hasType (ids::CTRL))
                    continue;

                const auto kind = point[ids::kind].toString();
                const auto beat = (double) point[ids::beat];

                if (auto last = lastBeat.find (kind); last != lastBeat.end() && beat < last->second)
                    report ("the " + kind + " curve of " + describe (pattern.state) + " in " + generatorName
                             + " is out of beat order at beat " + juce::String (beat));

                lastBeat[kind] = beat;
            }
        }

        void checkInstrumentStates (const Generator& generator, const juce::String& name)
        {
            // One stored state per plugin type: the sync reads the one its
            // type plays (getInternalState (type)), and two of one type would
            // have the next load choose between them. There may be several
            // of different types -- a replace keeps the old one for its undo.
            std::set<juce::String> types;

            for (const auto& holder : generator.state)
            {
                if (! holder.hasType (ids::INSTRUMENT))
                    continue;

                const auto stored = holder.getChildWithName (pluginStateType);

                if (! stored.isValid())
                {
                    report (name + " has an INSTRUMENT holding no plugin state");
                    continue;
                }

                if (const auto type = stored[ids::type].toString(); ! types.insert (type).second)
                    report (name + " stores two instrument states for plugin type \"" + type + "\"");
            }
        }

        void checkSounds (const Generator& generator, const juce::String& name, std::set<juce::String>& soundIds)
        {
            const auto sounds = generator.getSounds();

            for (const auto& sound : sounds)
            {
                requireUniqueId (soundIds, sound.state, "in the song");

                // setRootNote and setKeyRange clamp and order these.
                if (sound.getRootNote() < SamplerSound::lowestNote || sound.getRootNote() > SamplerSound::highestNote
                     || sound.getMinNote() < SamplerSound::lowestNote || sound.getMaxNote() > SamplerSound::highestNote
                     || sound.getMinNote() > sound.getMaxNote())
                    report (describe (sound.state) + " in " + name + " has its notes out of range or crossed");
            }

            // A SoundFont plays one font and a singer sings one voicebank,
            // named by their one SOUND.
            if (generator.getTypeInfo().playsOneFile && sounds.size() > 1)
                report (name + " has " + juce::String ((int) sounds.size()) + " sounds; its type plays one");

            // Nothing but a slicer is cut (replaceInstrument takes SLICES
            // away), and its cuts are kept in order, apart, and few enough.
            if (const auto slices = generator.state.getChildWithName (ids::SLICES); slices.isValid())
            {
                if (! generator.isBreak())
                    report (name + " is not a break slicer but has slices");

                double previous = -1.0;
                int count = 0;

                for (const auto& slice : slices)
                {
                    if (! slice.hasType (ids::SLICE))
                        continue;

                    const auto start = (double) slice[ids::start];

                    if (previous >= 0.0 && start - previous < Generator::minBreakSliceSeconds - 1.0e-9)
                        report (name + "'s slice at " + juce::String (start) + " s is out of order or closer than "
                                 + juce::String (Generator::minBreakSliceSeconds) + " s to the one before");

                    previous = start;
                    ++count;
                }

                if (count > Generator::maxBreakSlices)
                    report (name + " has " + juce::String (count) + " slices");
            }
        }

        //======================================================================
        // Every effect chain: ids, and what an effect names outside itself.
        void checkEffects()
        {
            auto checkChain = [this] (const juce::ValueTree& effects, const juce::String& owner)
            {
                for (const auto& effect : effects)
                {
                    if (! effect.hasType (ids::EFFECT))
                        continue;

                    // Unique across every chain: the sync keeps a live
                    // plugin by its entry's id (plugins::LiveShared), and the mixer finds an
                    // effect's chain by it.
                    requireUniqueId (effectIds, effect, "in the song");

                    if (effect[ids::type].toString().isEmpty())
                        report (describe (effect) + " in " + owner + " has no type");

                    // A key or trigger that is still there: removeGenerator
                    // clears every one naming it, in every chain.
                    if (const auto source = Effect (effect).getSidechainSourceId();
                        source.isNotEmpty() && generatorIds.count (source) == 0)
                        report (describe (effect) + " in " + owner + " is keyed from generator " + source
                                 + ", which the song does not have");
                }
            };

            for (const auto& generator : song.getGenerators())
                checkChain (generator.getEffectChain().getState(), describe (generator.state));

            for (const auto& group : song.getGroups())
                checkChain (group.getEffectChain().getState(), describe (group.state));

            for (const auto& ret : song.getReturns())
                checkChain (ret.getEffectChain().getState(), describe (ret.state));

            if (const auto master = song.state.getChildWithName (ids::MASTER); master.isValid())
            {
                checkChain (master.getChildWithName (ids::EFFECTS), "the master");
                checkChain (master.getChildWithName (ids::MASTERING).getChildWithName (ids::EFFECTS),
                            "the mastering chain");
            }

            // What a generator's lanes and modulators drive: its fader, its
            // pan, its instrument, or an effect in its own chain -- which is
            // the only chain the automation looks a target up in.
            for (const auto& generator : song.getGenerators())
            {
                const auto name = describe (generator.state);
                std::set<juce::String> ownEffects;

                for (const auto& effect : generator.getEffectChain().getEffects())
                    ownEffects.insert (effect.getId());

                auto resolves = [&ownEffects] (const juce::String& target)
                {
                    return target == AutomationLane::volumeTarget || target == AutomationLane::panTarget
                            || target == AutomationLane::instrumentTarget || ownEffects.count (target) > 0;
                };

                std::set<juce::String> lanes;

                for (const auto& lane : generator.getAutomationLanes())
                {
                    const auto target = lane.getTarget();

                    if (! resolves (target))
                        report (name + " has an automation lane on " + target
                                 + ", which is no effect of its own");

                    // addAutomationLane hands back the existing lane: two for
                    // one parameter would fight over the curve.
                    if (! lanes.insert (target + "/" + lane.getParam()).second)
                        report (name + " has two automation lanes on " + target + "/" + lane.getParam());

                    for (const auto& point : lane.getPoints())
                        if (point.getBeat() < 0.0 || std::abs (point.getCurve()) > 1.0f)
                            report (name + "'s lane on " + target + " has a point at beat "
                                     + juce::String (point.getBeat()) + " with curve "
                                     + juce::String (point.getCurve()));
                }

                for (const auto& modifier : generator.getModifiers())
                {
                    std::set<juce::String> assigned;

                    for (const auto& assign : modifier.getAssigns())
                    {
                        const auto target = assign.getTarget();

                        if (! resolves (target))
                            report (describe (modifier.state) + " of " + name + " drives " + target
                                     + ", which is no effect of the generator's own");

                        if (! assigned.insert (target + "/" + assign.getParam()).second)
                            report (describe (modifier.state) + " of " + name + " drives "
                                     + target + "/" + assign.getParam() + " twice");

                        if (std::abs (assign.getAmount()) > 1.0f)
                            report (describe (modifier.state) + " of " + name + " drives " + target
                                     + " by " + juce::String (assign.getAmount()));
                    }
                }
            }
        }

        //======================================================================
        // The playlist: every placement on a row that can hold it, playing
        // something that exists.
        void checkPlaylist()
        {
            std::set<juce::String> placementIds;

            for (const auto& item : child (song.state, ids::PLAYLIST))
            {
                if (! PlaylistItem::isPlacement (item))
                    continue;

                // The sync knows a clip by its placement's id (a sung
                // part's prepared notes are named by it).
                requireUniqueId (placementIds, item, "on the playlist");

                const PlaylistItem placement (item);
                const auto generator = song.findGenerator (placement.getGeneratorId());

                if (! generator)
                {
                    report (describe (item) + " is on the row of generator " + placement.getGeneratorId()
                             + ", which the song does not have");
                    continue;
                }

                const auto row = describe (generator->state);

                // A placement before the start of the song is never played
                // and never drawn, whichever kind it is.
                if (placement.getStart() < 0.0)
                    report (describe (item) + " on " + row + " starts before the song");

                switch (placement.getKind())
                {
                    case PlaylistItem::Kind::pattern:
                    {
                        const PlaylistClip clip (item);

                        if (generator->isAudio())
                            report (describe (item) + " places a pattern on audio row " + row);
                        else if (! generator->findPattern (clip.getPatternId()))
                            report (describe (item) + " on " + row + " plays pattern " + clip.getPatternId()
                                     + ", which its generator does not have");

                        if (clip.hasOwnLength() && (double) item[ids::length] < PlaylistClip::minLengthBeats)
                            report (describe (item) + " on " + row + " is "
                                     + item[ids::length].toString() + " beats long");

                        if ((double) item.getProperty (ids::offset, 0.0) < 0.0)
                            report (describe (item) + " on " + row + " starts "
                                     + item[ids::offset].toString() + " beats into its pattern");

                        if (std::abs (clip.getTranspose()) > PlaylistClip::maxTransposeSemitones)
                            report (describe (item) + " on " + row + " is transposed by "
                                     + juce::String (clip.getTranspose()));
                        break;
                    }

                    case PlaylistItem::Kind::audio:
                    {
                        if (! generator->isAudio())
                            report (describe (item) + " places a file on " + row + ", which is no audio row");

                        // Measured against a file in seconds: neither a
                        // negative offset nor a clip with no length names
                        // any of it. (getLengthSeconds floors; the stored
                        // value is what the load fix-up holds.)
                        if ((double) item.getProperty (ids::offset, 0.0) < 0.0
                             || (double) item[ids::length] < AudioClip::minLengthSeconds)
                            report (describe (item) + " on " + row + " has offset "
                                     + item[ids::offset].toString() + " s and length "
                                     + item[ids::length].toString() + " s");
                        break;
                    }

                    case PlaylistItem::Kind::visual:
                    {
                        if (! generator->isVisualSampler())
                            report (describe (item) + " places a picture on " + row + ", which is no visual sampler");

                        if ((double) item[ids::length] < VisualClip::minLengthBeats)
                            report (describe (item) + " on " + row + " is "
                                     + item[ids::length].toString() + " beats long");
                        break;
                    }
                }
            }
        }
    };
} // namespace

std::vector<juce::String> findModelProblems (const Song& song)
{
    Checker checker { song, {} };
    checker.run();
    return std::move (checker.problems);
}

} // namespace carve::model

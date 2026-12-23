// Reading a song from XML or a .carve file and writing it back, and the
// repairs a loaded song goes through: clip ids, dropped pattern slots,
// duplicate tempo changes, out-of-range values, dangling references.

#include "SongModel.h"
#include "SongTree.h"
#include "LegacyInstruments.h"
#include "base/FileWrite.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <optional>
#include <vector>

namespace carve::model
{

using namespace songtree;

namespace
{
    // An element that names one attribute twice. XML says it must not, but
    // JUCE's parser takes it, and ValueTree::fromXml then holds both: every
    // read sees the first, every write (clampValues included) changes the
    // first, and a save writes them out one after the other into a single
    // attribute -- the last one. So the song played with one value and was
    // saved with the other, and the clamping the load did was undone by the
    // save. The first is kept, which is the one the song was read with.
    void dropRepeatedAttributes (juce::XmlElement& element)
    {
        std::vector<std::pair<juce::String, juce::String>> kept;
        bool repeated = false;

        for (int i = 0; i < element.getNumAttributes(); ++i)
        {
            const auto name = element.getAttributeName (i);

            if (std::any_of (kept.begin(), kept.end(), [&name] (const auto& k) { return k.first == name; }))
                repeated = true;
            else
                kept.emplace_back (name, element.getAttributeValue (i));
        }

        if (repeated)
        {
            element.removeAllAttributes();

            for (const auto& [name, value] : kept)
                element.setAttribute (name, value);
        }

        for (auto* child : element.getChildIterator())
            dropRepeatedAttributes (*child);
    }
}

std::optional<Song> Song::fromXml (const juce::String& xml)
{
    auto parsed = juce::parseXML (xml);

    if (parsed == nullptr)
        return std::nullopt;

    dropRepeatedAttributes (*parsed);
    auto tree = juce::ValueTree::fromXml (*parsed);
    if (! tree.isValid() || ! tree.hasType (ids::SONG))
        return std::nullopt;

    Song song (tree);
    song.ensureClipIds();
    song.dropPatternSlots();
    song.dropDuplicateChanges();
    song.clampValues();
    song.dropDanglingReferences();
    upgradeLegacyInstruments (song.state);
    return song;
}

std::optional<Song> Song::loadFromFile (const juce::File& file)
{
    if (! file.existsAsFile())
        return std::nullopt;

    auto song = fromXml (file.loadFileAsString());

    // Not in fromXml: this is the only place that knows where the song lives,
    // which is exactly what a stored relative path is relative to.
    if (song)
        song->resolveMediaPaths (file);

    return song;
}

juce::String Song::toXmlString() const
{
    return state.toXmlString();
}

bool Song::saveToFile (const juce::File& file) const
{
    refreshMediaPaths (file);
    return files::replaceFileText (file, toXmlString());
}

// Both of these write to the tree from a const method, the way getPlaylist
// already does: the wrapper is a handle onto shared state, and neither is an
// edit the user should be able to undo.
void Song::ensureClipIds() const
{
    // By value: the wrapper is a handle onto shared state, and writing needs a
    // non-const one.
    for (auto item : getPlaylist().getItems())
        if (item.getId().isEmpty())
            item.state.setProperty (ids::id, newId(), nullptr);
}

void Song::dropPatternSlots() const
{
    // "slot" is not a declared id any more, so it is named here as the string
    // it is in the file. Nothing else in the app knows the property exists.
    static const juce::Identifier legacySlot { "slot" };

    for (auto generator : getGenerators())
        for (auto pattern : generator.getPatterns())
            pattern.state.removeProperty (legacySlot, nullptr);
}

void Song::dropDuplicateChanges() const
{
    // Walked backwards and kept last-wins, which is the one the walks in
    // getTempoAt and secondsFromBeats had in force: both write over what they
    // have for every change at or before the beat, so of a pair on one beat
    // the later one is the one that was heard. This therefore drops only what
    // nothing could hear, and a load leaves the time axis where it was.
    auto dropDuplicatesIn = [] (juce::ValueTree parent, const juce::Identifier& type)
    {
        if (! parent.isValid())
            return;

        std::vector<double> kept;

        for (int i = parent.getNumChildren(); --i >= 0;)
        {
            const auto child = parent.getChild (i);

            if (! child.hasType (type))
                continue;

            const auto beat = (double) child.getProperty (ids::start);

            // A change at no beat at all ("8e309" reads as infinity, "nan"
            // as NaN) is never reached and can't be found again to edit or
            // remove -- no beat is the same as infinity or NaN -- so it goes
            // too.
            if (! std::isfinite (beat))
                parent.removeChild (i, nullptr);
            else if (std::any_of (kept.begin(), kept.end(),
                             [beat] (double other) { return isSameBeat (other, beat); }))
                parent.removeChild (i, nullptr);
            else
                kept.push_back (beat);
        }
    };

    dropDuplicatesIn (state.getChildWithName (ids::TEMPOS), ids::TEMPO);
    dropDuplicatesIn (state.getChildWithName (ids::TIMESIGS), ids::TIMESIG);
}

void Song::clampValues() const
{
    // Written straight onto the tree with a null UndoManager, like the two
    // passes above: what a load fixes up is not an edit the user made, and not
    // one they should be able to undo.
    // A value that reads as NaN ("nan" in a hand-edited file) is removed, so
    // the default is read in its place: a clamp passes NaN straight through,
    // and a NaN written back as a double could not even be saved (JUCE casts
    // it to int on the way out, which is undefined behaviour). So is one
    // still infinite after its clamp ("1e309" for a note's start, where only
    // the bottom is clamped): nothing in the song sits at infinity.
    auto clamp = [] (juce::ValueTree node, const juce::Identifier& property, auto clamped)
    {
        if (! node.hasProperty (property))
            return;

        const auto value = node.getProperty (property);

        if (std::isnan ((double) value))
        {
            node.removeProperty (property, nullptr);
            return;
        }

        const auto result = clamped (value);

        if (std::isfinite ((double) result))
            node.setProperty (property, result, nullptr);
        else
            node.removeProperty (property, nullptr);
    };

    for (const auto& generator : getGenerators())
        for (const auto& pattern : generator.getPatterns())
        {
            clamp (pattern.state, ids::lengthBeats,
                   [] (const juce::var& v) { return Pattern::clampLengthBeats (v); });

            for (const auto& note : pattern.getNotes())
            {
                clamp (note.state, ids::start,    [] (const juce::var& v) { return Note::clampStart (v); });
                clamp (note.state, ids::length,   [] (const juce::var& v) { return Note::clampLength (v); });
                clamp (note.state, ids::pitch,    [] (const juce::var& v) { return Note::clampPitch (v); });
                clamp (note.state, ids::velocity, [] (const juce::var& v) { return Note::clampVelocity (v); });
            }
        }

    for (const auto& item : getPlaylist().getItems())
    {
        switch (item.getKind())
        {
            case PlaylistItem::Kind::pattern:
                clamp (item.state, ids::start,  [] (const juce::var& v) { return PlaylistClip::clampStart (v); });
                clamp (item.state, ids::length, [] (const juce::var& v) { return PlaylistClip::clampLength (v); });
                clamp (item.state, ids::offset, [] (const juce::var& v) { return PlaylistClip::clampOffset (v); });
                break;

            case PlaylistItem::Kind::visual:
                clamp (item.state, ids::start,  [] (const juce::var& v) { return VisualClip::clampStart (v); });
                clamp (item.state, ids::length, [] (const juce::var& v) { return VisualClip::clampLength (v); });
                break;

            case PlaylistItem::Kind::audio:
                clamp (item.state, ids::start,  [] (const juce::var& v) { return std::max (0.0, (double) v); });
                clamp (item.state, ids::offset, [] (const juce::var& v) { return std::max (0.0, (double) v); });
                clamp (item.state, ids::length,
                       [] (const juce::var& v) { return std::max (AudioClip::minLengthSeconds, (double) v); });
                break;
        }
    }

    clamp (state, ids::tempo, [] (const juce::var& v) { return TempoChange::clampBpm (v); });

    // The tempo changes too, as setBpm would have: a bpm of "1e310" reads as
    // infinity, and an infinitely fast beat takes no time at all.
    for (const auto& change : getTempoChanges())
        clamp (change.state, ids::bpm, [] (const juce::var& v) { return TempoChange::clampBpm (v); });

    // Through the setter, because the loop range is a pair: clamping the two
    // ends one at a time could leave them crossed over.
    // An end at no finite beat ("1e309" reads as infinity) drops the range: a
    // loop that never comes round is no loop, and the transport would turn
    // it into an infinite time.
    if (state.hasProperty (ids::loopStart) || state.hasProperty (ids::loopEnd))
    {
        if (std::isfinite (getLoopStart()) && std::isfinite (getLoopEnd()))
            Song (state).setLoopRange (getLoopStart(), getLoopEnd(), nullptr);
        else
            Song (state).clearLoopRange (nullptr);
    }
}

void Song::dropDanglingReferences() const
{
    std::set<juce::String> generatorIds, groupIds, returnIds;

    for (const auto& generator : getGenerators())
        generatorIds.insert (generator.getId());

    for (const auto& group : getGroups())
        groupIds.insert (group.getId());

    for (const auto& ret : getReturns())
        returnIds.insert (ret.getId());

    // Each list walked from the end, so a removal leaves the rest where the
    // walk expects them.
    auto dropChildren = [] (juce::ValueTree parent, auto&& dangling)
    {
        for (int i = parent.getNumChildren(); --i >= 0;)
            if (dangling (parent.getChild (i)))
                parent.removeChild (i, nullptr);
    };

    for (auto generator : getGenerators())
    {
        if (const auto group = generator.getGroupId(); group.isNotEmpty() && groupIds.count (group) == 0)
            generator.state.removeProperty (ids::groupId, nullptr);

        dropChildren (generator.state.getChildWithName (ids::SENDS), [&returnIds] (const juce::ValueTree& send)
        {
            return send.hasType (ids::SEND) && returnIds.count (send[ids::returnId].toString()) == 0;
        });

        // The same targets the automation resolves (CoreRender): the fader, the pan, the
        // instrument, or an effect in the generator's own chain.
        std::set<juce::String> effects;

        for (const auto& effect : generator.getEffectChain().getEffects())
            effects.insert (effect.getId());

        auto drivesNothing = [&effects] (const juce::ValueTree& node, const juce::Identifier& type)
        {
            if (! node.hasType (type))
                return false;

            const auto target = node[ids::target].toString();
            return target != AutomationLane::volumeTarget && target != AutomationLane::panTarget
                    && target != AutomationLane::instrumentTarget && effects.count (target) == 0;
        };

        dropChildren (generator.state.getChildWithName (ids::AUTOMATION),
                      [&] (const juce::ValueTree& lane) { return drivesNothing (lane, ids::AUTOCURVE); });

        for (auto modifier : generator.state.getChildWithName (ids::MODIFIERS))
            dropChildren (modifier, [&] (const juce::ValueTree& assign) { return drivesNothing (assign, ids::ASSIGN); });
    }

    forEachEffectChain ([&generatorIds] (EffectChain chain)
    {
        for (auto effect : chain.getEffects())
            if (const auto source = effect.getSidechainSourceId(); source.isNotEmpty() && generatorIds.count (source) == 0)
                effect.setSidechainSourceId ({}, nullptr);
    });
}

} // namespace carve::model

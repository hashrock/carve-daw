// The song: making a new one, its generators (adding, removing, moving,
// duplicating), the ducker's triggers, groups and returns, and the
// comparison that decides whether a document has unsaved changes. The rest of
// the model is split by what it describes:
//
//   SongLoad.cpp        reading and writing a .carve, and repairing what it holds
//   MediaRefs.cpp       file references, resolved against the song's folder
//   PatternModel.cpp    patterns, their notes and controller curves
//   NoteModel.cpp       a note's extras (play modes, slides, singing)
//   GeneratorModel.cpp  a generator's patterns, instrument, sounds, sends, lanes
//   BreakModel.cpp      the break slicer's file and slices
//   EffectModel.cpp     effects and effect chains
//   PlaylistModel.cpp   the playlist and its items
//   TempoModel.cpp      tempo and time signature changes, beats and seconds

#include "SongModel.h"
#include "SongTree.h"

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace carve::model
{

using namespace songtree;

// Our limiter's xmlTypeName. Spelled out rather than included, so the model
// stays clear of the plugins: this file already knows effect types as strings
// (that is what the .carve stores), and src/model deliberately does not
// depend on src/plugins.
static const char* limiterEffectType = "carveLimiter";

//==============================================================================
// Song

Song Song::create (const juce::String& name)
{
    juce::ValueTree tree (ids::SONG);
    tree.setProperty (ids::name, name, nullptr);
    tree.setProperty (ids::tempo, 120.0, nullptr);
    tree.appendChild (juce::ValueTree (ids::GENERATORS), nullptr);
    tree.appendChild (juce::ValueTree (ids::PLAYLIST), nullptr);

    Song song (tree);

    // A limiter on the master, because the alternative is finding out that a
    // mix clipped by hearing the crackle in the render and going looking for
    // it in the parts. It is an ordinary insert -- visible in the mixer's
    // master strip, adjustable, removable -- rather than something welded to
    // the output, and at its defaults it does nothing at all to a mix that
    // never reaches the ceiling. Only new songs get one: adding it to a song
    // that was mixed without it would change how that song sounds.
    song.getMasterBus().getEffectChain().addEffect (limiterEffectType, nullptr, nullptr);

    // Constant-power panning, for the same reason: new songs only.
    song.setPanLaw (Song::PanLaw::equalPower, nullptr);

    return song;
}

bool Song::leavePatternMode()
{
    const auto mode = state[ids::transportMode].toString();

    // The name older versions know Song mode by, so they open it in that too.
    state.setProperty (ids::transportMode, "song", nullptr);

    // One that never said was opened in Pattern mode when nothing at all was
    // on the playlist.
    if (mode == "pattern" ? ! getPlaylist().getClips().empty()
                          : mode.isNotEmpty() || getLengthBeats() > 0.0)
        return false;

    std::vector<std::pair<Generator, Pattern>> playing;
    double longest = 0.0;

    for (const auto& generator : getGenerators())
        if (generator.playsPatterns() && generator.getNumPatterns() > 0)
            if (const auto pattern = generator.getPattern (0); pattern.getLengthBeats() > 0.0)
            {
                playing.emplace_back (generator, pattern);
                longest = std::max (longest, pattern.getLengthBeats());
            }

    // A range over an empty playlist was heard in neither mode, and could go
    // round silence past the patterns.
    if (! playing.empty() && getLengthBeats() <= 0.0)
        clearLoopRange (nullptr);

    for (const auto& [generator, pattern] : playing)
        getPlaylist().addClip (generator, pattern, 0.0, nullptr).setLength (longest, nullptr);

    if (! playing.empty())
        setLoopOn (true);

    return ! playing.empty();
}

void Song::setLoopOn (bool shouldLoop)
{
    state.setProperty (ids::loopOn, shouldLoop, nullptr);
}

void Song::setLoopRange (double startBeats, double endBeats, juce::UndoManager* um)
{
    // Normalise so a right-to-left drag on the ruler still gives a valid range.
    // Both ends are clamped, not just the start: clamping one of a pair that
    // both sit before the song would leave the range inverted.
    const auto start = std::max (0.0, std::min (startBeats, endBeats));
    const auto end = std::max (0.0, std::max (startBeats, endBeats));

    // A range where there was none is a loop asked for: see isLoopOn.
    if (end > start && ! hasLoopRange() && ! isLoopOn())
        state.removeProperty (ids::loopOn, um);

    state.setProperty (ids::loopStart, start, um);
    state.setProperty (ids::loopEnd, end, um);
}

void Song::clearLoopRange (juce::UndoManager* um)
{
    state.removeProperty (ids::loopStart, um);
    state.removeProperty (ids::loopEnd, um);
}

int Song::getNumGenerators() const
{
    return state.getChildWithName (ids::GENERATORS).getNumChildren();
}

Generator Song::getGenerator (int index) const
{
    return Generator (state.getChildWithName (ids::GENERATORS).getChild (index));
}

std::vector<Generator> Song::getGenerators() const
{
    return collectChildren<Generator> (state.getChildWithName (ids::GENERATORS), ids::GENERATOR);
}

std::vector<Generator> Song::getSoundingGenerators() const
{
    auto generators = getGenerators();
    generators.erase (std::remove_if (generators.begin(), generators.end(),
                                      [] (const Generator& g) { return ! g.makesSound(); }),
                      generators.end());
    return generators;
}

std::optional<Generator> Song::findGenerator (const juce::String& generatorId) const
{
    auto found = state.getChildWithName (ids::GENERATORS)
                      .getChildWithProperty (ids::id, generatorId);
    if (! found.isValid())
        return std::nullopt;
    return Generator (found);
}

bool Song::hasVisualGenerator() const
{
    for (const auto& generator : state.getChildWithName (ids::GENERATORS))
        if (generator.hasType (ids::GENERATOR) && Generator (generator).isVisual())
            return true;

    return false;
}

Generator Song::addGenerator (const juce::String& name, const juce::String& type, juce::UndoManager* um)
{
    juce::ValueTree generator (ids::GENERATOR);
    generator.setProperty (ids::id, newId(), nullptr);
    generator.setProperty (ids::name, name, nullptr);
    generator.setProperty (ids::type, type, nullptr);

    // An audio generator plays files off the playlist, so it never has
    // patterns; giving it an empty PATTERNS node would only invite a view to
    // offer a pattern grid for a row that can't play one.
    if (getGeneratorTypeInfo (type).family != GeneratorFamily::audio)
        generator.appendChild (juce::ValueTree (ids::PATTERNS), nullptr);

    // Written with the song's first video track, and undone with it. Not
    // with a later one: a song that has one and says nothing is 16:9
    // (getVideoShape), and stays so.
    if (Generator (generator).isVisual() && ! state.hasProperty (ids::videoShape) && ! hasVisualGenerator())
        setVideoShape (VideoShape::portrait, um);

    getOrCreateChild (state, ids::GENERATORS).appendChild (generator, um);
    return Generator (generator);
}

void Song::removeGenerator (const Generator& generator, juce::UndoManager* um)
{
    const auto id = generator.getId();
    auto playlist = getPlaylist();

    for (const auto& item : playlist.getItems())
        if (item.getGeneratorId() == id)
            playlist.removeItem (item, um);

    // A compressor keyed from this generator, or a ducker triggered by it,
    // would keep naming it; the sync rebuilds sidechains from these ids, so a
    // stale one is a broken bus. Every chain, not only the ones whose effects
    // offer a picker today: a ducker can sit on a group, a return or the
    // master, and a song written by a later version must not be left naming a
    // generator that is gone.
    forEachEffectChain ([&id, um] (EffectChain chain)
    {
        for (auto effect : chain.getEffects())
            if (effect.getSidechainSourceId() == id)
                effect.setSidechainSourceId ({}, um);
    });

    state.getChildWithName (ids::GENERATORS).removeChild (generator.state, um);
}

bool Song::moveGenerator (const Generator& generator, int index, juce::UndoManager* um)
{
    auto generators = state.getChildWithName (ids::GENERATORS);
    const int from = generators.indexOf (generator.state);

    if (from < 0)
        return false;

    const int to = juce::jlimit (0, generators.getNumChildren() - 1, index);

    if (to == from)
        return false;

    generators.moveChild (from, to, um);
    return true;
}

void Song::forEachEffectChain (const std::function<void (EffectChain)>& visit) const
{
    for (const auto& generator : getGenerators())
        visit (generator.getEffectChain());

    for (const auto& group : getGroups())
        visit (group.getEffectChain());

    for (const auto& ret : getReturns())
        visit (ret.getEffectChain());

    // Read without materialising: getMasterBus makes the MASTER node on first
    // use, and a walk must not change the song. (MASTERING lives under it and
    // reads as empty until something is added.)
    if (state.getChildWithName (ids::MASTER).isValid())
    {
        visit (getMasterBus().getEffectChain());
        visit (getMasteringChain().getEffectChain());
    }
}

namespace
{
    // The chain an effect sits in, by its owner's kind and id.
    struct EffectOwner
    {
        juce::Identifier kind;   // GENERATOR, GROUP, RETURN, MASTER, MASTERING
        juce::String id;
    };

    EffectOwner ownerOf (const juce::ValueTree& effect)
    {
        const auto owner = effect.getParent().getParent();
        return { owner.getType(), owner[ids::id].toString() };
    }
} // namespace

std::vector<Generator> Song::getDuckerTriggerCandidates (const juce::String& ownerId) const
{
    std::vector<Generator> result;

    // The master and the mastering chain carry the kick itself.
    if (ownerId.isEmpty() || ownerId == MasteringChain::ownerId)
        return result;

    const auto group = findGroup (ownerId);

    for (const auto& generator : getGenerators())
    {
        if (generator.getType() != Generator::gabberKickType || generator.getId() == ownerId)
            continue;

        if (group && generator.getGroupId() == group->getId())
            continue;

        result.push_back (generator);
    }

    return result;
}

bool Song::setDuckerTrigger (Effect& effect, const juce::String& generatorId, juce::UndoManager* um)
{
    if (! effect.isDucker())
        return false;

    if (generatorId.isEmpty())
    {
        effect.setSidechainSourceId ({}, um);
        return true;
    }

    const auto owner = ownerOf (effect.state);
    const auto candidates = getDuckerTriggerCandidates (owner.id);

    if (std::none_of (candidates.begin(), candidates.end(),
                      [&generatorId] (const Generator& g) { return g.getId() == generatorId; }))
        return false;

    effect.setSidechainSourceId (generatorId, um);
    return true;
}

std::optional<Generator> Song::findDuckerTrigger (const Effect& effect) const
{
    if (! effect.isDucker())
        return std::nullopt;

    const auto id = effect.getSidechainSourceId();

    if (id.isEmpty())
        return std::nullopt;

    // Checked again rather than trusted: the file may be older than a
    // replaced instrument, or written by hand.
    for (const auto& candidate : getDuckerTriggerCandidates (ownerOf (effect.state).id))
        if (candidate.getId() == id)
            return candidate;

    return std::nullopt;
}

Generator Song::adoptGenerator (const Generator& madeElsewhere, juce::UndoManager* um)
{
    jassert (! findGenerator (madeElsewhere.getId()));

    auto copy = madeElsewhere.state.createCopy();
    getOrCreateChild (state, ids::GENERATORS).appendChild (copy, um);
    return Generator (copy);
}

Generator Song::duplicateGenerator (const Generator& source, juce::UndoManager* um)
{
    const auto sourceId = source.getId();
    auto copy = source.state.createCopy();
    copy.setProperty (ids::id, newId(), nullptr);
    copy.removeProperty (ids::quickVideo, nullptr);   // the user's own from here on

    // The name: "Bass copy", and on from "Bass copy 2" if that is taken.
    {
        const auto generators = getGenerators();
        auto taken = [&generators] (const juce::String& name)
        {
            return std::any_of (generators.begin(), generators.end(),
                                [&name] (const Generator& g) { return g.getName() == name; });
        };

        const auto stem = source.getName() + " copy";
        auto name = stem;

        for (int number = 2; taken (name); ++number)
            name = stem + " " + juce::String (number);

        copy.setProperty (ids::name, name, nullptr);
    }

    // A reference's solo is the A/B switch between the mix and one
    // reference (setSoloed keeps it to one), so the copy of the soloed one
    // comes in unsoloed rather than playing over it.
    if (source.isReference())
        copy.removeProperty (ids::solo, nullptr);

    // Fresh ids for everything inside, remembering old -> new so the
    // references among them can follow.
    std::map<juce::String, juce::String> renamed;

    std::function<void (juce::ValueTree)> renew = [&] (juce::ValueTree node)
    {
        if (node.hasType (ids::PATTERN) || node.hasType (ids::EFFECT)
             || node.hasType (ids::MODIFIER) || node.hasType (ids::SOUND))
        {
            if (const auto old = node[ids::id].toString(); old.isNotEmpty())
            {
                const auto fresh = newId();
                renamed[old] = fresh;
                node.setProperty (ids::id, fresh, nullptr);
            }
        }

        for (auto child : node)
            renew (child);
    };

    renew (copy);

    // What points at those: an automation lane or a modulator's assignment
    // on one of the effects, and a compressor keyed from the generator itself.
    std::function<void (juce::ValueTree)> repoint = [&] (juce::ValueTree node)
    {
        if (node.hasType (ids::AUTOCURVE) || node.hasType (ids::ASSIGN))
            if (auto found = renamed.find (node[ids::target].toString()); found != renamed.end())
                node.setProperty (ids::target, found->second, nullptr);

        if (node.hasType (ids::EFFECT))
            for (const auto& kind : { ids::sidechainSource, ids::duckSource })
                if (node[kind].toString() == sourceId)
                    node.setProperty (kind, copy[ids::id], nullptr);

        for (auto child : node)
            repoint (child);
    };

    repoint (copy);

    auto generators = state.getChildWithName (ids::GENERATORS);
    generators.addChild (copy, generators.indexOf (source.state) + 1, um);
    Generator duplicate (copy);

    // The playlist, copied onto the new row: the same placements, playing
    // the copies of the patterns they played.
    // A row holds one kind of placement -- its generator's family decides
    // which -- so walking them in document order puts the copies down in the
    // same order a walk kind by kind would.
    auto playlist = getPlaylist();

    for (const auto& item : playlist.getItems())
    {
        if (item.getGeneratorId() != sourceId)
            continue;

        switch (item.getKind())
        {
            case PlaylistItem::Kind::pattern:
            {
                // Rebuilt rather than copied, to play the copy of its pattern.
                const PlaylistClip clip (item.state);

                if (auto found = renamed.find (clip.getPatternId()); found != renamed.end())
                    if (auto pattern = duplicate.findPattern (found->second))
                        playlist.addClip (duplicate, *pattern, clip.getStart(), ClipPlacement::of (clip), um);

                break;
            }

            // A file placement says nothing that points into the generator,
            // so the copy is the node itself on the new row.
            case PlaylistItem::Kind::audio:
            case PlaylistItem::Kind::visual:
            {
                auto placed = item.state.createCopy();
                placed.setProperty (ids::id, newId(), nullptr);
                placed.setProperty (ids::generatorId, duplicate.getId(), nullptr);
                playlist.state.appendChild (placed, um);
                break;
            }
        }
    }

    return duplicate;
}

Playlist Song::getPlaylist() const
{
    return Playlist (getOrCreateChild (state, ids::PLAYLIST));
}

double Song::getLengthBeats() const
{
    double length = 0.0;

    for (const auto& item : getPlaylist().getItems())
        if (const auto end = item.getEndBeats (*this))
            length = std::max (length, *end);

    return length;
}

bool Song::isPatternUsedInPlaylist (const Pattern& pattern) const
{
    const auto patternId = pattern.getId();

    for (const auto& clip : getPlaylist().getClips())
        if (clip.getPatternId() == patternId)
            return true;

    return false;
}

bool Song::hasPatternNotes() const
{
    for (const auto& generator : getGenerators())
        for (const auto& pattern : generator.getPatterns())
            if (! pattern.isEmpty())
                return true;

    return false;
}

//==============================================================================
MasterBus Song::getMasterBus() const
{
    return MasterBus (getOrCreateChild (state, ids::MASTER));
}

MasteringChain Song::getMasteringChain() const
{
    return MasteringChain (getOrCreateChild (state, ids::MASTER));
}

//==============================================================================
// Groups

std::vector<Group> Song::getGroups() const
{
    return collectChildren<Group> (state.getChildWithName (ids::GROUPS), ids::GROUP);
}

std::optional<Group> Song::findGroup (const juce::String& groupId) const
{
    auto found = state.getChildWithName (ids::GROUPS).getChildWithProperty (ids::id, groupId);
    return found.isValid() ? std::optional<Group> (Group (found)) : std::nullopt;
}

Group Song::addGroup (const juce::String& name, juce::UndoManager* um)
{
    juce::ValueTree group (ids::GROUP);
    group.setProperty (ids::id, newId(), nullptr);
    group.setProperty (ids::name, name, nullptr);
    getOrCreateChild (state, ids::GROUPS).appendChild (group, um);
    return Group (group);
}

void Song::removeGroup (const Group& group, juce::UndoManager* um)
{
    // Members first and in the same transaction: a generator left naming a
    // group that is gone would be routed to nothing, and one press of undo
    // has to bring both halves back together.
    const auto groupId = group.getId();

    for (auto generator : getGenerators())
        if (generator.getGroupId() == groupId)
            generator.setGroupId ({}, um);

    state.getChildWithName (ids::GROUPS).removeChild (group.state, um);
}

std::vector<Generator> Song::getGeneratorsInGroup (const juce::String& groupId) const
{
    std::vector<Generator> members;

    if (groupId.isEmpty())
        return members;

    for (const auto& generator : getGenerators())
        if (generator.getGroupId() == groupId)
            members.push_back (generator);

    return members;
}

std::vector<Return> Song::getReturns() const
{
    return collectChildren<Return> (state.getChildWithName (ids::RETURNS), ids::RETURN);
}

std::optional<Return> Song::findReturn (const juce::String& returnId) const
{
    auto found = state.getChildWithName (ids::RETURNS).getChildWithProperty (ids::id, returnId);
    return found.isValid() ? std::optional<Return> (Return (found)) : std::nullopt;
}

Return Song::addReturn (const juce::String& name, juce::UndoManager* um)
{
    // The lowest unused positive bus number, persisted: AuxSend and AuxReturn
    // find each other by it, so it must not shuffle between loads.
    int bus = 1;

    for (bool taken = true; taken; )
    {
        taken = false;

        for (const auto& existing : getReturns())
            if (existing.getBusNumber() == bus)
            {
                taken = true;
                ++bus;
                break;
            }
    }

    juce::ValueTree ret (ids::RETURN);
    ret.setProperty (ids::id, newId(), nullptr);
    ret.setProperty (ids::name, name, nullptr);
    ret.setProperty (ids::busNumber, bus, nullptr);
    getOrCreateChild (state, ids::RETURNS).appendChild (ret, um);
    return Return (ret);
}

void Song::removeReturn (const Return& ret, juce::UndoManager* um)
{
    // In the same transaction, so one press of undo brings the return and
    // everything that fed it back together.
    const auto returnId = ret.getId();

    for (auto generator : getGenerators())
        generator.removeSend (returnId, um);

    state.getChildWithName (ids::RETURNS).removeChild (ret.state, um);
}

//==============================================================================
namespace
{
    bool saysNothing (const juce::ValueTree& node)
    {
        if (node.getNumProperties() > 0)
            return false;

        for (const auto& child : node)
            if (! saysNothing (child))
                return false;

        return true;
    }
}

bool isSameDocument (const juce::ValueTree& a, const juce::ValueTree& b)
{
    if (a.getType() != b.getType())
        return false;

    // Same names and values, in any order (NamedValueSet's own comparison).
    if (a.getNumProperties() != b.getNumProperties())
        return false;

    for (int i = 0; i < a.getNumProperties(); ++i)
    {
        const auto name = a.getPropertyName (i);

        if (! b.hasProperty (name) || a[name] != b[name])
            return false;
    }

    // Children in order, skipping the empty ones on either side.
    int i = 0, j = 0;

    for (;;)
    {
        while (i < a.getNumChildren() && saysNothing (a.getChild (i)))
            ++i;

        while (j < b.getNumChildren() && saysNothing (b.getChild (j)))
            ++j;

        if (i == a.getNumChildren() || j == b.getNumChildren())
            return i == a.getNumChildren() && j == b.getNumChildren();

        if (! isSameDocument (a.getChild (i++), b.getChild (j++)))
            return false;
    }
}

} // namespace carve::model

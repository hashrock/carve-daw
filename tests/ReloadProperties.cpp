// A song made again after an edit reuses what the edit did not change
// (sync::ClipCache: each generator's MIDI clips). What it hands carve-core
// must be the very song a fresh build makes. So a generated sequence of edits
// -- the ones that reach what the clips are compiled from (notes, patterns,
// placements, the tempo and the metre, the generators themselves, undo and
// redo, Pattern mode and the sample rate) and the ones that must not throw
// the clips away (the mixer, effects, automation, groups) -- and after every
// one the song made with the cache kept from step to step is compared with
// one made without it, as the JSON carve-core's songs are written in.
//
// The singers' passes are remembered by compileClipsPreparing, per singer,
// under a key: the cache's versions (ClipCache::passKey) on the kept side,
// the pass's inputs written out as XML on the fresh side. The fresh side
// sings with singers of its own (FreshInstances), so its passes never take
// the kept side's place and the kept side's memory lasts from step to step,
// as it does in the app.
//
// Breaking the invalidation (a listener that bumps nothing) makes this fail
// within a few cases (carve-core/docs/README.md says which breakages were tried).

#include <optional>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "model/DemoSong.h"
#include "model/SongModel.h"
#include "plugins/LiveShared.h"
#include "plugins/UtauSinger.h"
#include "plugins/VocalModelSinger.h"
#include "sync/ClipCache.h"
#include "sync/CoreSong.h"
#include "sync/InstrumentTypes.h"
#include "sync/ModelInstances.h"

namespace
{

using namespace carve::model;
namespace sync = carve::sync;

enum class Op
{
    addGenerator, removeGenerator, duplicateGenerator, moveGenerator,
    addPattern, setPatternLength,
    addNote, moveNote, setNoteLength, setNotePitch, setNoteVelocity, removeNote,
    drawController,
    addClip, moveClip, setClipLength, clearClipLength, setClipTranspose, setClipPattern, removeClip,
    // A placement handed to another generator, as no gesture does: the
    // generator it left must compile again too.
    setClipGenerator,
    setTempo, addTempoChange, moveTempoChange, removeTempoChange, addTimeSigChange,
    setLoopRange,
    // What must leave every generator's clips as they are, and the song
    // right all the same.
    setMixer, addEffect, addAutomation, setGroup,
    undo, redo,
    // The whole song's children made again from a copy, as a revert does:
    // the same ids on new nodes.
    replaceChildren,
    // How it is listened to, which the tree does not hold.
    toggleAudition, toggleRate,
    numOps
};

using Step = std::tuple<int, int, int, int>;

rc::Gen<Step> genStep()
{
    return rc::gen::tuple (rc::gen::inRange (0, (int) Op::numOps), rc::gen::inRange (0, 64), rc::gen::inRange (0, 64),
                           rc::gen::inRange (0, 33));
}

int wrapIndex (int index, int size)
{
    return size <= 0 ? 0 : ((index % size) + size) % size;
}

template <typename T>
std::optional<T> pick (const std::vector<T>& items, int index)
{
    if (items.empty())
        return std::nullopt;
    return items[(size_t) wrapIndex (index, (int) items.size())];
}

const char* generatorTypeFor (int index)
{
    // Plain notes, the two kinds of trigger the cache keeps, and the two
    // singers it leaves to compileClipsPreparing; and an audio generator,
    // which has no MIDI clips at all.
    static const char* types[] { Generator::synthType, Generator::drumSynthType, Generator::electricBassType,
                                 Generator::breakType, Generator::pianoType, Generator::wavetableType,
                                 Generator::utauType, Generator::vocalModelType, Generator::audioType };
    return types[(size_t) wrapIndex (index, (int) std::size (types))];
}

struct World
{
    Song song = Song::create ("Reload");
    juce::UndoManager um { 1000 * 1000 * 1000, 1 };
    sync::Listening listening;
    double sampleRate = 48000.0;
};

void apply (World& world, const Step& step)
{
    const auto [rawOp, a, b, c] = step;
    auto& song = world.song;
    auto* um = &world.um;
    um->beginNewTransaction();

    const auto generators = song.getGenerators();
    auto midiGenerator = [&] (int index) -> std::optional<Generator>
    {
        std::vector<Generator> midi;
        for (const auto& g : generators)
            if (! g.isAudio())
                midi.push_back (g);
        return pick (midi, index);
    };
    auto pattern = [&] (int index) -> std::optional<Pattern>
    {
        if (auto g = midiGenerator (index))
            return pick (g->getPatterns(), index / 7);
        return std::nullopt;
    };
    auto note = [&] () -> std::optional<Note>
    {
        if (auto p = pattern (a))
            return pick (p->getNotes(), b);
        return std::nullopt;
    };
    const auto placements = song.getPlaylist().getClips();
    const auto beat = c * 0.25;

    switch ((Op) rawOp)
    {
        case Op::addGenerator:
            song.addGenerator ("G", generatorTypeFor (a), um);
            break;
        case Op::removeGenerator:
            if (auto g = pick (generators, a))
                song.removeGenerator (*g, um);
            break;
        case Op::duplicateGenerator:
            if (auto g = pick (generators, a))
                song.duplicateGenerator (*g, um);
            break;
        case Op::moveGenerator:
            if (auto g = pick (generators, a))
                song.moveGenerator (*g, wrapIndex (b, (int) generators.size()), um);
            break;
        case Op::addPattern:
            if (auto g = midiGenerator (a))
                g->addPattern ("P", 1.0 + (double) (c % 8), um);
            break;
        case Op::setPatternLength:
            if (auto p = pattern (a))
                p->setLengthBeats (0.5 + beat, um);
            break;
        case Op::addNote:
            // With a lyric, which only the singers read, and they sing
            // nothing without one.
            if (auto p = pattern (a))
                p->addNote (beat, 0.25 * (1 + b % 8), 36 + b, 40 + c * 2, um).setLyric (c % 2 == 0 ? "la" : "a", um);
            break;
        case Op::moveNote:
            if (auto n = note())
                n->setStart (beat, um);
            break;
        case Op::setNoteLength:
            if (auto n = note())
                n->setLength (0.125 * (1 + c), um);
            break;
        case Op::setNotePitch:
            if (auto n = note())
                n->setPitch (30 + c * 2, um);
            break;
        case Op::setNoteVelocity:
            if (auto n = note())
                n->setVelocity (1 + c * 3, um);
            break;
        case Op::removeNote:
            if (auto p = pattern (a))
                if (auto n = pick (p->getNotes(), b))
                    p->removeNote (*n, um);
            break;
        case Op::drawController:
            if (auto p = pattern (a))
            {
                // The bend and the wheel for the instruments, the dynamics
                // for the singers.
                const auto controller = b % 3 == 0 ? Pattern::Controller::pitchBend
                                        : b % 3 == 1 ? Pattern::Controller::modWheel
                                                     : Pattern::Controller::singDynamics;
                p->replaceControllerPoints (controller, beat, beat + 1.0,
                                            { { beat, (float) (c % 5) / 5.0f }, { beat + 1.0, (float) (b % 3) / 3.0f } }, um);
            }
            break;
        case Op::addClip:
            if (auto g = midiGenerator (a))
                if (auto p = pick (g->getPatterns(), b))
                    song.getPlaylist().addClip (*g, *p, beat, um);
            break;
        case Op::moveClip:
            if (auto clip = pick (placements, a))
                clip->setStart (beat, um);
            break;
        case Op::setClipLength:
            if (auto clip = pick (placements, a))
                clip->setLength (0.25 + beat, um);
            break;
        case Op::clearClipLength:
            if (auto clip = pick (placements, a))
                clip->clearLength (um);
            break;
        case Op::setClipTranspose:
            if (auto clip = pick (placements, a))
                clip->setTranspose (c - 16, um);
            break;
        case Op::setClipPattern:
            if (auto clip = pick (placements, a))
                if (auto g = song.findGenerator (clip->getGeneratorId()))
                    if (auto p = pick (g->getPatterns(), b))
                        clip->setPatternId (p->getId(), um);
            break;
        case Op::removeClip:
            if (auto clip = pick (placements, a))
                song.getPlaylist().removeClip (*clip, um);
            break;
        case Op::setClipGenerator:
            if (auto clip = pick (placements, a))
                if (auto g = midiGenerator (b))
                    if (auto p = pick (g->getPatterns(), c))
                    {
                        clip->state.setProperty (ids::generatorId, g->getId(), um);
                        clip->setPatternId (p->getId(), um);
                    }
            break;
        case Op::setTempo:
            song.setTempo (60.0 + c * 5.0, um);
            break;
        case Op::addTempoChange:
            song.addTempoChange (1.0 + beat * 4.0, 70.0 + b * 3.0, um);
            break;
        case Op::moveTempoChange:
            if (auto change = pick (song.getTempoChanges(), a))
                change->setStartBeat (1.0 + beat * 4.0, um);
            break;
        case Op::removeTempoChange:
            if (auto change = pick (song.getTempoChanges(), a))
                song.removeTempoChange (*change, um);
            break;
        case Op::addTimeSigChange:
            song.addTimeSigChange (4.0 * (1 + c % 8), { 3 + b % 4, 4 }, um);
            break;
        case Op::setLoopRange:
            song.setLoopRange (beat, beat + 4.0, um);
            break;
        case Op::setMixer:
            if (auto g = pick (generators, a))
            {
                g->setVolumeDb ((float) -c, um);
                g->setPan ((float) (b % 5 - 2) / 2.0f, um);
                g->setMuted (b % 3 == 0, um);
            }
            break;
        case Op::addEffect:
            if (auto g = pick (generators, a))
                g->getEffectChain().addEffect (b % 2 == 0 ? "carveDelay" : "carveEq", nullptr, um);
            break;
        case Op::addAutomation:
            if (auto g = pick (generators, a))
                g->addAutomationLane (AutomationLane::volumeTarget, {}, um).addPoint (beat, (float) (b % 10) / 10.0f, um);
            break;
        case Op::setGroup:
            if (auto g = pick (generators, a))
            {
                auto groups = song.getGroups();
                if (groups.empty())
                    groups.push_back (song.addGroup ("Bus", um));
                g->setGroupId (b % 3 == 0 ? juce::String() : groups.front().getId(), um);
            }
            break;
        case Op::undo:
            um->undo();
            break;
        case Op::redo:
            um->redo();
            break;
        case Op::replaceChildren:
            song.state.copyPropertiesAndChildrenFrom (song.state.createCopy(), um);
            break;
        case Op::toggleAudition:
            if (world.listening.audition || generators.empty())
                world.listening.audition.reset();
            else
            {
                sync::Audition audition;
                for (const auto& g : generators)
                    if (auto p = pick (g.getPatterns(), a + (int) audition.entries.size()))
                        if ((b + (int) audition.entries.size()) % 3 != 0)
                            audition.entries.push_back ({ g.getId(), p->getId() });
                world.listening.audition = audition;
            }
            break;
        case Op::toggleRate:
            world.sampleRate = world.sampleRate > 46000.0 ? 44100.0 : 48000.0;
            break;
        case Op::numOps:
            break;
    }
}

// The song's instances, but singers of the fresh side's own (as
// ModelInstances::singer makes them, under other keys).
class FreshInstances : public sync::CoreInstances
{
public:
    explicit FreshInstances (const Song& s) : song (s), model (s) {}

    sync::CorePluginRef instrument (const juce::String& generatorId) override  { return model.instrument (generatorId); }
    sync::CorePluginRef effect (const juce::String& ownerId, const juce::String& effectId) override
    {
        return model.effect (ownerId, effectId);
    }

    Singer singer (const juce::String& generatorId) override
    {
        const auto generator = song.findGenerator (generatorId);
        if (! generator)
            return {};
        const auto key = "fresh:" + carve::plugins::LiveShared::instrumentKey (generatorId);
        switch (sync::findNoteContent (generator->getType()))
        {
            case sync::NoteContent::voicebankTriggers:
            {
                auto singer = carve::plugins::UtauSinger::forKey (key);
                singer->setVoicebank (generator->getVoicebankFolder());
                singer->setVoiceStyle (generator->getVoiceStyle());
                return { singer.get(), nullptr };
            }
            case sync::NoteContent::modelledTriggers:
            {
                auto singer = carve::plugins::VocalModelSinger::forKey (key);
                if (const char* type = sync::findInstrumentPluginType (generator->getType()))
                    singer->setState (generator->getInternalState (type));
                singer->setEnglish (sync::singsEnglish (generator->getType()));
                return { nullptr, singer.get() };
            }
            case sync::NoteContent::notes:
            case sync::NoteContent::breakTriggers:
            case sync::NoteContent::bassTriggers:
                break;
        }
        return {};
    }

private:
    const Song& song;
    sync::ModelInstances model;
};

juce::String songText (const Song& song, const World& world, sync::ClipCache* cache)
{
    juce::StringArray skipped;
    const auto made = [&]
    {
        if (cache != nullptr)
        {
            sync::ModelInstances instances (song);
            return sync::coreSongOf (song, world.sampleRate, world.listening, instances, skipped, cache);
        }
        FreshInstances instances (song);
        return sync::coreSongOf (song, world.sampleRate, world.listening, instances, skipped);
    }();
    return juce::JSON::toString (sync::coreSongJson (made), true);
}

void checkSequence (World& world)
{
    sync::ClipCache cache;
    for (const auto& step : *rc::gen::container<std::vector<Step>> (genStep()))
    {
        apply (world, step);
        sync::storeMadeUpPluginStates (world.song);
        const auto kept = songText (world.song, world, &cache);
        const auto fresh = songText (world.song, world, nullptr);
        if (kept != fresh)
            RC_LOG() << "after op " << std::get<0> (step) << ": the song made with kept clips differs\n";
        RC_ASSERT (kept == fresh);
    }
}

} // namespace

TEST_CASE ("A song made again with kept clips is the song made afresh", "[sync][reload]")
{
    REQUIRE (rc::check ("from an empty song", [] {
        World world;
        checkSequence (world);
    }));

    REQUIRE (rc::check ("from the demo song", [] {
        World world;
        world.song = buildDemoSong();
        checkSequence (world);
    }));
}

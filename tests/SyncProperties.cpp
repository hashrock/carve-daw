// Properties of what the app plays a song from, kept in step with it.
//
// SongStateProperties.cpp drives the document itself: a generated sequence of
// edits, invariants after every one. That covers the model, and the model is
// only half of what the app is -- the other half is what carve-core is handed
// for it (sync::coreSongOf, sync::ModelInstances) and what LiveSync writes
// beside it, and every bug this file exists because of lived there, back when
// that was a tracktion Edit:
//
//   * saving walked the returns and the generators and not the master, so a
//     limiter on the master came back at its defaults
//   * the mixer's staleness check knew generators and the master and not
//     returns, so a return bus's effect editor closed the moment it opened
//
// Group busses are a fourth kind of owner, and the routing that goes with
// them -- a generator in a group feeds the group's bus, one in none feeds
// the master -- is checked here too.
//
// Both were the same shape: three kinds of owner, enumerated by hand in one
// place and enumerated differently in another. So the sequence here is made of
// the edits that add and remove owners and the things they own, and after
// every one the song carve-core would play is made again and asked whether it
// still agrees with the model (coreSongProblems).
//
// The properties run 100 cases each by default; RC_PARAMS tunes that, as in
// the other files.

#include <bit>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "app/AppSettings.h"
#include "model/SongModel.h"
#include "sync/ClipContent.h"
#include "sync/CoreSong.h"
#include "sync/InstrumentTypes.h"
#include "sync/ModelInstances.h"
#include "sync/SongPlugins.h"
#include "sync/SongTempo.h"
#include "plugins/EffectTargets.h"
#include "plugins/FactoryPresets.h"
#include "plugins/InstrumentTargets.h"
#include "plugins/LiveShared.h"
#include "plugins/Parameter.h"
#include "model/SampleSongs.h"
#include "model/DemoSong.h"
#include "ModelAssertions.h"

namespace
{

using namespace carve::model;
namespace sync = carve::sync;

//==============================================================================
//==============================================================================
// The edits that move an owner or a chain around -- the surface the sync has
// to keep up with. Notes and their timing are SongStateProperties' business;
// nothing here is about them.
enum class Op
{
    addSynth, addDrumSynth, addGabberKick, addAcousticDrums, addElectricBass, addPiano, addWavetable, addBassModel, addSampler, addSoundFont, addUtau, addVocalModel, addBreak, addAudioGenerator, addVisualSampler, removeGenerator,
    // A row dragged up or down: the engine's tracks follow the generator
    // order, matched by stamp, and a visual sampler in between has none.
    moveGenerator,
    addReturn, removeReturn,
    addGroup, removeGroup, setGroup,
    addGeneratorEffect, addReturnEffect, addGroupEffect, addMasterEffect, addMasteringEffect,
    removeEffect, moveEffect, toggleEffect,
    // The master's list holds two chains, so moving within either must leave
    // the other where it is -- and mastering mode bypasses one of them.
    moveMasterEffect, moveMasteringEffect, toggleMasteringEffect, setMasteringActive,
    addPattern, addClip,
    setSend,
    numOps
};

// An op, plus the two numbers that pick which of the things it acts on. Any
// value is legal: an op with nothing to act on is a step that does nothing,
// which is exactly the sequence a user produces by clicking Delete on an empty
// list.
using Step = std::tuple<int, int, int>;
using Steps = std::vector<Step>;

rc::Gen<Step> genStep()
{
    return rc::gen::tuple (rc::gen::inRange (0, (int) Op::numOps),
                           rc::gen::inRange (0, 32),
                           rc::gen::inRange (0, 32));
}

rc::Gen<Steps> genSteps()
{
    return rc::gen::container<Steps> (genStep());
}

int wrapIndex (int index, int size)
{
    return size <= 0 ? 0 : ((index % size) + size) % size;
}

// The effect types a step can insert. Internal ones only: an external plugin
// has no live counterpart on a machine that has never scanned it, which is a
// legitimate state rather than one the invariants should trip over.
const char* effectTypeFor (int index)
{
    static const char* types[] { "carveDelay", "carveLimiter", "carveOvertop",
                                 "reverb", "chorus", "4bandEq" };
    return types[(size_t) wrapIndex (index, 6)];
}

void apply (Song& song, juce::UndoManager& um, bool& mastering, const Step& step)
{
    const auto [rawOp, a, b] = step;
    const auto op = (Op) rawOp;

    um.beginNewTransaction();

    auto generators = song.getGenerators();
    auto returns = song.getReturns();
    auto groups = song.getGroups();

    auto pickGenerator = [&] () -> std::optional<Generator>
    {
        if (generators.empty())
            return std::nullopt;

        return generators[(size_t) wrapIndex (a, (int) generators.size())];
    };

    auto pickReturn = [&] () -> std::optional<Return>
    {
        if (returns.empty())
            return std::nullopt;

        return returns[(size_t) wrapIndex (a, (int) returns.size())];
    };

    auto pickGroup = [&] () -> std::optional<Group>
    {
        if (groups.empty())
            return std::nullopt;

        return groups[(size_t) wrapIndex (b, (int) groups.size())];
    };

    switch (op)
    {
        case Op::addSynth:
            song.addGenerator ("Synth", Generator::synthType, &um);
            break;

        case Op::addDrumSynth:
            song.addGenerator ("Drums", Generator::drumSynthType, &um);
            break;

        case Op::addGabberKick:
            song.addGenerator ("Kick", Generator::gabberKickType, &um);
            break;

        case Op::addAcousticDrums:
            song.addGenerator ("Kit", Generator::acousticDrumsType, &um);
            break;

        case Op::addElectricBass:
            song.addGenerator ("Bass", Generator::electricBassType, &um);
            break;

        case Op::addPiano:
            song.addGenerator ("Piano", Generator::pianoType, &um);
            break;

        case Op::addWavetable:
            song.addGenerator ("Wavetable", Generator::wavetableType, &um);
            break;

        case Op::addBassModel:
            song.addGenerator ("Bass Model", Generator::bassModelType, &um);
            break;

        case Op::addSampler:
            song.addGenerator ("Sampler", Generator::samplerType, &um);
            break;

        case Op::addSoundFont:
            // No file: an empty player is the case every new one passes
            // through, and the one that has to sync without reading anything.
            song.addGenerator ("SoundFont", Generator::soundFontType, &um);
            break;

        case Op::addUtau:
            // No voicebank, like the SoundFont case: what every new singer
            // syncs as before a folder is chosen.
            song.addGenerator ("Singer", Generator::utauType, &um);
            break;

        case Op::addVocalModel:
            // Its own state, like the internal instruments, and triggers in
            // its clips, like the singer above.
            song.addGenerator ("Vocal", Generator::vocalModelType, &um);
            break;

        case Op::addBreak:
            // No loop, like the two above.
            song.addGenerator ("Break", Generator::breakType, &um);
            break;

        case Op::addAudioGenerator:
            song.addGenerator ("Audio", Generator::audioType, &um);
            break;

        case Op::addVisualSampler:
            // No track at all: every generator after it must still find its
            // own, and the effects, sends and groups the other ops give it
            // must reach nothing.
            song.addGenerator ("Visual", Generator::visualSamplerType, &um);
            break;

        case Op::removeGenerator:
            if (auto generator = pickGenerator())
                song.removeGenerator (*generator, &um);
            break;

        case Op::moveGenerator:
            if (auto generator = pickGenerator())
                song.moveGenerator (*generator, b % juce::jmax (1, song.getNumGenerators()), &um);
            break;

        case Op::addReturn:
            song.addReturn ("Bus", &um);
            break;

        case Op::removeReturn:
            if (auto bus = pickReturn())
                song.removeReturn (*bus, &um);
            break;

        case Op::addGroup:
            song.addGroup ("Group", &um);
            break;

        case Op::removeGroup:
            if (auto group = pickGroup())
                song.removeGroup (*group, &um);
            break;

        case Op::setGroup:
            // Into a group, or out of whatever it is in: both are the same
            // edit, and a generator dropped out of a group has to leave the
            // Edit's routing behind it.
            if (auto generator = pickGenerator())
            {
                if (auto group = pickGroup(); group && (a % 3) != 0)
                    generator->setGroupId (group->getId(), &um);
                else
                    generator->setGroupId ({}, &um);
            }
            break;

        case Op::addGroupEffect:
            if (auto group = pickGroup())
                group->getEffectChain().addEffect (effectTypeFor (b), nullptr, &um);
            break;

        case Op::addGeneratorEffect:
            if (auto generator = pickGenerator())
                generator->getEffectChain().addEffect (effectTypeFor (b), nullptr, &um);
            break;

        case Op::addReturnEffect:
            if (auto bus = pickReturn())
                bus->getEffectChain().addEffect (effectTypeFor (b), nullptr, &um);
            break;

        case Op::addMasterEffect:
            song.getMasterBus().getEffectChain().addEffect (effectTypeFor (b), nullptr, &um);
            break;

        case Op::addMasteringEffect:
            song.getMasteringChain().getEffectChain().addEffect (effectTypeFor (b), nullptr, &um);
            break;

        case Op::moveMasterEffect:
        {
            auto chain = song.getMasterBus().getEffectChain();

            if (const auto effects = chain.getEffects(); ! effects.empty())
                chain.moveEffect (effects[(size_t) wrapIndex (b, (int) effects.size())],
                                  wrapIndex (a, (int) effects.size()), &um);
            break;
        }

        case Op::moveMasteringEffect:
        {
            auto chain = song.getMasteringChain().getEffectChain();

            if (const auto effects = chain.getEffects(); ! effects.empty())
                chain.moveEffect (effects[(size_t) wrapIndex (b, (int) effects.size())],
                                  wrapIndex (a, (int) effects.size()), &um);
            break;
        }

        case Op::toggleMasteringEffect:
            if (const auto effects = song.getMasteringChain().getEffectChain().getEffects(); ! effects.empty())
            {
                auto effect = effects[(size_t) wrapIndex (b, (int) effects.size())];
                effect.setEnabled (! effect.isEnabled(), &um);
            }
            break;

        case Op::setMasteringActive:
            // Not a song edit -- nothing to undo -- but what plays next has
            // to honour it all the same.
            mastering = (a % 2) == 0;
            break;

        case Op::removeEffect:
        {
            // Whichever chain the first number lands in, counting the
            // generators, then the groups, then the returns, then the master
            // and the mastering chain as two more.
            const auto chains = (int) generators.size() + (int) groups.size()
                                 + (int) returns.size() + 2;
            const auto which = wrapIndex (a, chains);

            if (which < (int) generators.size())
            {
                auto chain = generators[(size_t) which].getEffectChain();

                if (const auto effects = chain.getEffects(); ! effects.empty())
                    chain.removeEffect (effects[(size_t) wrapIndex (b, (int) effects.size())], &um);
            }
            else if (which < (int) (generators.size() + groups.size()))
            {
                auto chain = groups[(size_t) (which - (int) generators.size())].getEffectChain();

                if (const auto effects = chain.getEffects(); ! effects.empty())
                    chain.removeEffect (effects[(size_t) wrapIndex (b, (int) effects.size())], &um);
            }
            else if (which < (int) (generators.size() + groups.size() + returns.size()))
            {
                auto chain = returns[(size_t) (which - (int) generators.size() - (int) groups.size())].getEffectChain();

                if (const auto effects = chain.getEffects(); ! effects.empty())
                    chain.removeEffect (effects[(size_t) wrapIndex (b, (int) effects.size())], &um);
            }
            else if (which == chains - 2)
            {
                auto chain = song.getMasterBus().getEffectChain();

                if (const auto effects = chain.getEffects(); ! effects.empty())
                    chain.removeEffect (effects[(size_t) wrapIndex (b, (int) effects.size())], &um);
            }
            else
            {
                auto chain = song.getMasteringChain().getEffectChain();

                if (const auto effects = chain.getEffects(); ! effects.empty())
                    chain.removeEffect (effects[(size_t) wrapIndex (b, (int) effects.size())], &um);
            }

            break;
        }

        case Op::moveEffect:
            if (auto generator = pickGenerator())
                if (const auto effects = generator->getEffectChain().getEffects(); ! effects.empty())
                    generator->getEffectChain().moveEffect (effects[(size_t) wrapIndex (b, (int) effects.size())],
                                                            wrapIndex (a, (int) effects.size()), &um);
            break;

        case Op::toggleEffect:
            if (auto generator = pickGenerator())
                if (const auto effects = generator->getEffectChain().getEffects(); ! effects.empty())
                {
                    auto effect = effects[(size_t) wrapIndex (b, (int) effects.size())];
                    effect.setEnabled (! effect.isEnabled(), &um);
                }
            break;

        // Not on an audio row: it plays files, and no gesture gives it a
        // pattern (PlaylistComponent::patternForRow) -- the same rule
        // SongStateProperties' driver keeps, and one findModelProblems
        // holds the song to. The model would hang one on it all the same.
        case Op::addPattern:
            if (auto generator = pickGenerator(); generator && ! generator->isAudio())
                generator->createPattern (&um, 4.0);
            break;

        case Op::addClip:
            if (auto generator = pickGenerator(); generator && ! generator->isAudio())
                if (const auto patterns = generator->getPatterns(); ! patterns.empty())
                    song.getPlaylist().addClip (*generator,
                                                patterns[(size_t) wrapIndex (b, (int) patterns.size())],
                                                (double) wrapIndex (b, 8), &um);
            break;

        case Op::setSend:
            if (auto generator = pickGenerator())
                if (auto bus = pickReturn())
                    generator->setSendGain (bus->getId(), -6.0f, &um);
            break;

        case Op::numOps:
            break;
    }
}

juce::String describe (const std::vector<juce::String>& problems)
{
    juce::String text;

    for (const auto& problem : problems)
        text += "\n  " + problem;

    return text;
}

// What carve-core is handed for the song, as the app's playback asks for it.
juce::var coreSong (const Song& song, bool mastering)
{
    sync::ModelInstances instances (song);
    juce::StringArray skipped;
    return sync::coreSongJson (sync::coreSongOf (song, 48000.0, { sync::Listening::Mastering (mastering) }, instances, skipped));
}

// Where the song carve-core would play disagrees with the model: a sounding
// generator without its track (or a track for something else), an owner's
// chain not as the model has it, an effect whose settings nothing can find,
// a generator routed past its group, a send to no return.
std::vector<juce::String> coreSongProblems (const Song& song, bool mastering)
{
    std::vector<juce::String> problems;
    const auto core = coreSong (song, mastering);
    sync::ModelInstances instances (song);

    auto checkChain = [&] (const juce::String& owner, const juce::String& ownerId, const juce::var& effects,
                           std::vector<Effect> wanted)
    {
        std::erase_if (wanted, [] (const Effect& e) { return ! e.isEnabled(); });
        const auto* list = effects.getArray();
        const int count = list != nullptr ? list->size() : 0;

        if (count != (int) wanted.size())
        {
            problems.push_back (owner + ": " + juce::String (count) + " effects, the model has " + juce::String ((int) wanted.size()));
            return;
        }

        for (int i = 0; i < count; ++i)
        {
            const auto id = (*list)[i]["effect"].toString();
            if (id != wanted[(size_t) i].getId())
                problems.push_back (owner + ": effect " + juce::String (i) + " is " + id + ", not " + wanted[(size_t) i].getId());
            if (! instances.effect (ownerId, id).exists())
                problems.push_back (owner + ": nothing plays effect " + id);
        }
    };

    const auto sounding = song.getSoundingGenerators();
    const auto* tracks = core["tracks"].getArray();
    const int trackCount = tracks != nullptr ? tracks->size() : 0;

    if (trackCount != (int) sounding.size())
        problems.push_back (juce::String (trackCount) + " tracks for " + juce::String ((int) sounding.size()) + " sounding generators");

    for (int i = 0; i < juce::jmin (trackCount, (int) sounding.size()); ++i)
    {
        const auto& track = (*tracks)[i];
        const auto& generator = sounding[(size_t) i];
        const auto owner = "track " + juce::String (i);

        if (track["id"].toString() != generator.getId())
        {
            problems.push_back (owner + " is " + track["id"].toString() + ", not " + generator.getId());
            continue;
        }

        if (! generator.isAudio() && ! instances.instrument (generator.getId()).exists())
            problems.push_back (owner + ": nothing plays its instrument");

        checkChain (owner, generator.getId(), track["effects"], generator.getEffectChain().getEffects());

        const auto group = song.findGroup (generator.getGroupId()) ? generator.getGroupId() : juce::String();
        if (track["group"].toString() != group)
            problems.push_back (owner + ": routed to '" + track["group"].toString() + "', not '" + group + "'");

        if (const auto* sends = track["sends"].getArray())
            for (const auto& send : *sends)
                if (! song.findReturn (send["to"].toString()))
                    problems.push_back (owner + ": a send to no return");
    }

    auto checkBusses = [&] (const char* key, const char* kind, auto busses, auto&& idOf)
    {
        const auto* list = core[key].getArray();
        const int count = list != nullptr ? list->size() : 0;
        if (count != (int) busses.size())
        {
            problems.push_back (juce::String (count) + " " + key + " for " + juce::String ((int) busses.size()));
            return;
        }
        for (int i = 0; i < count; ++i)
        {
            const auto& bus = busses[(size_t) i];
            if ((*list)[i]["id"].toString() != bus.getId())
                problems.push_back (juce::String (key) + " " + juce::String (i) + " is not " + bus.getId());
            checkChain (juce::String (kind) + " " + bus.getId(), idOf (bus), (*list)[i]["effects"], bus.getEffectChain().getEffects());
        }
    };
    checkBusses ("groups", "group", song.getGroups(), [] (const auto& g) { return "group:" + g.getId(); });
    checkBusses ("returns", "return", song.getReturns(), [] (const auto& r) { return "return:" + r.getId(); });

    // The master's chain, then the mastering chain's -- heard only in
    // mastering mode.
    auto master = song.getMasterBus().getEffectChain().getEffects();
    if (mastering)
        for (const auto& e : song.getMasteringChain().getEffectChain().getEffects())
            master.push_back (e);
    checkChain ("master", {}, core["masterEffects"], master);

    return problems;
}

} // namespace

//==============================================================================
TEST_CASE ("What carve-core plays agrees with the song that made it", "[sync]")
{
    REQUIRE (rc::check ("no chain is left behind, whoever owns it", [] {
        auto song = Song::create ("Properties");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        bool mastering = false;

        for (const auto& step : *genSteps())
        {
            apply (song, um, mastering, step);
            sync::storeMadeUpPluginStates (song);
            carve::test::requireNoModelProblems (song);

            const auto problems = coreSongProblems (song, mastering);

            if (! problems.empty())
                RC_LOG() << describe (problems).toStdString();

            RC_ASSERT (problems.empty());
        }
    }));
}

TEST_CASE ("Undoing a sequence leaves a song carve-core still agrees with", "[sync][undo]")
{
    REQUIRE (rc::check ("walking back is as valid as walking forward", [] {
        auto song = Song::create ("Properties");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        bool mastering = false;

        for (const auto& step : *genSteps())
        {
            apply (song, um, mastering, step);
            sync::storeMadeUpPluginStates (song);
        }

        while (um.undo())
        {
            sync::storeMadeUpPluginStates (song);
            carve::test::requireNoModelProblems (song);

            const auto problems = coreSongProblems (song, mastering);

            if (! problems.empty())
                RC_LOG() << describe (problems).toStdString();

            RC_ASSERT (problems.empty());
        }
    }));
}

//==============================================================================
// The other direction: what a plugin's window sets has to land in the song,
// or it is not in the file. A capture once copied it back, and the master
// chain was missed for as long as that existed; now every window writes the
// song itself, on the tree LiveSync writes for every plugin of every chain
// (storeMadeUpPluginStates) -- the same tree carve-core plays from.
TEST_CASE ("What the windows set is in the song", "[sync][capture]")
{
    REQUIRE (rc::check ("every chain's settings are written into the song", [] {
        auto song = Song::create ("Capture");
        juce::UndoManager um (1000 * 1000 * 1000, 1);

        // One of every kind of owner, each with a chain on it.
        const auto generatorCount = *rc::gen::inRange (1, 4);
        const auto returnCount = *rc::gen::inRange (1, 3);
        const auto effectsPerChain = *rc::gen::inRange (1, 4);

        for (int i = 0; i < generatorCount; ++i)
            song.addGenerator ("G" + juce::String (i), Generator::synthType, &um);

        for (int i = 0; i < returnCount; ++i)
            song.addReturn ("R" + juce::String (i), &um);

        for (auto generator : song.getGenerators())
            for (int i = 0; i < effectsPerChain; ++i)
                generator.getEffectChain().addEffect (effectTypeFor (i), nullptr, &um);

        for (auto bus : song.getReturns())
            for (int i = 0; i < effectsPerChain; ++i)
                bus.getEffectChain().addEffect (effectTypeFor (i), nullptr, &um);

        for (int i = 0; i < effectsPerChain; ++i)
            song.getMasterBus().getEffectChain().addEffect (effectTypeFor (i), nullptr, &um);

        for (int i = 0; i < effectsPerChain; ++i)
            song.getMasteringChain().getEffectChain().addEffect (effectTypeFor (i), nullptr, &um);

        // Bypassed or not, a mastering effect's settings are the song's.
        const bool mastering = *rc::gen::arbitrary<bool>();
        sync::storeMadeUpPluginStates (song);
        RC_ASSERT (coreSongProblems (song, mastering).empty());

        // A mark through every effect's window, the way a window's switch
        // writes one (ModelBound::writeSetting)...
        static const juce::Identifier marker ("carveTestMark");
        int mark = 0;
        sync::forEachEffect (song, [&] (Effect effect)
        {
            carve::plugins::EffectTarget target ({ carve::plugins::LiveShared::effectKey (effect.getId()),
                                                   effect.getInternalState(), &um });
            target.writeSetting (marker, ++mark, "Mark");
        });

        RC_ASSERT (mark > 0);

        // ...and every one of them is in the song, and in what carve-core
        // plays it from.
        int found = 0;
        sync::ModelInstances instances (song);
        sync::forEachEffect (song, [&] (Effect effect)
        {
            const auto stored = effect.getInternalState();
            RC_ASSERT (stored.isValid());
            RC_ASSERT (stored.hasProperty (marker));
            RC_ASSERT (instances.effect ({}, effect.getId()).state == stored);
            ++found;
        });

        RC_ASSERT (found == mark);
    }));
}

//==============================================================================
// The MIDI controller events of a generator's clips, as carve-core is handed
// them (ClipContent.h): beat and value, in order.
namespace
{
std::vector<std::tuple<double, int, int>> controllersOf (const Song& song, const Generator& generator)
{
    std::vector<std::tuple<double, int, int>> events;
    const auto tempo = sync::tempoSequenceOf (song);

    for (const auto& clip : sync::detail::compileClips (song, generator, tempo, nullptr, nullptr))
        for (const auto& c : clip.controllers)
            events.emplace_back (clip.startBeat + c.beat, c.type, c.value);

    std::sort (events.begin(), events.end());
    return events;
}
}

// A clip moved before the song's start plays its pattern from there: what is
// left sounds where it did in the pattern, that much sooner, and moving it
// back plays all of it again.
TEST_CASE ("A clip that leaves its pattern's head out plays the rest", "[sync]")
{
    auto song = Song::create ("Offset");
    song.setTempo (120.0, nullptr);
    auto synth = song.addGenerator ("Lead", Generator::synthType, nullptr);
    auto pattern = synth.createPattern (nullptr, 16.0);

    for (int beat = 0; beat < 16; ++beat)
        pattern.addNote (beat, 1.0, 40 + beat, 100, nullptr);

    auto clip = song.getPlaylist().addClip (synth, pattern, 0.0, nullptr);

    auto played = [&]
    {
        std::vector<std::pair<double, int>> notes;

        for (const auto& compiled : sync::detail::compileClips (song, synth, sync::tempoSequenceOf (song), nullptr, nullptr))
            for (const auto& note : compiled.notes)
                notes.emplace_back (compiled.startBeat + note.startBeats, note.pitch);

        std::sort (notes.begin(), notes.end());
        return notes;
    };

    const auto whole = played();
    REQUIRE (whole.size() == 16);

    PlaylistItem (clip.state).moveHeadTo (-1.5, song, nullptr);   // three beats
    const auto rest = played();
    REQUIRE (rest.size() == 13);

    for (size_t i = 0; i < rest.size(); ++i)
    {
        CHECK (std::abs (rest[i].first - (whole[i + 3].first - 3.0)) < 1.0e-9);
        CHECK (rest[i].second == whole[i + 3].second);
    }

    PlaylistItem (clip.state).moveHeadTo (0.0, song, nullptr);
    CHECK (played() == whole);
}

// A pattern's pitch-wheel curve reaches its clips as controller events, back
// at rest by the end, and only on an instrument that reads the wheel.
TEST_CASE ("A drawn bend is played as the pitch wheel", "[sync][controllers]")
{
    auto song = Song::create ("Bend");
    juce::UndoManager um;
    auto synth = song.addGenerator ("Lead", Generator::synthType, &um);
    auto kit = song.addGenerator ("Kit", Generator::drumKitType, &um);

    for (auto generator : { synth, kit })
    {
        auto pattern = generator.createPattern (&um, 4.0);
        pattern.addNote (0.0, 4.0, 60, 100, &um);
        pattern.replaceControllerPoints (Pattern::Controller::pitchBend, 1.0, 2.0,
                                         { { 1.0, 0.0f }, { 2.0, 1.0f } }, &um);
        song.getPlaylist().addClip (generator, pattern, 0.0, &um);
    }

    const auto bend = controllersOf (song, synth);
    REQUIRE (bend.size() > 10);   // a glide, not a jump
    CHECK (std::get<2> (bend.front()) == 8192);
    CHECK (std::any_of (bend.begin(), bend.end(), [] (const auto& e) { return std::get<2> (e) == 16383; }));
    CHECK (std::get<2> (bend.back()) == 8192);
    CHECK (std::get<0> (bend.back()) < 4.0);

    for (size_t i = 1; i < bend.size(); ++i)
    {
        CHECK (std::get<1> (bend[i]) == std::get<1> (bend[0]));   // one controller: the wheel
        CHECK (std::get<2> (bend[i]) != std::get<2> (bend[i - 1]));   // no event that changes nothing
    }

    CHECK (controllersOf (song, kit).empty());
}

// A singer's drawn dynamics reach its clips as CC 11 (Expression), in whole
// steps, back at 0 dB by the end; nothing else is sent them.
TEST_CASE ("A singer's drawn dynamics are played as Expression", "[sync][controllers]")
{
    auto song = Song::create ("Dynamics");
    juce::UndoManager um;
    auto singer = song.addGenerator ("Vocal", Generator::utauType, &um);
    auto synth = song.addGenerator ("Lead", Generator::synthType, &um);

    for (auto generator : { singer, synth })
    {
        auto pattern = generator.createPattern (&um, 4.0);
        pattern.addNote (0.0, 4.0, 60, 100, &um);
        pattern.replaceControllerPoints (Pattern::Controller::singDynamics, 1.0, 3.0,
                                         { { 1.0, 0.0f }, { 2.0, -24.0f }, { 3.0, -12.0f } }, &um);
        song.getPlaylist().addClip (generator, pattern, 0.0, &um);
    }

    const auto rest = Pattern::dynamicsRestStep << 7;
    const auto expression = controllersOf (song, singer);
    REQUIRE (expression.size() > 10);
    CHECK (std::get<2> (expression.front()) == rest);
    CHECK (std::any_of (expression.begin(), expression.end(), [] (const auto& e) { return std::get<2> (e) == 0; }));
    CHECK (std::get<2> (expression.back()) == rest);

    for (const auto& [beat, type, value] : expression)
    {
        CHECK (type == 11);
        CHECK ((value & 127) == 0);   // whole steps: the engine sends value >> 7
    }

    CHECK (controllersOf (song, synth).empty());
}

//==============================================================================
// A factory preset is the plugin's tree like any other setting, so it has to
// survive what every setting does: a save and a reload -- and still be
// recognised as the preset it was. And what a preset leaves alone (how the
// part is played) stays where it was.
TEST_CASE ("Factory presets come back as themselves after a save and reload", "[sync][presets]")
{
    namespace presets = carve::plugins::presets;

    for (const auto* type : { Generator::synthType, Generator::drumSynthType, Generator::gabberKickType,
                              Generator::acousticDrumsType, Generator::electricBassType, Generator::pianoType,
                              Generator::bassModelType, Generator::vocalModelType,
                              Generator::wavetableType })
    {
        auto song = Song::create ("Presets");
        juce::UndoManager um;
        auto generator = song.addGenerator ("G", type, nullptr);
        sync::storeMadeUpPluginStates (song);   // LiveSync's, as the window opens on it

        const char* pluginType = sync::findInstrumentPluginType (type);
        REQUIRE (pluginType != nullptr);
        auto stored = generator.getInternalState (pluginType);
        REQUIRE (stored.isValid());
        carve::plugins::EffectTarget target ({ carve::plugins::LiveShared::instrumentKey (generator.getId()), stored, &um });

        const auto names = presets::getFactoryPresetNames (pluginType);
        INFO (type);
        CHECK (names.size() >= 6);

        // A setting of the part's own, which no preset may touch.
        static const juce::Identifier technique ("technique"), pedal ("pedal"), legato ("legato");
        const auto keep = juce::String (type) == Generator::electricBassType ? technique
                        : juce::String (type) == Generator::pianoType        ? pedal
                        : juce::String (type) == Generator::bassModelType    ? legato
                                                                             : juce::Identifier();
        const juce::var kept = juce::String (type) == Generator::electricBassType ? juce::var ("slide") : juce::var (1.0);

        if (keep.isValid())
            stored.setProperty (keep, kept, nullptr);

        for (int i = 0; i < names.size(); ++i)
        {
            INFO (names[i]);
            REQUIRE (presets::applyFactoryPreset (target, i));
            CHECK (presets::findMatchingFactoryPreset (target) == i);

            if (keep.isValid())
                CHECK (stored[keep] == kept);

            sync::storeHostedPluginStates (song);
            const auto reloaded = Song::fromXml (song.toXmlString());
            REQUIRE (reloaded.has_value());

            const auto reloadedState = sync::ModelInstances (*reloaded).instrument (reloaded->getGenerator (0).getId()).state;
            REQUIRE (reloadedState.isValid());
            carve::plugins::EffectTarget again ({ {}, reloadedState, nullptr });
            CHECK (presets::findMatchingFactoryPreset (again) == i);
        }
    }
}

// The singer's Character menu sets a subset of the knobs a voice preset sets,
// from the same list; picking one must read back as that one. On what the
// window edits: the generator's tree in the song, through its history.
TEST_CASE ("A singer's character reads back as itself", "[sync][presets]")
{
    auto song = Song::create ("Characters");
    juce::UndoManager um;
    auto generator = song.addGenerator ("V", Generator::vocalModelType, &um);
    generator.setInternalState (juce::ValueTree ("PLUGIN").setProperty ("type", carve::plugins::VocalModelTarget::xmlTypeName, nullptr), &um);

    carve::plugins::VocalModelTarget singer ({ carve::plugins::LiveShared::instrumentKey (generator.getId()),
                                               generator.getInternalState (carve::plugins::VocalModelTarget::xmlTypeName), &um });

    for (int i = 0; i < carve::voice::vocal::numCharacters; ++i)
    {
        singer.applyCharacter (i);
        CHECK (singer.findCurrentCharacter() == i);
    }
}

//==============================================================================
// A visual sampler has no track: the generators either side of it keep
// theirs, found by id, and nothing carve-core plays is its.
TEST_CASE ("A visual sampler gets no track", "[sync][visual]")
{
    auto song = Song::create ("Video");
    juce::UndoManager um;
    auto lead = song.addGenerator ("Lead", Generator::synthType, &um);
    auto visual = song.addGenerator ("Visual", Generator::visualSamplerType, &um);
    auto kit = song.addGenerator ("Kit", Generator::drumKitType, &um);

    song.getPlaylist().addVisualClip (visual, juce::File ("/tmp/a.png"), 0.0, 4.0, &um);

    const auto core = coreSong (song, false);
    const auto* tracks = core["tracks"].getArray();
    REQUIRE (tracks != nullptr);
    REQUIRE (tracks->size() == 2);
    CHECK ((*tracks)[0]["id"].toString() == lead.getId());
    CHECK ((*tracks)[1]["id"].toString() == kit.getId());
    CHECK (coreSongProblems (song, false).empty());

    CHECK (song.getSoundingGenerators().size() == 2);
    CHECK (! visual.makesSound());
    CHECK (! visual.playsPatterns());

    song.removeGenerator (visual, &um);
    CHECK (coreSongProblems (song, false).empty());
}

// A ducker is played by carve-core itself, handed its kick's notes in its
// settings: a note moved changes only them, so a playing ducker is handed the
// new notes (native.rs, adopt) rather than made again.
TEST_CASE ("A ducker follows its kick's notes in its settings", "[sync][ducker]")
{
    auto song = Song::create ("Pump");
    juce::UndoManager um;
    auto kick = song.addGenerator ("Kick", Generator::gabberKickType, &um);
    auto bass = song.addGenerator ("Bass", Generator::synthType, &um);
    auto kickPattern = kick.addPattern ("Kick", 4.0, &um);
    auto moved = kickPattern.addNote (1.0, 0.25, 36, 120, &um);
    kickPattern.addNote (0.0, 0.25, 36, 120, &um);
    song.getPlaylist().addClip (kick, kickPattern, 0.0, &um);
    song.getPlaylist().addClip (bass, bass.addPattern ("Bass", 4.0, &um), 0.0, &um);
    auto ducker = bass.getEffectChain().addEffect (Effect::duckerType, nullptr, &um);
    REQUIRE (song.setDuckerTrigger (ducker, kick.getId(), &um));

    auto duckerSpec = [&]
    {
        const auto core = coreSong (song, false);
        for (const auto& track : *core["tracks"].getArray())
            if (track["id"].toString() == bass.getId())
                return track["effects"][0];
        return juce::var();
    };
    auto events = [] (const juce::var& spec)
    {
        std::vector<double> out;
        if (const auto* list = spec["settings"]["events"].getArray())
            for (const auto& v : *list)
                out.push_back (v.toString().getDoubleValue());
        return out;
    };
    auto near = [] (const std::vector<double>& a, const std::vector<double>& b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (std::abs (a[i] - b[i]) > 1.0e-12)
                return false;
        return true;
    };
    auto identity = [] (juce::var spec)
    {
        auto copy = juce::JSON::parse (juce::JSON::toString (spec));
        copy.getDynamicObject()->removeProperty ("settings");
        return juce::JSON::toString (copy);
    };

    const auto before = duckerSpec();
    CHECK (before["type"].toString() == "native");
    CHECK (before["plugin"].toString() == "carveDucker");
    CHECK (! before.hasProperty ("sidechain"));
    const auto beat = 1.0 / song.getTempo() * 60.0;
    CHECK (near (events (before), { 0.0, beat, beat, beat }));

    moved.setStart (2.0, &um);
    const auto after = duckerSpec();
    CHECK (identity (after) == identity (before));
    CHECK (near (events (after), { 0.0, beat, 2.0 * beat, beat }));

    // No kick: nothing to follow, and it passes the sound through.
    REQUIRE (song.setDuckerTrigger (ducker, {}, &um));
    CHECK (events (duckerSpec()).empty());
    CHECK (identity (duckerSpec()) == identity (before));
}

// The engine's table of instrument plugins and the model's type table agree:
// every instrument type has a plugin to be played by, and nothing else does.
// A type added to one and forgotten in the other would play silence.
TEST_CASE ("Every instrument type has its instrument plugin", "[sync][types]")
{
    const juce::StringArray types { Generator::synthType, Generator::wavetableType, Generator::drumSynthType,
                                    Generator::gabberKickType, Generator::acousticDrumsType,
                                    Generator::electricBassType, Generator::pianoType, Generator::bassModelType,
                                    Generator::vocalModelType, Generator::vocalModelEnType, Generator::samplerType,
                                    Generator::drumKitType, Generator::soundFontType, Generator::sfzType, Generator::utauType,
                                    Generator::breakType, Generator::pluginType, Generator::audioType,
                                    Generator::referenceType, Generator::visualSamplerType,
                                    Generator::visualPianoRollType, Generator::visualSpectrumType,
                                    Generator::visualTextType, Generator::visualColourType,
                                    Generator::visualPortraitType };

    for (const auto& type : types)
    {
        INFO (type);
        const bool instrument = getGeneratorTypeInfo (type).family == GeneratorFamily::instrument;
        CHECK ((sync::findInstrumentPluginType (type) != nullptr) == instrument);

        // What the roll offers on a note is what the clip compiler sends: a
        // bar for play modes or techniques nothing reads would do nothing, and
        // a compiler reading a field the roll hides could never be told it.
        const auto& info = getGeneratorTypeInfo (type);
        const auto content = sync::findNoteContent (type);
        using Content = sync::NoteContent;
        CHECK (info.readsPlayModes == (content == Content::breakTriggers));
        CHECK (info.readsTechniques == (content == Content::bassTriggers));
        CHECK (info.singsLyrics == (content == Content::voicebankTriggers || content == Content::modelledTriggers));

        // Which types a tempo change sends back to a full sync: the singers
        // and the break, as before the table said so.
    }

    // And each built-in one is what carve-core is handed for its generator.
    auto song = Song::create ("Types");
    juce::UndoManager um;

    for (const auto& type : types)
        if (getGeneratorTypeInfo (type).family == GeneratorFamily::instrument && type != Generator::pluginType)
            song.addGenerator (type, type, &um);

    sync::ModelInstances instances (song);
    for (const auto& generator : song.getSoundingGenerators())
    {
        INFO (generator.getType());
        const auto ref = instances.instrument (generator.getId());
        REQUIRE (ref.state.isValid());
        CHECK (ref.state["type"].toString() == sync::findInstrumentPluginType (generator.getType()));
    }
}

//==============================================================================
// Every setting of Carve's instruments is an edit of the song (m3-13a2: no
// capture copies a plugin's own tree back), through the song's history, which
// is full of edits it must not disturb -- it remembers a child by its index.
// It once lost a synth's sound: tweak it, replace it with a wavetable, save,
// undo, save, reopen. A setting here is a mark written as a window writes one
// (ModelBound::writeSetting); what plays is what carve-core is handed
// (ModelInstances), after LiveSync's step (storeMadeUpPluginStates).
namespace
{
const juce::Identifier knobMark ("carveTestKnob");

juce::ValueTree liveInstrument (const Song& song)
{
    return sync::ModelInstances (song).instrument (song.getGenerator (0).getId()).state;
}

juce::var liveKnob (const Song& song)
{
    return liveInstrument (song)[knobMark];
}

void turnKnob (Song& song, juce::UndoManager& um, int value)
{
    const auto generator = song.getGenerator (0);
    const auto stored = generator.getInternalState (sync::findInstrumentPluginType (generator.getType()));
    if (! stored.isValid())
        return;
    carve::plugins::EffectTarget target ({ carve::plugins::LiveShared::instrumentKey (generator.getId()), stored, &um });
    target.writeSetting (knobMark, value, "Knob");
}

enum { turnStep, storeStep, replaceStep, undoStep, redoStep, addPatternStep, numSteps };

void runStep (int step, Song& song, Generator& generator, juce::UndoManager& um, int& nextKnob)
{
    switch (step)
    {
        case turnStep:       turnKnob (song, um, ++nextKnob); break;
        case storeStep:      sync::storeHostedPluginStates (song); break;   // a save, a duplicate
        case replaceStep:
            sync::storeHostedPluginStates (song);
            um.beginNewTransaction();
            generator.replaceInstrument (generator.getType() == Generator::synthType ? Generator::wavetableType
                                                                                  : Generator::synthType,
                                         nullptr, &um);
            break;
        case undoStep:       um.undo(); break;
        case redoStep:       um.redo(); break;
        case addPatternStep:
            um.beginNewTransaction();
            generator.createPattern (&um, 4.0);
            break;
        default: break;
    }
}
} // namespace

TEST_CASE ("A save keeps the settings the instrument was playing with, whatever was undone", "[sync][capture][undo]")
{
    REQUIRE (rc::check ("save, reopen: the same instrument at the same settings", [] {
        auto song = Song::create ("Knobs");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        auto generator = song.addGenerator ("Lead", Generator::synthType, nullptr);
        generator.createPattern (nullptr, 4.0);
        sync::storeMadeUpPluginStates (song);
        int nextKnob = 0;

        for (const auto step : *rc::gen::container<std::vector<int>> (rc::gen::inRange (0, (int) numSteps)))
        {
            runStep (step, song, generator, um, nextKnob);
            sync::storeMadeUpPluginStates (song);
            carve::test::requireNoModelProblems (song);

            // One INSTRUMENT holder per type, however the history went.
            juce::StringArray types;
            for (const auto& child : generator.state)
                if (child.hasType (ids::INSTRUMENT))
                {
                    const auto type = child.getChildWithName ("PLUGIN")[ids::type].toString();
                    RC_ASSERT (! types.contains (type));
                    types.add (type);
                }
        }

        // Save and reopen.
        const auto heard = liveKnob (song);
        const auto type = generator.getType();
        sync::storeHostedPluginStates (song);

        auto reloaded = Song::fromXml (song.toXmlString());
        RC_ASSERT (reloaded.has_value());
        sync::dropStaleInstrumentStates (*reloaded);
        carve::test::requireNoModelProblems (*reloaded);
        RC_ASSERT (reloaded->getGenerator (0).getNumInternalStates() <= 1);

        RC_ASSERT (reloaded->getGenerator (0).getType() == type);
        RC_ASSERT (liveKnob (*reloaded) == heard);
    }));
}

// An instrument an undo or redo brings back plays what the song keeps for its
// type -- the settings last written for it, as far as the history has been
// wound (#153, and spec/document.qnt's knobsKept).
TEST_CASE ("Undo and redo bring an instrument back with the settings the song keeps for it", "[sync][capture][undo]")
{
    REQUIRE (rc::check ("each instrument plays its stored settings", [] {
        auto song = Song::create ("Knobs");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        auto generator = song.addGenerator ("Lead", Generator::synthType, nullptr);
        generator.createPattern (nullptr, 4.0);
        sync::storeMadeUpPluginStates (song);
        int nextKnob = 0;

        for (const auto step : *rc::gen::container<std::vector<int>> (rc::gen::inRange (0, (int) numSteps)))
        {
            runStep (step, song, generator, um, nextKnob);
            sync::storeMadeUpPluginStates (song);
            carve::test::requireNoModelProblems (song);

            const auto live = liveInstrument (song);
            RC_ASSERT (live.isValid());
            RC_ASSERT (live == generator.getInternalState (live["type"].toString()));
        }
    }));
}

// What "unsaved" compares: the song as it is (with the external plugins'
// own states read into a copy). A knob is a difference; automation is not,
// because playback moves only what carve-core holds, never the song.
TEST_CASE ("A knob turned is an unsaved change", "[sync][capture][dirty]")
{
    auto song = Song::create ("Dirty");
    juce::UndoManager um;
    auto generator = song.addGenerator ("Lead", Generator::synthType, nullptr);
    sync::storeMadeUpPluginStates (song);

    auto captured = [&]
    {
        auto document = song.state.createCopy();
        sync::storeHostedPluginStates (Song (document));
        return document;
    };

    const auto stored = generator.getInternalState (sync::findInstrumentPluginType (Generator::synthType));
    REQUIRE (stored.isValid());
    carve::plugins::EffectTarget target ({ carve::plugins::LiveShared::instrumentKey (generator.getId()), stored, &um });
    REQUIRE (target.getNumParameters() >= 2);
    auto& turned = target.getParameter (0);
    const auto was = turned.getCurrentValue();
    const auto range = turned.getValueRange();

    // Written once as it is, so the property is in the tree on both sides:
    // a value never stored reads as a difference from one that is, however
    // equal.
    turned.setParameter (was, juce::sendNotification);
    const auto saved = captured();
    CHECK (isSameDocument (saved, captured()));

    turned.setParameter (juce::exactlyEqual (was, range.getStart()) ? range.getEnd() : range.getStart(), juce::sendNotification);
    CHECK (! isSameDocument (saved, captured()));

    turned.setParameter (was, juce::sendNotification);
    CHECK (isSameDocument (saved, captured()));

    // A lane on the second: what plays follows it, the song keeps the lane.
    um.beginNewTransaction();
    generator.addAutomationLane (AutomationLane::instrumentTarget, target.getParameter (1).paramID, &um).addPoint (0.0, 0.25f, &um);
    const auto savedWithLane = captured();
    CHECK (isSameDocument (savedWithLane, captured()));
}

// A knob is a setting of the song (plugins::Parameter): the window writes the
// plugin's tree in the model through the song's history, which carve-core
// plays from, and an undo puts it back. A drag is one step, a preset is one.
TEST_CASE ("A knob is an edit of the song, and undoes as one", "[sync][parameters][undo]")
{
    auto song = Song::create ("Knobs");
    juce::UndoManager um;
    auto generator = song.addGenerator ("Lead", Generator::synthType, nullptr);
    auto effect = generator.getEffectChain().addEffect ("reverb", nullptr, nullptr);
    sync::storeMadeUpPluginStates (song);

    auto check = [&] (juce::ValueTree stored, auto&& played)
    {
        REQUIRE (stored.isValid());
        CHECK (played() == stored);
        carve::plugins::EffectTarget target ({ {}, stored, &um });
        REQUIRE (target.getNumParameters() > 0);

        auto& parameter = target.getParameter (0);
        const auto was = parameter.getCurrentValue();
        const auto range = parameter.getValueRange();
        const auto to = juce::exactlyEqual (was, range.getStart()) ? range.getEnd() : range.getStart();

        um.clearUndoHistory();
        parameter.parameterChangeGestureBegin();
        parameter.setParameter (juce::jmap (0.5f, was, to), juce::sendNotification);
        parameter.setParameter (to, juce::sendNotification);
        parameter.parameterChangeGestureEnd();

        CHECK (juce::exactlyEqual ((float) stored[parameter.property], to));
        CHECK (juce::exactlyEqual ((float) played()[parameter.property], to));
        CHECK (juce::exactlyEqual (parameter.getCurrentValue(), to));

        REQUIRE (um.undo());
        CHECK (! um.canUndo());
        CHECK (juce::exactlyEqual (parameter.getCurrentValue(), was));

        REQUIRE (um.redo());
        CHECK (juce::exactlyEqual ((float) played()[parameter.property], to));
    };

    SECTION ("an instrument's")
    {
        check (generator.getInternalState (sync::findInstrumentPluginType (Generator::synthType)),
               [&] { return liveInstrument (song); });
    }

    SECTION ("an effect's")
    {
        check (effect.getInternalState(),
               [&] { return sync::ModelInstances (song).effect (generator.getId(), effect.getId()).state; });
    }

    SECTION ("a factory preset, as one step")
    {
        auto stored = generator.getInternalState (sync::findInstrumentPluginType (Generator::synthType));
        REQUIRE (stored.isValid());
        carve::plugins::EffectTarget target ({ {}, stored, &um });
        const auto before = stored.createCopy();

        um.clearUndoHistory();
        REQUIRE (carve::plugins::presets::applyFactoryPreset (target, 1));
        CHECK (carve::plugins::presets::findMatchingFactoryPreset (target) == 1);
        CHECK (! stored.isEquivalentTo (before));

        REQUIRE (um.undo());
        CHECK (! um.canUndo());
        CHECK (stored.isEquivalentTo (before));
        CHECK (carve::plugins::presets::findMatchingFactoryPreset (target) != 1);
    }
}

// The songs the app ships keep the model's rules, as built and as loaded
// back. A Debug build asserts on findModelProblems after every sync, so a
// broken one would stop the app the moment it was opened.
TEST_CASE ("The demo and sample songs keep the model's rules", "[sync][model]")
{
    std::vector<std::pair<juce::String, Song>> songs { { "demo", carve::model::buildDemoSong() } };

    for (int index = 0; index < carve::model::sampleSongNames().size(); ++index)
        songs.emplace_back (carve::model::sampleSongNames()[index], carve::model::buildSampleSong (index));

    for (const auto& [name, song] : songs)
    {
        INFO (name.toStdString());
        CHECK (carve::test::describeModelProblems (song).toStdString() == "");

        const auto loaded = Song::fromXml (song.toXmlString());
        REQUIRE (loaded.has_value());
        sync::dropStaleInstrumentStates (*loaded);
        CHECK (carve::test::describeModelProblems (*loaded).toStdString() == "");
    }
}

// What the app pays for each "unsaved?" check (MainComponent::
// refreshUnsavedChanges, at most four a second while things change): a copy
// of the song, every external plugin's state read into it, a comparison.
// Hidden; run with "[bench]".
TEST_CASE ("What an unsaved-changes check costs", "[.][bench]")
{
    for (int index = 0; index < carve::model::sampleSongNames().size(); ++index)
    {
        auto song = carve::model::buildSampleSong (index);
        sync::storeMadeUpPluginStates (song);

        const auto saved = song.state.createCopy();
        constexpr int runs = 20;
        const auto start = juce::Time::getMillisecondCounterHiRes();

        for (int i = 0; i < runs; ++i)
        {
            auto document = song.state.createCopy();
            sync::storeHostedPluginStates (Song (document));
            juce::ignoreUnused (isSameDocument (saved, document));
        }

        std::printf ("%-28s %6d bytes of XML  %.2f ms per check\n",
                     carve::model::sampleSongNames()[index].toRawUTF8(),
                     (int) song.toXmlString().getNumBytesAsUTF8(),
                     (juce::Time::getMillisecondCounterHiRes() - start) / runs);
    }
}

//==============================================================================
// The song is handed to carve-core as structs (sync::makeCarveSong,
// carve_song.h), not as JSON. What carve-core makes of them must be the very
// song the JSON did, number for number: the same Arrangement, the same sound.
namespace
{
    // Where the two hand-offs disagree, or empty.
    juce::String handOffMismatch (const sync::CoreSong& core)
    {
        juce::String error;
        auto* typed = sync::makeCarveSong (core, error);
        if (typed == nullptr)
            return "refused as structs: " + error;
        char err[4096] {};
        const auto json = juce::JSON::toString (sync::coreSongJson (core), true);
        const auto matched = carve_song_matches_json (typed, json.toRawUTF8(), err, sizeof (err));
        carve_song_free (typed);
        return matched == 1 ? juce::String() : juce::String (err);
    }

    juce::String handOffMismatch (const Song& song, const sync::Listening& listening)
    {
        sync::ModelInstances instances (song);
        juce::StringArray skipped;
        return handOffMismatch (sync::coreSongOf (song, 48000.0, listening, instances, skipped));
    }

    // carve_song_through_json against juce::JSON writing `x` and carve-core
    // reading it back.
    bool readsAsJsonDid (double x)
    {
        const auto written = juce::JSON::toString (juce::var (x), true);
        const auto read = carve_song_read_json_number (written.toRawUTF8());
        const auto through = carve_song_through_json (x);
        // Bit for bit: a NaN, and -0 against 0, count too.
        return std::bit_cast<std::uint64_t> (read) == std::bit_cast<std::uint64_t> (through);
    }
}

TEST_CASE ("A number handed over as a double is the one JSON gave carve-core", "[sync][handoff]")
{
    // Every corner the shortcut has: whole numbers, fractions over powers of
    // two either side of 15 decimals, the ties at the 16th, the switch to
    // exponents at 1e6 and 1e-5, floats widened, signs, zeros.
    for (int m = 0; m < 40; ++m)
        for (const std::int64_t k : { 1LL, 3LL, 5LL, 255LL, 1023LL, 65535LL, 999999LL, 8388607LL, 123456789012LL })
            for (const double sign : { 1.0, -1.0 })
            {
                const auto x = sign * (double) k / std::ldexp (1.0, m);
                INFO (juce::String (x, 20));
                CHECK (readsAsJsonDid (x));
            }
    for (const double x : { 0.0, -0.0, 1.0e6, 999999.9999999999, 1.0e-5, 1.00000001e-5, 9.99999e-6, 2.5e-7, 3.0e12,
                            (double) 0.7f, (double) -3.1f, 1.0 / 3.0, 2.999, 0.999, 1000.1, 7.9999999999999991 })
    {
        INFO (juce::String (x, 20));
        CHECK (readsAsJsonDid (x));
    }

    REQUIRE (rc::check ("any double", [] (double x) { RC_PRE (std::isfinite (x)); RC_ASSERT (readsAsJsonDid (x)); }));
    REQUIRE (rc::check ("a beat, a dB, a float", [] {
        const auto beats = *rc::gen::inRange (0, 1 << 20) / 4096.0 * 60.0 / *rc::gen::inRange (40, 300);
        const auto db = (double) ((float) *rc::gen::inRange (-100000, 12000) / 1000.0f);
        RC_ASSERT (readsAsJsonDid (beats));
        RC_ASSERT (readsAsJsonDid (-beats));
        RC_ASSERT (readsAsJsonDid (db));
    }));
}

TEST_CASE ("The song handed over as structs is the one JSON handed over", "[sync][handoff]")
{
    for (const auto& listening : { sync::Listening {}, sync::Listening { sync::Listening::Mastering (false), sync::Listening::Monitors (true) } })
    {
        auto demo = buildDemoSong();
        sync::storeMadeUpPluginStates (demo);
        const auto mismatch = handOffMismatch (demo, listening);
        INFO (mismatch);
        CHECK (mismatch.isEmpty());
        for (int i = 0; i < (int) sampleSongNames().size(); ++i)
        {
            auto sample = buildSampleSong (i);
            sync::storeMadeUpPluginStates (sample);
            const auto sampleMismatch = handOffMismatch (sample, listening);
            INFO (sampleSongNames()[i] << ": " << sampleMismatch);
            CHECK (sampleMismatch.isEmpty());
        }
    }

    REQUIRE (rc::check ("whatever the song's shape", [] {
        auto song = Song::create ("Hand-off");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        bool mastering = false;
        for (const auto& step : *genSteps())
        {
            apply (song, um, mastering, step);
            sync::storeMadeUpPluginStates (song);
            const auto mismatch = handOffMismatch (song, { sync::Listening::Mastering (mastering) });
            if (mismatch.isNotEmpty())
                RC_LOG() << mismatch.toStdString();
            RC_ASSERT (mismatch.isEmpty());
        }
    }));
}

// JUCE's own state is owned here rather than by a static, and the difference
// is not tidiness: a function-local static is destroyed by atexit, after main
// has returned, among every other static in the program -- Catch2's included
// -- and ~ScopedJuceInitialiser_GUI walking JUCE's shutdown-owned singletons
// there once ended a passing run in SIGABRT.
int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceState;

    // The user's own settings are the app's: no test reads or writes them,
    // whether or not it thinks of having a folder of its own.
    const auto settings = juce::File::createTempFile ("carve-settings");
    carve::app::AppSettings::useFolder (settings);
    Catch::Session session;
    auto result = session.applyCommandLine (argc, argv);

    // The order is random, from a seed each process picks for itself; shards
    // run side by side would each cut up an order of its own, and leave some
    // tests in none of them. One order for all, unless a seed is given.
    const bool seedGiven = juce::StringArray (argv + 1, argc - 1).joinIntoString (" ").contains ("--rng-seed");

    if (session.configData().shardCount > 1 && ! seedGiven)
        session.configData().rngSeed = 1;

    if (result == 0)
        result = session.run();

    settings.deleteRecursively();
    return result;
}

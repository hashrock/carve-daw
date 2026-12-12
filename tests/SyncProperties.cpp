// Properties of the Edit the sync builds from a song.
//
// SongStateProperties.cpp drives the document itself: a generated sequence of
// edits, invariants after every one. That covers the model, and the model is
// only half of what the app is -- the other half is the tracktion Edit the
// model is projected onto, and every bug this file exists because of lived
// there:
//
//   * saving walked the returns and the generators and not the master, so a
//     limiter on the master came back at its defaults
//   * the mixer's staleness check knew generators and the master and not
//     returns, so a return bus's effect editor closed the moment it opened
//
// Group busses are a fourth kind of owner, and the routing that goes with
// them -- a generator in a group feeds the group's track, one in none feeds
// the master -- is checked here too.
//
// Both were the same shape: three kinds of owner, enumerated by hand in one
// place and enumerated differently in another. So the sequence here is made of
// the edits that add and remove owners and the things they own, and after
// every one the Edit is rebuilt and asked whether it still agrees with the
// song (sync::findSyncProblems, which a debug build asserts on too).
//
// This binary links the engine, which the model-layer tests deliberately do
// not: it is built in the app's own build directory so that tracktion is
// compiled once for both.
//
// The properties run 100 cases each by default; RC_PARAMS tunes that, as in
// the other files.

#include <map>
#include <optional>
#include <vector>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "EngineSetup.h"
#include "model/SongModel.h"
#include "sync/EditSync.h"
#include "sync/EffectChains.h"
#include "sync/EngineIds.h"
#include "sync/SongTempo.h"
#include "sync/EffectSync.h"
#include "plugins/CorePlugin.h"
#include "kernels/distortion/Distortion.h"
#include "plugins/FactoryPresets.h"
#include "plugins/Parameter.h"
#include "model/SampleSongs.h"
#include "model/DemoSong.h"
#include "ModelAssertions.h"

namespace
{

using namespace carve::model;
namespace sync = carve::sync;

//==============================================================================
// One engine for the whole run: building one opens the device manager and
// reads the settings folder, which is far too much to do per generated case.
// main() owns it, and the note down there says why it is not a static.
te::Engine* liveEngine = nullptr;

te::Engine& testEngine()
{
    return *liveEngine;
}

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

void apply (Song& song, juce::UndoManager& um, te::Edit& edit, const Step& step)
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
            // Not a song edit -- nothing to undo -- but the next sync has to
            // honour it all the same.
            sync::setMasteringActive (edit, (a % 2) == 0);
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

//==============================================================================
juce::String describe (const std::vector<juce::String>& problems)
{
    juce::String text;

    for (const auto& problem : problems)
        text += "\n  " + problem;

    return text;
}

} // namespace

//==============================================================================
TEST_CASE ("The edit the sync builds agrees with the song that built it", "[sync]")
{
    REQUIRE (rc::check ("no chain is left behind, whoever owns it", [] {
        auto song = Song::create ("Properties");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        auto edit = te::Edit::createSingleTrackEdit (testEngine());

        for (const auto& step : *genSteps())
        {
            apply (song, um, *edit, step);
            sync::syncSongToEdit (song, *edit);
            carve::test::requireNoModelProblems (song);

            const auto problems = sync::findSyncProblems (song, *edit);

            if (! problems.empty())
                RC_LOG() << describe (problems).toStdString();

            RC_ASSERT (problems.empty());
        }
    }));
}

TEST_CASE ("Undoing a sequence leaves an edit that still agrees", "[sync][undo]")
{
    REQUIRE (rc::check ("walking back is as valid as walking forward", [] {
        auto song = Song::create ("Properties");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        auto edit = te::Edit::createSingleTrackEdit (testEngine());

        for (const auto& step : *genSteps())
            apply (song, um, *edit, step);

        sync::syncSongToEdit (song, *edit);

        while (um.undo())
        {
            sync::syncSongToEdit (song, *edit);
            carve::test::requireNoModelProblems (song);

            const auto problems = sync::findSyncProblems (song, *edit);

            if (! problems.empty())
                RC_LOG() << describe (problems).toStdString();

            RC_ASSERT (problems.empty());
        }
    }));
}

//==============================================================================
// The other direction: what the live plugins hold has to come back into the
// song, or a knob moved since the last load is not in the file. This is the
// property the master chain failed for as long as it existed.
TEST_CASE ("What the plugins hold comes back into the song", "[sync][capture]")
{
    REQUIRE (rc::check ("every chain's settings survive a capture", [] {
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

        auto edit = te::Edit::createSingleTrackEdit (testEngine());

        // Bypassed or not, a mastering effect's settings are the song's.
        sync::setMasteringActive (*edit, *rc::gen::arbitrary<bool>());
        sync::syncSongToEdit (song, *edit);
        RC_ASSERT (sync::findSyncProblems (song, *edit).empty());

        // A mark in every live plugin, the way a knob move leaves one.
        static const juce::Identifier marker ("carveTestMark");
        int mark = 0;

        for (auto& site : sync::getEffectChainSites (song, *edit))
            for (const auto& effect : site.effects)
                if (auto plugin = site.findPlugin (effect.getId()))
                    plugin->state.setProperty (marker, ++mark, nullptr);

        RC_ASSERT (mark > 0);

        sync::captureLivePluginState (song, *edit);

        // ...and every one of them has to be in the song afterwards.
        int found = 0;

        for (auto& site : sync::getEffectChainSites (song, *edit))
        {
            for (const auto& effect : site.effects)
            {
                const auto stored = effect.getInternalState();
                RC_ASSERT (stored.isValid());
                RC_ASSERT (stored.hasProperty (marker));
                ++found;
            }
        }

        RC_ASSERT (found == mark);
    }));
}

//==============================================================================
// A generator's instrument is a live plugin whose knobs reach the song only
// when it is captured (on save). So the track that carries it has to stay
// that generator's however the others around it come and go: handed to the
// generator after it, it plays that one's notes with this one's sound, and
// the next save writes this one's knobs into the other.
namespace
{
const juce::Identifier ownerMark ("carveTestOwner");

juce::Array<te::AudioTrack*> generatorTracks (te::Edit& edit)
{
    juce::Array<te::AudioTrack*> tracks;

    for (auto track : te::getAudioTracks (edit))
        if (! sync::isBusTrack (*track))
            tracks.add (track);

    return tracks;
}

// Marks every live instrument with the generator it belongs to, the way a
// knob move leaves a mark only the live plugin knows about.
void markInstruments (const Song& song, te::Edit& edit)
{
    const auto generators = song.getGenerators();
    const auto tracks = generatorTracks (edit);

    for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
        if (auto instrument = sync::findInstrumentPlugin (*tracks[i]))
            if (! instrument->state.hasProperty (ownerMark))
                instrument->state.setProperty (ownerMark, generators[(size_t) i].getId(), nullptr);
}

// Which generators' tracks are carrying some other generator's instrument.
std::vector<juce::String> strayInstruments (const Song& song, te::Edit& edit)
{
    std::vector<juce::String> stray;
    const auto generators = song.getGenerators();
    const auto tracks = generatorTracks (edit);

    for (int i = 0; i < (int) generators.size() && i < tracks.size(); ++i)
        if (auto instrument = sync::findInstrumentPlugin (*tracks[i]))
            if (const auto owner = instrument->state[ownerMark].toString();
                owner.isNotEmpty() && owner != generators[(size_t) i].getId())
                stray.push_back (generators[(size_t) i].getName() + " plays " + owner + "'s instrument");

    return stray;
}
} // namespace

TEST_CASE ("A generator keeps its live instrument while others come and go", "[sync][tracks]")
{
    REQUIRE (rc::check ("no track is handed to another generator", [] {
        auto song = Song::create ("Tracks");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        auto edit = te::Edit::createSingleTrackEdit (testEngine());

        const auto count = *rc::gen::inRange (2, 6);

        for (int i = 0; i < count; ++i)
            song.addGenerator ("G" + juce::String (i), Generator::synthType, &um);

        sync::syncSongToEdit (song, *edit);
        markInstruments (song, *edit);

        // Removals and duplicates anywhere in the list, then all of it undone.
        const auto edits = *rc::gen::container<std::vector<std::pair<bool, int>>> (
            rc::gen::pair (rc::gen::arbitrary<bool>(), rc::gen::inRange (0, 100)));

        for (const auto& [remove, at] : edits)
        {
            const auto generators = song.getGenerators();

            if (generators.empty())
                break;

            const auto& target = generators[(size_t) (at % (int) generators.size())];
            um.beginNewTransaction();

            if (remove)
                song.removeGenerator (target, &um);
            else
                song.duplicateGenerator (target, &um);

            sync::syncSongToEdit (song, *edit);
            markInstruments (song, *edit);

            const auto stray = strayInstruments (song, *edit);
            RC_ASSERT (stray.empty());
            RC_ASSERT (sync::findSyncProblems (song, *edit).empty());
        }

        while (um.undo())
        {
            sync::syncSongToEdit (song, *edit);
            carve::test::requireNoModelProblems (song);

            const auto stray = strayInstruments (song, *edit);
            RC_ASSERT (stray.empty());
            RC_ASSERT (sync::findSyncProblems (song, *edit).empty());
        }
    }));
}

//==============================================================================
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

    auto edit = te::Edit::createSingleTrackEdit (testEngine());
    sync::syncSongToEdit (song, *edit);

    const auto tracks = generatorTracks (*edit);
    REQUIRE (tracks.size() == 2);

    auto controllersOn = [] (te::AudioTrack& track)
    {
        std::vector<std::pair<double, int>> events;

        for (auto clip : track.getClips())
            if (auto midi = dynamic_cast<te::MidiClip*> (clip))
                for (auto* event : midi->getSequence().getControllerEvents())
                    if (event->getType() == te::MidiControllerEvent::pitchWheelType)
                        events.emplace_back (event->getBeatPosition().inBeats(), event->getControllerValue());

        std::sort (events.begin(), events.end());
        return events;
    };

    const auto bend = controllersOn (*tracks[0]);
    REQUIRE (bend.size() > 10);   // a glide, not a jump
    CHECK (bend.front().second == 8192);
    CHECK (std::any_of (bend.begin(), bend.end(), [] (const auto& e) { return e.second == 16383; }));
    CHECK (bend.back().second == 8192);
    CHECK (bend.back().first < 4.0);

    for (size_t i = 1; i < bend.size(); ++i)
        CHECK (bend[i].second != bend[i - 1].second);   // no event that changes nothing

    CHECK (controllersOn (*tracks[1]).empty());

    // A second sync finds the clip as it should be and leaves it alone.
    auto* clip = dynamic_cast<te::MidiClip*> (tracks[0]->getClips()[0]);
    REQUIRE (clip != nullptr);
    const auto* first = clip->getSequence().getControllerEvents()[0];
    sync::syncSongToEdit (song, *edit);
    CHECK (clip->getSequence().getControllerEvents()[0] == first);
}

//==============================================================================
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

    auto edit = te::Edit::createSingleTrackEdit (testEngine());
    sync::syncSongToEdit (song, *edit);

    const auto tracks = generatorTracks (*edit);
    REQUIRE (tracks.size() == 2);

    auto expressionOn = [] (te::AudioTrack& track)
    {
        std::vector<std::pair<double, int>> events;

        for (auto clip : track.getClips())
            if (auto midi = dynamic_cast<te::MidiClip*> (clip))
                for (auto* event : midi->getSequence().getControllerEvents())
                {
                    CHECK (event->getType() == 11);
                    events.emplace_back (event->getBeatPosition().inBeats(), event->getControllerValue());
                }

        std::sort (events.begin(), events.end());
        return events;
    };

    const auto rest = Pattern::dynamicsRestStep << 7;
    const auto expression = expressionOn (*tracks[0]);
    REQUIRE (expression.size() > 10);
    CHECK (expression.front().second == rest);
    CHECK (std::any_of (expression.begin(), expression.end(), [] (const auto& e) { return e.second == 0; }));
    CHECK (expression.back().second == rest);

    for (const auto& [beat, value] : expression)
        CHECK ((value & 127) == 0);   // whole steps: the engine sends value >> 7

    CHECK (expressionOn (*tracks[1]).empty());
    CHECK (sync::findSyncProblems (song, *edit).empty());
}

//==============================================================================
// A factory preset is the plugin's tree like any other setting, so it has to
// survive what every setting does: the capture into the song, a save, a
// reload into a new Edit -- and still be recognised as the preset it was. And
// what a preset leaves alone (how the part is played) stays where it was.
TEST_CASE ("Factory presets come back as themselves after a save and reload", "[sync][presets]")
{
    namespace presets = carve::plugins::presets;

    for (const auto* type : { Generator::synthType, Generator::drumSynthType, Generator::gabberKickType,
                              Generator::acousticDrumsType, Generator::electricBassType, Generator::pianoType,
                              Generator::bassModelType, Generator::vocalModelType,
                              Generator::wavetableType })
    {
        auto song = Song::create ("Presets");
        song.addGenerator ("G", type, nullptr);

        auto edit = te::Edit::createSingleTrackEdit (testEngine());
        sync::syncSongToEdit (song, *edit);

        auto* track = te::getAudioTracks (*edit)[0];
        REQUIRE (track != nullptr);
        auto* plugin = sync::findInstrumentPlugin (*track);
        REQUIRE (plugin != nullptr);

        const auto names = presets::getFactoryPresetNames (*plugin);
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
            plugin->state.setProperty (keep, kept, nullptr);

        for (int i = 0; i < names.size(); ++i)
        {
            INFO (names[i]);
            REQUIRE (presets::applyFactoryPreset (*plugin, i));
            CHECK (presets::findMatchingFactoryPreset (*plugin) == i);

            if (keep.isValid())
                CHECK (plugin->state[keep] == kept);

            sync::captureLivePluginState (song, *edit);
            const auto reloaded = Song::fromXml (song.toXmlString());
            REQUIRE (reloaded.has_value());

            auto again = te::Edit::createSingleTrackEdit (testEngine());
            sync::syncSongToEdit (*reloaded, *again);
            auto* reloadedPlugin = sync::findInstrumentPlugin (*te::getAudioTracks (*again)[0]);
            REQUIRE (reloadedPlugin != nullptr);
            CHECK (presets::findMatchingFactoryPreset (*reloadedPlugin) == i);
        }
    }
}

// The singer's Character menu sets a subset of the knobs a voice preset sets,
// from the same list; picking one must read back as that one.
TEST_CASE ("A singer's character reads back as itself", "[sync][presets]")
{
    auto song = Song::create ("Characters");
    song.addGenerator ("V", Generator::vocalModelType, nullptr);

    auto edit = te::Edit::createSingleTrackEdit (testEngine());
    sync::syncSongToEdit (song, *edit);

    auto* singer = dynamic_cast<carve::plugins::VocalModelPlugin*> (sync::findInstrumentPlugin (*te::getAudioTracks (*edit)[0]));
    REQUIRE (singer != nullptr);

    for (int i = 0; i < carve::voice::vocal::numCharacters; ++i)
    {
        singer->applyCharacter (i);
        CHECK (singer->findCurrentCharacter() == i);
    }
}

//==============================================================================
// The engine and JUCE's own state are owned here rather than by a static
// inside testEngine(), and the difference is not tidiness.
//
//==============================================================================
// A visual sampler has no track: the generators either side of it keep
// theirs, found by id, and nothing in the engine plays its notes.
TEST_CASE ("A visual sampler gets no track", "[sync][visual]")
{
    auto song = Song::create ("Video");
    juce::UndoManager um;
    auto lead = song.addGenerator ("Lead", Generator::synthType, &um);
    auto visual = song.addGenerator ("Visual", Generator::visualSamplerType, &um);
    auto kit = song.addGenerator ("Kit", Generator::drumKitType, &um);

    song.getPlaylist().addVisualClip (visual, juce::File ("/tmp/a.png"), 0.0, 4.0, &um);

    auto edit = te::Edit::createSingleTrackEdit (testEngine());
    sync::syncSongToEdit (song, *edit);

    const auto tracks = generatorTracks (*edit);
    REQUIRE (tracks.size() == 2);
    CHECK (sync::getGeneratorTrackId (*tracks[0]) == lead.getId());
    CHECK (sync::getGeneratorTrackId (*tracks[1]) == kit.getId());
    CHECK (sync::findGeneratorTrack (*edit, visual.getId()) == nullptr);
    CHECK (sync::findGeneratorTrack (*edit, kit.getId()) == tracks[1]);
    CHECK (sync::findSyncProblems (song, *edit).empty());

    CHECK (song.getSoundingGenerators().size() == 2);
    CHECK (! visual.makesSound());
    CHECK (! visual.playsPatterns());

    // Taking it away moves nothing.
    song.removeGenerator (visual, &um);
    sync::syncSongToEdit (song, *edit);
    CHECK (generatorTracks (*edit) == tracks);
    CHECK (sync::findSyncProblems (song, *edit).empty());
}

//==============================================================================
// EditSync's cheap path for a tempo marker (applyTempoOnly) moves clips and
// rewrites none -- found by spec/editsync.qnt. It used to hand every
// generator to syncAudioClips, which keeps only wave clips: a marker moved
// took every MIDI clip off its track until some other edit resynced.
namespace
{
    int countMidiClips (te::AudioTrack& track)
    {
        int n = 0;

        for (auto clip : track.getClips())
            if (dynamic_cast<te::MidiClip*> (clip) != nullptr)
                ++n;

        return n;
    }
}

TEST_CASE ("A tempo marker moved keeps every clip, in either mode", "[sync][tempo]")
{
    auto song = Song::create ("Tempo");
    auto lead = song.addGenerator ("Lead", Generator::synthType, nullptr);
    auto pattern = lead.addPattern ("P", 16.0, nullptr);
    pattern.addNote (0.0, 1.0, 60, 100, nullptr);
    auto marker = song.addTempoChange (4.0, 140.0, nullptr);

    auto edit = te::Edit::createSingleTrackEdit (testEngine());

    SECTION ("song mode")
    {
        song.getPlaylist().addClip (lead, pattern, 0.0, nullptr);
        sync::EditSync editSync (song, *edit);
        REQUIRE (countMidiClips (*generatorTracks (*edit)[0]) == 1);

        marker.setBpm (90.0, nullptr);   // applyTempoOnly, synchronously
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

        CHECK (countMidiClips (*generatorTracks (*edit)[0]) == 1);
    }

    SECTION ("pattern mode, the pattern on no playlist")
    {
        sync::EditSync editSync (song, *edit);
        sync::Audition audition;
        audition.entries.push_back ({ lead.getId(), pattern.getId() });
        editSync.setAudition (audition);

        auto& track = *generatorTracks (*edit)[0];
        REQUIRE (countMidiClips (track) == 1);

        marker.setBpm (60.0, nullptr);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

        REQUIRE (countMidiClips (track) == 1);
        auto* clip = dynamic_cast<te::MidiClip*> (track.getClips()[0]);
        const auto wanted = edit->tempoSequence.toTime (te::BeatPosition::fromBeats (16.0));
        CHECK (std::abs ((clip->getPosition().getEnd() - wanted).inSeconds()) < 1.0e-6);
    }
}

// What compiles clips and the song carve-core plays converts beats with the
// model's own tempo map (SongTempo.h), not the Edit's: the two must agree to
// the last bit, or a clip's notes would land a sample apart.
TEST_CASE ("The song's tempo map is the Edit's, to the bit", "[sync][tempo]")
{
    REQUIRE (rc::check ("every beat lands on the same second", [] {
        auto song = Song::create ("Tempo");
        song.setTempo (*rc::gen::inRange (40, 260), nullptr);

        const auto tempos = *rc::gen::inRange (0, 5);
        for (int i = 0; i < tempos; ++i)
            song.addTempoChange (*rc::gen::inRange (0, 128) * 0.5, *rc::gen::inRange (30, 280) + 0.25, nullptr);

        const auto signatures = *rc::gen::inRange (0, 4);
        for (int i = 0; i < signatures; ++i)
            song.addTimeSigChange (*rc::gen::inRange (0, 32) * 2.0,
                                   { *rc::gen::inRange (1, 13), *rc::gen::element (2, 4, 8, 16) }, nullptr);

        auto edit = te::Edit::createSingleTrackEdit (testEngine());
        sync::syncSongToEdit (song, *edit);
        const auto ours = sync::tempoSequenceOf (song);

        for (double beat = 0.0; beat < 80.0; beat += 0.37)
        {
            const auto b = te::BeatPosition::fromBeats (beat);
            const auto time = edit->tempoSequence.toTime (b);
            RC_ASSERT (juce::exactlyEqual (ours.toTime (b).inSeconds(), time.inSeconds()));
            RC_ASSERT (juce::exactlyEqual (ours.toBeats (time).inBeats(), edit->tempoSequence.toBeats (time).inBeats()));
        }
    }));
}

// carve-core reads a Carve plugin's automation itself (plugins::
// AutomationStream), from the model's lanes, where tracktion reads the curve
// AutomationSync puts on the te::Plugin's parameter. Played through in
// 128-sample steps, with jumps back and before the song's start, both give
// the same value, to the bit, whatever the points and their curves.
TEST_CASE ("A plugin's automation reads as tracktion's, to the bit", "[sync][automation]")
{
    using Distortion = carve::kernels::distortion::Distortion;

    REQUIRE (rc::check ("every read is tracktion's", [] {
        auto song = Song::create ("Automation");
        song.setTempo (*rc::gen::inRange (60, 200), nullptr);
        if (*rc::gen::arbitrary<bool>())
            song.addTempoChange (*rc::gen::inRange (1, 32) * 0.5, *rc::gen::inRange (40, 240) + 0.5, nullptr);

        auto generator = song.addGenerator ("Synth", Generator::synthType, nullptr);
        const auto effect = generator.getEffectChain().addEffect (Distortion::info.xmlTypeName, nullptr, nullptr);

        const auto& info = Distortion::parameters[(size_t) *rc::gen::inRange (0, (int) Distortion::parameters.size())];
        auto lane = generator.addAutomationLane (effect.getId(), info.id, nullptr);
        const auto points = *rc::gen::inRange (1, 8);
        for (int i = 0; i < points; ++i)
        {
            // Values a little past the range too: the parameter clips them.
            const auto span = info.end - info.start;
            const auto value = info.start - span * 0.1f + span * 1.2f * (float) *rc::gen::inRange (0, 1001) / 1000.0f;
            auto point = lane.addPoint (*rc::gen::inRange (0, 64) * 0.25, value, nullptr);
            point.setCurve (*rc::gen::element (0.0f, 0.0f, 0.25f, -0.4f, 0.5f, -0.5f, 0.75f, -0.9f, 1.0f, -1.0f), nullptr);
        }

        auto edit = te::Edit::createSingleTrackEdit (testEngine());
        sync::syncSongToEdit (song, *edit);
        auto* track = sync::findGeneratorTrack (*edit, generator.getId());
        RC_ASSERT (track != nullptr);
        auto* plugin = sync::detail::findEffectPlugin (*track, effect.getId());
        RC_ASSERT (plugin != nullptr);
        auto parameter = plugin->getAutomatableParameterByID (info.id);
        RC_ASSERT (parameter != nullptr);

        std::vector<carve::plugins::AutomationStream::Point> ours;
        for (const auto& point : lane.getPoints())
            ours.push_back ({ song.secondsFromBeats (point.getBeat()), point.getValue(), point.getCurve() });
        carve::plugins::AutomationStream stream (ours, parameter->getValueRange());

        // A curve too short to follow leaves the parameter unautomated, at
        // the curve's value.
        RC_ASSERT (parameter->isAutomationActive() == ! stream.isEmpty());
        if (stream.isEmpty())
        {
            RC_ASSERT (juce::exactlyEqual (stream.fixedValue(), parameter->getCurrentValue()));
            return;
        }

        const double rate = 44100.0;
        auto check = [&] (std::int64_t sample)
        {
            const auto time = te::TimePosition::fromSamples (sample, rate);
            parameter->updateFromAutomationSources (time);
            RC_ASSERT (juce::exactlyEqual (stream.valueAt (time.inSeconds()), parameter->getCurrentValue()));
        };
        for (std::int64_t sample = -4096; sample < (std::int64_t) (rate * 20); sample += 128)
            check (sample);
        for (int jump = 0; jump < 50; ++jump)
            check ((std::int64_t) *rc::gen::inRange (-20000, (int) (rate * 22)));
    }));
}

// The cheap paths match generators to tracks by position, which holds only
// once the Edit has caught up with the song's layout. A generator added or
// removed and then, before the resync it schedules has run (one undo or
// redo replaying several changes; two quick ones while playing), a tempo
// marker or a fader moved: found by spec/editsync.qnt.
namespace
{
    juce::File writeTestWav()
    {
        auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getNonexistentChildFile ("carve-sync-test", ".wav");
        juce::AudioBuffer<float> audio (1, 44100);
        audio.clear();

        if (auto stream = file.createOutputStream())
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (stream.release(), 44100.0, 1, 16, {}, 0));

            if (writer != nullptr)
                writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
        }

        return file;
    }
}

TEST_CASE ("A cheap path waits for the resync a layout change is waiting on", "[sync][tempo][mixer]")
{
    auto song = Song::create ("Pending");
    auto edit = te::Edit::createSingleTrackEdit (testEngine());

    SECTION ("an audio generator's clip never lands on a return's track")
    {
        song.addReturn ("Reverb", nullptr);
        auto marker = song.addTempoChange (4.0, 140.0, nullptr);
        sync::EditSync editSync (song, *edit);

        const auto wav = writeTestWav();
        auto audio = song.addGenerator ("Loop", Generator::audioType, nullptr);
        song.getPlaylist().addAudioClip (audio, wav, 0.0, 1.0, nullptr);
        marker.setBpm (90.0, nullptr);   // before the resync the two above scheduled

        for (int i = 0; i < 100 && editSync.isResyncPending(); ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

        REQUIRE (! editSync.isResyncPending());

        for (auto track : te::getAudioTracks (*edit))
            if (sync::isBusTrack (*track))
                CHECK (track->getClips().isEmpty());

        for (const auto& problem : sync::findSyncProblems (song, *edit))
            FAIL_CHECK (problem.toStdString());

        wav.deleteFile();
    }

    SECTION ("a fader moves its own generator's track")
    {
        auto first = song.addGenerator ("A", Generator::synthType, nullptr);
        auto second = song.addGenerator ("B", Generator::synthType, nullptr);
        sync::EditSync editSync (song, *edit);

        auto* firstTrack = sync::findGeneratorTrack (*edit, first.getId());
        REQUIRE (firstTrack != nullptr);
        const auto before = firstTrack->getVolumePlugin()->getVolumeDb();

        song.removeGenerator (first, nullptr);
        second.setVolumeDb (-12.0f, nullptr);

        // Until the resync takes it away, A's track is still A's.
        CHECK (std::abs (firstTrack->getVolumePlugin()->getVolumeDb() - before) < 0.01f);

        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        auto* secondTrack = sync::findGeneratorTrack (*edit, second.getId());
        REQUIRE (secondTrack != nullptr);
        CHECK (std::abs (secondTrack->getVolumePlugin()->getVolumeDb() + 12.0f) < 0.01f);
    }
}

// The engine's table of instrument plugins and the model's type table agree:
// every instrument type has a plugin to be played by, and nothing else does.
// A type added to one and forgotten in the other would sync to silence.
TEST_CASE ("Every instrument type has its instrument plugin", "[sync][types]")
{
    const juce::StringArray types { Generator::synthType, Generator::wavetableType, Generator::drumSynthType,
                                    Generator::gabberKickType, Generator::acousticDrumsType,
                                    Generator::electricBassType, Generator::pianoType, Generator::bassModelType,
                                    Generator::vocalModelType, Generator::vocalModelEnType, Generator::samplerType,
                                    Generator::drumKitType, Generator::soundFontType, Generator::utauType,
                                    Generator::breakType, Generator::pluginType, Generator::audioType,
                                    Generator::referenceType, Generator::visualSamplerType };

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
        CHECK (sync::isTimedInSeconds (content) == (info.singsLyrics || type == Generator::breakType));
    }

    // And each built-in one is a plugin the engine can make and then find
    // again as the track's instrument.
    auto song = Song::create ("Types");
    juce::UndoManager um;

    for (const auto& type : types)
        if (getGeneratorTypeInfo (type).family == GeneratorFamily::instrument && type != Generator::pluginType)
            song.addGenerator (type, type, &um);

    auto edit = te::Edit::createSingleTrackEdit (testEngine());
    sync::syncSongToEdit (song, *edit);

    const auto generators = song.getSoundingGenerators();
    for (const auto& generator : generators)
    {
        INFO (generator.getType());
        auto* track = sync::findGeneratorTrack (*edit, generator.getId());
        REQUIRE (track != nullptr);
        auto* instrument = sync::findInstrumentPlugin (*track);
        REQUIRE (instrument != nullptr);
        CHECK (instrument->getPluginType() == sync::findInstrumentPluginType (generator.getType()));
    }
}

//==============================================================================
// The capture before a save is not in the undo history, and the history is
// full of edits it must not disturb. It used to take the INSTRUMENT node out
// and append a new one, which the history -- it remembers a child by its
// index -- never heard about: tweak a synth, replace it with a wavetable,
// save, undo, save, reopen, and the synth was back at its factory sound.
namespace
{
const juce::Identifier knobMark ("carveTestKnob");

te::Plugin* liveInstrument (te::Edit& edit)
{
    const auto tracks = generatorTracks (edit);
    return tracks.isEmpty() ? nullptr : sync::findInstrumentPlugin (*tracks[0]);
}

juce::var liveKnob (te::Edit& edit)
{
    auto* plugin = liveInstrument (edit);
    return plugin != nullptr ? plugin->state[knobMark] : juce::var();
}
} // namespace

TEST_CASE ("A save keeps the knobs the instrument was playing with, whatever was undone", "[sync][capture][undo]")
{
    REQUIRE (rc::check ("save, reopen: the same instrument at the same settings", [] {
        auto song = Song::create ("Knobs");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        auto generator = song.addGenerator ("Lead", Generator::synthType, nullptr);
        generator.createPattern (nullptr, 4.0);

        auto edit = te::Edit::createSingleTrackEdit (testEngine());
        sync::syncSongToEdit (song, *edit);
        int nextKnob = 0;

        enum { turnKnob, capture, replace, undo, redo, addPattern, numSteps };

        for (const auto step : *rc::gen::container<std::vector<int>> (rc::gen::inRange (0, (int) numSteps)))
        {
            switch (step)
            {
                case turnKnob:
                    if (auto* plugin = liveInstrument (*edit))
                        plugin->state.setProperty (knobMark, ++nextKnob, nullptr);
                    break;

                case capture:      // a save, an export, a duplicate
                    sync::captureLivePluginState (song, *edit);
                    break;

                case replace:      // GeneratorController captures first, as here
                    sync::captureLivePluginState (song, *edit);
                    um.beginNewTransaction();
                    generator.replaceInstrument (generator.getType() == Generator::synthType ? Generator::wavetableType
                                                                                          : Generator::synthType,
                                                 nullptr, &um);
                    break;

                case undo:  um.undo(); break;
                case redo:  um.redo(); break;

                case addPattern:
                    um.beginNewTransaction();
                    generator.createPattern (&um, 4.0);
                    break;

                default: break;
            }

            sync::syncSongToEdit (song, *edit);
            carve::test::requireNoModelProblems (song);

            // Never two stored states for one plugin type.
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
        const auto heard = liveKnob (*edit);
        const auto type = generator.getType();
        sync::captureLivePluginState (song, *edit);

        auto reloaded = Song::fromXml (song.toXmlString());
        RC_ASSERT (reloaded.has_value());
        sync::dropStaleInstrumentStates (*reloaded);
        carve::test::requireNoModelProblems (*reloaded);
        RC_ASSERT (reloaded->getGenerator (0).getNumInternalStates() <= 1);

        auto again = te::Edit::createSingleTrackEdit (testEngine());
        sync::syncSongToEdit (*reloaded, *again);

        RC_ASSERT (reloaded->getGenerator (0).getType() == type);
        RC_ASSERT (liveKnob (*again) == heard);
    }));
}

// An instrument an undo or redo brings back plays the knobs last turned on
// it. MainComponent::undoOrRedo captures before either, as here; without
// that, replace, turn a knob, undo, redo lost the turn (#153, and
// spec/document.qnt's knobsKept).
TEST_CASE ("Undo and redo bring an instrument back with the knobs last turned on it", "[sync][capture][undo]")
{
    REQUIRE (rc::check ("each instrument plays its last knob", [] {
        auto song = Song::create ("Knobs");
        juce::UndoManager um (1000 * 1000 * 1000, 1);
        auto generator = song.addGenerator ("Lead", Generator::synthType, nullptr);
        generator.createPattern (nullptr, 4.0);

        auto edit = te::Edit::createSingleTrackEdit (testEngine());
        sync::syncSongToEdit (song, *edit);
        int nextKnob = 0;
        std::map<juce::String, juce::var> lastTurned;   // by plugin type

        enum { turnKnob, capture, replace, undo, redo, addPattern, numSteps };

        for (const auto step : *rc::gen::container<std::vector<int>> (rc::gen::inRange (0, (int) numSteps)))
        {
            switch (step)
            {
                case turnKnob:
                    if (auto* plugin = liveInstrument (*edit))
                    {
                        plugin->state.setProperty (knobMark, ++nextKnob, nullptr);
                        lastTurned[plugin->getPluginType()] = nextKnob;
                    }
                    break;

                case capture:
                    sync::captureLivePluginState (song, *edit);
                    break;

                case replace:
                    sync::captureLivePluginState (song, *edit);
                    um.beginNewTransaction();
                    generator.replaceInstrument (generator.getType() == Generator::synthType ? Generator::wavetableType
                                                                                          : Generator::synthType,
                                                 nullptr, &um);
                    break;

                case undo:
                    sync::captureLivePluginState (song, *edit);
                    um.undo();
                    break;

                case redo:
                    sync::captureLivePluginState (song, *edit);
                    um.redo();
                    break;

                case addPattern:
                    um.beginNewTransaction();
                    generator.createPattern (&um, 4.0);
                    break;

                default: break;
            }

            sync::syncSongToEdit (song, *edit);
            carve::test::requireNoModelProblems (song);

            if (auto* plugin = liveInstrument (*edit))
                RC_ASSERT (plugin->state[knobMark] == lastTurned[plugin->getPluginType()]);
        }
    }));
}

// What "unsaved" compares: the song with the live plugins captured into it.
// A knob is a difference; a parameter automation drives is not, because
// playback moves it on its own.
TEST_CASE ("A knob turned is an unsaved change, an automated one is not", "[sync][capture][dirty]")
{
    auto song = Song::create ("Dirty");
    juce::UndoManager um;
    auto generator = song.addGenerator ("Lead", Generator::synthType, nullptr);

    auto edit = te::Edit::createSingleTrackEdit (testEngine());
    sync::syncSongToEdit (song, *edit);

    auto captured = [&]
    {
        auto document = song.state.createCopy();
        sync::captureLivePluginState (Song (document), *edit, sync::CaptureFor::comparing);
        return document;
    };

    auto* plugin = liveInstrument (*edit);
    REQUIRE (plugin != nullptr);
    auto parameters = plugin->getAutomatableParameters();
    REQUIRE (parameters.size() >= 2);
    auto* turned = parameters[0];
    auto* automated = parameters[1];
    const auto was = turned->getCurrentValue();
    const auto range = turned->getValueRange();

    // Written once as it is, so the property is in the tree on both sides:
    // a value the plugin has never stored reads as a difference from one it
    // has, however equal.
    turned->setParameter (was, juce::sendNotification);
    const auto saved = captured();
    CHECK (isSameDocument (saved, captured()));

    turned->setParameter (was == range.getStart() ? range.getEnd() : range.getStart(), juce::sendNotification);
    CHECK (! isSameDocument (saved, captured()));

    turned->setParameter (was, juce::sendNotification);
    CHECK (isSameDocument (saved, captured()));

    // A lane on the second, and playback moving it.
    um.beginNewTransaction();
    generator.addAutomationLane (AutomationLane::instrumentTarget, automated->paramID, &um).addPoint (0.0, 0.25f, &um);
    sync::syncSongToEdit (song, *edit);
    REQUIRE (automated->hasAutomationPoints());

    const auto savedWithLane = captured();
    plugin->state.setProperty (juce::Identifier (automated->paramID), 0.123, nullptr);
    CHECK (isSameDocument (savedWithLane, captured()));
}

// A knob is a setting of the song (plugins::Parameter): the window writes the
// plugin's tree in the model through the song's history, the live plugin
// follows it, and an undo puts both back. A drag is one step, a preset is one.
TEST_CASE ("A knob is an edit of the song, and undoes as one", "[sync][parameters][undo]")
{
    auto song = Song::create ("Knobs");
    juce::UndoManager um;
    auto generator = song.addGenerator ("Lead", Generator::synthType, nullptr);
    auto effect = generator.getEffectChain().addEffect ("reverb", nullptr, nullptr);

    auto edit = te::Edit::createSingleTrackEdit (testEngine());
    sync::EditSync editSync (song, *edit);
    editSync.setUndoManager (&um);

    auto check = [&] (te::Plugin& plugin, juce::ValueTree stored)
    {
        auto* bound = dynamic_cast<carve::plugins::ModelBound*> (&plugin);
        REQUIRE (bound != nullptr);
        REQUIRE (stored.isValid());
        CHECK (bound->getEditState() == stored);

        auto& parameter = bound->getParameter (0);
        auto* engine = plugin.getAutomatableParameters()[0];
        const auto was = parameter.getCurrentValue();
        const auto range = parameter.getValueRange();
        const auto to = was == range.getStart() ? range.getEnd() : range.getStart();

        um.clearUndoHistory();
        parameter.parameterChangeGestureBegin();
        parameter.setParameter (juce::jmap (0.5f, was, to), juce::sendNotification);
        parameter.setParameter (to, juce::sendNotification);
        parameter.parameterChangeGestureEnd();

        CHECK ((float) stored[parameter.property] == to);
        CHECK (engine->getCurrentValue() == to);
        CHECK (parameter.getCurrentValue() == to);

        REQUIRE (um.undo());
        CHECK (! um.canUndo());
        CHECK (engine->getCurrentValue() == was);
        CHECK (parameter.getCurrentValue() == was);

        REQUIRE (um.redo());
        CHECK (engine->getCurrentValue() == to);
    };

    SECTION ("an instrument's")
    {
        auto* plugin = liveInstrument (*edit);
        REQUIRE (plugin != nullptr);
        check (*plugin, generator.getInternalState (plugin->getPluginType()));
    }

    SECTION ("an effect's")
    {
        auto* plugin = sync::findEffectPlugin (song, *edit, generator.getId(), effect.getId());
        REQUIRE (plugin != nullptr);
        check (*plugin, effect.getInternalState());
    }

    SECTION ("a factory preset, as one step")
    {
        auto* plugin = liveInstrument (*edit);
        REQUIRE (plugin != nullptr);
        REQUIRE (carve::plugins::presets::hasFactoryPresets (*plugin));
        const auto before = generator.getInternalState (plugin->getPluginType()).createCopy();

        um.clearUndoHistory();
        REQUIRE (carve::plugins::presets::applyFactoryPreset (*plugin, 1));
        CHECK (carve::plugins::presets::findMatchingFactoryPreset (*plugin) == 1);
        CHECK (! generator.getInternalState (plugin->getPluginType()).isEquivalentTo (before));

        REQUIRE (um.undo());
        CHECK (! um.canUndo());
        CHECK (generator.getInternalState (plugin->getPluginType()).isEquivalentTo (before));
        CHECK (carve::plugins::presets::findMatchingFactoryPreset (*plugin) != 1);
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
// of the song, every live plugin captured into it, a comparison. Hidden;
// run with "[bench]".
TEST_CASE ("What an unsaved-changes check costs", "[.][bench]")
{
    for (int index = 0; index < carve::model::sampleSongNames().size(); ++index)
    {
        auto song = carve::model::buildSampleSong (index);
        auto edit = te::Edit::createSingleTrackEdit (testEngine());
        sync::syncSongToEdit (song, *edit);

        const auto saved = song.state.createCopy();
        constexpr int runs = 20;
        const auto start = juce::Time::getMillisecondCounterHiRes();

        for (int i = 0; i < runs; ++i)
        {
            auto document = song.state.createCopy();
            sync::captureLivePluginState (Song (document), *edit, sync::CaptureFor::comparing);
            juce::ignoreUnused (isSameDocument (saved, document));
        }

        std::printf ("%-28s %6d bytes of XML  %.2f ms per check\n",
                     carve::model::sampleSongNames()[index].toRawUTF8(),
                     (int) song.toXmlString().getNumBytesAsUTF8(),
                     (juce::Time::getMillisecondCounterHiRes() - start) / runs);
    }
}

// For the other files of this suite (QuintTraceReplay.cpp).
namespace carve::test
{
te::Engine& syncTestEngine()  { return testEngine(); }
}

// A function-local static is destroyed by atexit, after main has returned,
// among every other static in the program -- Catch2's included. Torn down
// there, a run where every property passed still ended in SIGABRT: the engine
// went down, then ~ScopedJuceInitialiser_GUI walked JUCE's list of
// shutdown-owned singletons and freed something that was no longer a heap
// block. The app never hit it because JUCEApplicationBase owns the same two
// things in a scope and closes them in order, which is what this does.
int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceState;

    auto engine = carve::createEngine (std::make_unique<carve::HeadlessUIBehaviour>());
    liveEngine = engine.get();

    const auto result = Catch::Session().run (argc, argv);

    // Explicit, and in this order: the engine first, then JUCE as juceState
    // goes out of scope -- both before anything static is touched.
    liveEngine = nullptr;
    engine.reset();

    return result;
}

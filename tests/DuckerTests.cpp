// The Ducker: which generators may trigger it (the song model), and what it
// does to the sound once triggered (src/kernels/ducker/DuckerDsp.h, the arithmetic
// the plugin runs). The engine side -- the sync reading the kick's notes off
// its clips (LiveSync::syncDuckerTriggers) -- is in SyncProperties.cpp and
// carve-render --check-core-playback.

#include <cmath>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ModelAssertions.h"
#include "model/SongModel.h"
#include "kernels/ducker/Ducker.h"
#include "kernels/plugin/RustPort.h"
#include "plugins/DuckerDsp.h"

using namespace carve::model;
namespace ducker = carve::plugins::ducker;

namespace
{
struct DuckFixture
{
    Song song = Song::create ("Pump");
    juce::UndoManager um;
    Generator kick = song.addGenerator ("Kick", Generator::gabberKickType, &um);
    Generator bass = song.addGenerator ("Bass", Generator::synthType, &um);
    Generator hats = song.addGenerator ("Hats", Generator::drumKitType, &um);
    Effect duck = bass.getEffectChain().addEffect (Effect::duckerType, nullptr, &um);
};

std::vector<juce::String> idsOf (const std::vector<Generator>& generators)
{
    std::vector<juce::String> ids;

    for (const auto& g : generators)
        ids.push_back (g.getId());

    return ids;
}
} // namespace

//==============================================================================
TEST_CASE ("Only a Kick Designer can trigger a ducker", "[ducker][song]")
{
    DuckFixture f;

    CHECK (f.duck.isDucker());
    CHECK (idsOf (f.song.getDuckerTriggerCandidates (f.bass.getId())) == std::vector<juce::String> { f.kick.getId() });

    CHECK_FALSE (f.song.setDuckerTrigger (f.duck, f.hats.getId(), &f.um));
    CHECK_FALSE (f.song.setDuckerTrigger (f.duck, "no-such-generator", &f.um));
    CHECK (f.duck.getSidechainSourceId().isEmpty());
    CHECK_FALSE (f.song.findDuckerTrigger (f.duck));

    REQUIRE (f.song.setDuckerTrigger (f.duck, f.kick.getId(), &f.um));
    REQUIRE (f.song.findDuckerTrigger (f.duck));
    CHECK (f.song.findDuckerTrigger (f.duck)->getId() == f.kick.getId());

    // Clearing is an empty id.
    CHECK (f.song.setDuckerTrigger (f.duck, {}, &f.um));
    CHECK_FALSE (f.song.findDuckerTrigger (f.duck));
}

TEST_CASE ("A compressor is not a ducker and takes no ducker trigger", "[ducker][song]")
{
    DuckFixture f;
    auto compressor = f.bass.getEffectChain().addEffect ("compressor", nullptr, &f.um);

    CHECK_FALSE (compressor.isDucker());
    CHECK_FALSE (f.song.setDuckerTrigger (compressor, f.kick.getId(), &f.um));
    CHECK (compressor.getSidechainSourceId().isEmpty());
}

TEST_CASE ("A kick cannot pump itself", "[ducker][song]")
{
    DuckFixture f;

    // On the kick's own track.
    auto onKick = f.kick.getEffectChain().addEffect (Effect::duckerType, nullptr, &f.um);
    CHECK (f.song.getDuckerTriggerCandidates (f.kick.getId()).empty());
    CHECK_FALSE (f.song.setDuckerTrigger (onKick, f.kick.getId(), &f.um));

    // On a group the kick plays through.
    auto group = f.song.addGroup ("Drums", &f.um);
    f.kick.setGroupId (group.getId(), &f.um);
    auto onGroup = group.getEffectChain().addEffect (Effect::duckerType, nullptr, &f.um);
    CHECK (f.song.getDuckerTriggerCandidates (group.getId()).empty());
    CHECK_FALSE (f.song.setDuckerTrigger (onGroup, f.kick.getId(), &f.um));

    // On the master, which carries everything.
    auto onMaster = f.song.getMasterBus().getEffectChain().addEffect (Effect::duckerType, nullptr, &f.um);
    CHECK (f.song.getDuckerTriggerCandidates ({}).empty());
    CHECK_FALSE (f.song.setDuckerTrigger (onMaster, f.kick.getId(), &f.um));

    // A group without the kick in it, and a return, may duck to it.
    auto pads = f.song.addGroup ("Pads", &f.um);
    auto onPads = pads.getEffectChain().addEffect (Effect::duckerType, nullptr, &f.um);
    CHECK (f.song.setDuckerTrigger (onPads, f.kick.getId(), &f.um));

    auto reverb = f.song.addReturn ("Reverb", &f.um);
    auto onReturn = reverb.getEffectChain().addEffect (Effect::duckerType, nullptr, &f.um);
    CHECK (f.song.setDuckerTrigger (onReturn, f.kick.getId(), &f.um));
}

TEST_CASE ("Deleting the kick lets go of every ducker on it, and undo brings them back", "[ducker][song]")
{
    DuckFixture f;
    auto pads = f.song.addGroup ("Pads", &f.um);
    auto onPads = pads.getEffectChain().addEffect (Effect::duckerType, nullptr, &f.um);

    REQUIRE (f.song.setDuckerTrigger (f.duck, f.kick.getId(), &f.um));
    REQUIRE (f.song.setDuckerTrigger (onPads, f.kick.getId(), &f.um));

    f.um.beginNewTransaction();
    f.song.removeGenerator (f.kick, &f.um);

    CHECK (f.duck.getSidechainSourceId().isEmpty());
    CHECK (onPads.getSidechainSourceId().isEmpty());
    CHECK_FALSE (f.song.findDuckerTrigger (f.duck));

    f.um.undo();
    CHECK (f.duck.getSidechainSourceId() == f.kick.getId());
    CHECK (onPads.getSidechainSourceId() == f.kick.getId());
}

TEST_CASE ("A kick made into another instrument stops triggering", "[ducker][song]")
{
    DuckFixture f;
    REQUIRE (f.song.setDuckerTrigger (f.duck, f.kick.getId(), &f.um));

    f.kick.replaceInstrument (Generator::drumSynthType, nullptr, &f.um);
    CHECK_FALSE (f.song.findDuckerTrigger (f.duck));

    f.kick.replaceInstrument (Generator::gabberKickType, nullptr, &f.um);
    CHECK (f.song.findDuckerTrigger (f.duck));
}

TEST_CASE ("A copied bass keeps ducking to the same kick", "[ducker][song]")
{
    DuckFixture f;
    REQUIRE (f.song.setDuckerTrigger (f.duck, f.kick.getId(), &f.um));

    auto copy = f.song.duplicateGenerator (f.bass, &f.um);
    REQUIRE (copy.getEffectChain().getEffects().size() == 1);

    const auto copied = copy.getEffectChain().getEffects()[0];
    CHECK (copied.isDucker());
    CHECK (copied.getId() != f.duck.getId());
    CHECK (f.song.findDuckerTrigger (copied)->getId() == f.kick.getId());
}

TEST_CASE ("A ducker's trigger survives saving and loading", "[ducker][song]")
{
    DuckFixture f;
    REQUIRE (f.song.setDuckerTrigger (f.duck, f.kick.getId(), &f.um));

    auto loaded = Song::fromXml (f.song.toXmlString());
    REQUIRE (loaded);
    CHECK (carve::test::describeModelProblems (*loaded).toStdString() == "");

    auto bass = loaded->findGenerator (f.bass.getId());
    REQUIRE (bass);
    REQUIRE (bass->getEffectChain().getEffects().size() == 1);

    const auto duck = bass->getEffectChain().getEffects()[0];
    CHECK (duck.isDucker());
    REQUIRE (loaded->findDuckerTrigger (duck));
    CHECK (loaded->findDuckerTrigger (duck)->getId() == f.kick.getId());
}

//==============================================================================
namespace
{
// A block of DC at 1, ducked, read back as the gain at each sample.
std::vector<float> gainsFor (const ducker::Settings& s, const std::vector<ducker::Trigger>* triggers,
                             bool playing, double start, int numSamples, double rate = 48000.0)
{
    std::vector<float> left ((size_t) numSamples, 1.0f), right ((size_t) numSamples, 1.0f);
    float* channels[] { left.data(), right.data() };

    using K = carve::kernels::ducker::Ducker;
    std::vector<float> parameters (K::parameters.size());
    parameters[K::depth] = (float) (s.depth * 100.0);
    parameters[K::attack] = (float) s.attackMs;
    parameters[K::hold] = (float) s.holdMs;
    parameters[K::release] = (float) s.releaseMs;
    parameters[K::sync] = (float) s.sync;
    parameters[K::curve] = (float) s.curve;

    carve::kernels::Instance<carve::kernels::Ported<K>> instance;
    if (triggers != nullptr)
        instance.getShared().setTriggers (*triggers);
    instance.prepare ({ rate, numSamples });

    carve::kernels::ProcessBlock block;
    block.channels = channels;
    block.numChannels = 2;
    block.numSamples = numSamples;
    block.parameters = parameters;
    block.playing = playing;
    block.time = start;
    instance.process (block);

    REQUIRE (left == right);
    return left;
}

int sampleAt (double seconds, double rate = 48000.0)  { return (int) std::lround (seconds * rate); }
} // namespace

TEST_CASE ("A kick note pulls the gain down and lets it back up", "[ducker][dsp]")
{
    ducker::Settings s;
    s.depth = 0.75;
    s.attackMs = 2.0;
    s.holdMs = 10.0;
    s.releaseMs = 100.0;
    s.curve = 0.0;

    const std::vector<ducker::Trigger> triggers { { 0.1, 0.5 } };
    const auto g = gainsFor (s, &triggers, true, 0.0, sampleAt (0.4));

    // Untouched before the note.
    CHECK (g[(size_t) sampleAt (0.05)] == 1.0f);
    CHECK (g[(size_t) sampleAt (0.0999)] == Catch::Approx (1.0).margin (1.0e-6));

    // At the bottom through the hold: 1 - depth.
    CHECK (g[(size_t) sampleAt (0.1 + 0.005)] == Catch::Approx (0.25).margin (1.0e-3));
    CHECK (g[(size_t) sampleAt (0.1 + 0.011)] == Catch::Approx (0.25).margin (1.0e-3));

    // Halfway up halfway through a straight release.
    CHECK (g[(size_t) sampleAt (0.1 + 0.012 + 0.050)] == Catch::Approx (0.625).margin (1.0e-2));

    // Back at unity once the release is over.
    CHECK (g[(size_t) sampleAt (0.1 + 0.012 + 0.100 + 0.01)] == Catch::Approx (1.0).margin (1.0e-4));
    CHECK (g.back() == Catch::Approx (1.0).margin (1.0e-6));

    // And never below the depth, never above unity.
    for (auto gain : g)
    {
        CHECK (gain >= 0.25f - 1.0e-4f);
        CHECK (gain <= 1.0f);
    }
}

TEST_CASE ("At depth 0 the ducker passes the sound through untouched", "[ducker][dsp]")
{
    ducker::Settings s;
    s.depth = 0.0;

    const std::vector<ducker::Trigger> triggers { { 0.0, 0.5 }, { 0.5, 0.5 } };

    for (auto gain : gainsFor (s, &triggers, true, 0.0, sampleAt (1.0)))
        REQUIRE (gain == 1.0f);
}

TEST_CASE ("Without a trigger, or stopped, the ducker passes the sound through", "[ducker][dsp]")
{
    const ducker::Settings s;
    const std::vector<ducker::Trigger> none;
    const std::vector<ducker::Trigger> triggers { { 0.0, 0.5 } };

    for (auto gain : gainsFor (s, nullptr, true, 0.0, 4800))
        REQUIRE (gain == 1.0f);

    for (auto gain : gainsFor (s, &none, true, 0.0, 4800))
        REQUIRE (gain == 1.0f);

    for (auto gain : gainsFor (s, &triggers, false, 0.0, 4800))
        REQUIRE (gain == 1.0f);
}

TEST_CASE ("The gain depends on the song position only", "[ducker][dsp]")
{
    // A loop or a jump starts the processor partway through: once the
    // half-millisecond smoothing has settled it reads the same gain as a
    // pass that played up to there.
    ducker::Settings s;
    s.releaseMs = 300.0;

    const std::vector<ducker::Trigger> triggers { { 0.0, 0.5 }, { 0.5, 0.5 }, { 1.0, 0.5 } };
    const auto fromStart = gainsFor (s, &triggers, true, 0.0, sampleAt (1.5));
    const auto jumped = gainsFor (s, &triggers, true, 0.62, sampleAt (1.5 - 0.62));

    for (int i = sampleAt (0.01); i < (int) jumped.size(); i += 97)
        CHECK (jumped[(size_t) i] == Catch::Approx (fromStart[(size_t) (i + sampleAt (0.62))]).margin (1.0e-4));
}

TEST_CASE ("A synced release follows the tempo at each note", "[ducker][dsp]")
{
    ducker::Settings s;
    s.attackMs = 0.0;
    s.sync = 5;   // a quarter note
    REQUIRE (ducker::releaseDivisions[s.sync].beats == 1.0);

    // At 120 bpm a quarter is 0.5 s, at 60 bpm a whole second.
    CHECK (ducker::releaseSeconds (s, 0.5) == Catch::Approx (0.5));
    CHECK (ducker::releaseSeconds (s, 1.0) == Catch::Approx (1.0));

    const std::vector<ducker::Trigger> slow { { 0.0, 1.0 } };
    const std::vector<ducker::Trigger> fast { { 0.0, 0.5 } };

    CHECK (ducker::gainAt (s, fast, 0.6) == Catch::Approx (1.0));
    CHECK (ducker::gainAt (s, slow, 0.6) < 0.9);
}

TEST_CASE ("A note during the release dips from where the level has got to", "[ducker][dsp]")
{
    ducker::Settings s;
    s.depth = 1.0;
    s.attackMs = 20.0;
    s.releaseMs = 400.0;

    const std::vector<ducker::Trigger> triggers { { 0.0, 0.5 }, { 0.2, 0.5 } };

    // Just after the second note the first is still holding the level down,
    // so the new attack does not start from unity.
    const auto before = ducker::gainAt (s, triggers, 0.1999);
    const auto after = ducker::gainAt (s, triggers, 0.2001);
    CHECK (std::abs (after - before) < 0.01);
    CHECK (after < 0.6);
}

TEST_CASE ("The curve bends the release without moving its ends", "[ducker][dsp]")
{
    for (double curve : { -1.0, -0.5, 0.0, 0.5, 1.0 })
    {
        CHECK (ducker::recovery (0.0, curve) == Catch::Approx (0.0));
        CHECK (ducker::recovery (1.0, curve) == Catch::Approx (1.0));
    }

    // Positive stays down longer, negative springs back sooner.
    CHECK (ducker::recovery (0.5, 0.5) < ducker::recovery (0.5, 0.0));
    CHECK (ducker::recovery (0.5, -0.5) > ducker::recovery (0.5, 0.0));
}

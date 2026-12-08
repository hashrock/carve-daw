// The insert chain every effect owner shares: a generator, a group, a return,
// the master bus and the mastering chain. They are one class now, so these
// run the same edits through each owner's chain and expect the same answers
// -- the one place left where a difference between owners would show.

#include <catch2/catch_test_macros.hpp>

#include "ModelAssertions.h"
#include "model/SongModel.h"

using namespace carve::model;

namespace
{
struct Owners
{
    Song song = Song::create ("Chains");
    juce::UndoManager um;
    Generator generator = song.addGenerator ("Lead", Generator::synthType, &um);
    Group group = song.addGroup ("Bus", &um);
    Return ret = song.addReturn ("Verb", &um);

    // Without the limiter a new song puts on the master, so that every chain
    // starts out empty and the answers can be compared one for one.
    Owners()
    {
        auto master = song.getMasterBus().getEffectChain();

        for (const auto& effect : master.getEffects())
            master.removeEffect (effect, nullptr);

        um.clearUndoHistory();
    }

    std::vector<std::pair<const char*, EffectChain>> chains() const
    {
        return { { "generator", generator.getEffectChain() },
                 { "group",     group.getEffectChain() },
                 { "return",    ret.getEffectChain() },
                 { "master",    song.getMasterBus().getEffectChain() },
                 { "mastering", song.getMasteringChain().getEffectChain() } };
    }
};

juce::StringArray typesOf (const EffectChain& chain)
{
    juce::StringArray types;

    for (const auto& effect : chain.getEffects())
        types.add (effect.getType());

    return types;
}
} // namespace

TEST_CASE ("Every owner's effect chain adds, finds, moves and removes alike", "[song][effects]")
{
    Owners f;

    for (auto [name, chain] : f.chains())
    {
        INFO (name);
        CHECK (chain.getEffects().empty());

        f.um.beginNewTransaction();
        auto eq = chain.addEffect ("4bandEq", nullptr, &f.um);
        auto comp = chain.addEffect ("compressor", nullptr, &f.um);
        auto verb = chain.addEffect ("reverb", nullptr, &f.um);

        CHECK (typesOf (chain) == juce::StringArray { "4bandEq", "compressor", "reverb" });
        REQUIRE (chain.findEffect (comp.getId()).has_value());
        CHECK (chain.findEffect (comp.getId())->state == comp.state);
        CHECK (! chain.findEffect ("no-such-effect").has_value());

        // Out of range clamps to the end rather than being ignored.
        chain.moveEffect (eq, 99, &f.um);
        CHECK (typesOf (chain) == juce::StringArray { "compressor", "reverb", "4bandEq" });

        chain.moveEffect (eq, 0, &f.um);
        chain.removeEffect (verb, &f.um);
        CHECK (typesOf (chain) == juce::StringArray { "4bandEq", "compressor" });

        // An effect from some other chain is not this one's to move or remove.
        auto stranger = f.generator.getEffectChain().addEffect ("delay", nullptr, &f.um);

        if (std::string (name) != "generator")
        {
            chain.moveEffect (stranger, 0, &f.um);
            chain.removeEffect (stranger, &f.um);
            CHECK (typesOf (chain) == juce::StringArray { "4bandEq", "compressor" });
        }

        f.generator.getEffectChain().removeEffect (stranger, &f.um);
    }
}

TEST_CASE ("Undo takes each owner's effect edits back", "[song][effects][undo]")
{
    Owners f;

    for (auto [name, chain] : f.chains())
    {
        INFO (name);

        f.um.beginNewTransaction();
        auto a = chain.addEffect ("compressor", nullptr, &f.um);
        f.um.beginNewTransaction();
        chain.addEffect ("delay", nullptr, &f.um);

        f.um.beginNewTransaction();
        chain.moveEffect (a, 1, &f.um);
        CHECK (typesOf (chain) == juce::StringArray { "delay", "compressor" });

        f.um.beginNewTransaction();
        chain.removeEffect (a, &f.um);
        CHECK (typesOf (chain) == juce::StringArray { "delay" });

        f.um.undo();
        CHECK (typesOf (chain) == juce::StringArray { "delay", "compressor" });
        f.um.undo();
        CHECK (typesOf (chain) == juce::StringArray { "compressor", "delay" });
        f.um.undo();
        f.um.undo();
        CHECK (chain.getEffects().empty());

        f.um.redo();
        f.um.redo();
        CHECK (typesOf (chain) == juce::StringArray { "compressor", "delay" });
    }
}

// The difference between the owners that is not a difference in answers: the
// mastering chain's nodes are made through the UndoManager, so a song that
// added one effect there and took it back saves as if it never had. The other
// owners have always made their EFFECTS node outside it, and kept doing so.
TEST_CASE ("Reading a chain creates nothing, and undoing the first mastering effect leaves no trace",
           "[song][effects][undo]")
{
    Owners f;
    const auto before = f.song.toXmlString();

    for (auto [name, chain] : f.chains())
    {
        INFO (name);
        CHECK (chain.getEffects().empty());
        CHECK (! chain.findEffect ("x").has_value());
    }

    CHECK (f.song.toXmlString() == before);
    CHECK (! f.generator.getEffectChain().getState().isValid());
    CHECK (! f.song.getMasteringChain().getEffectChain().getState().isValid());

    auto mastering = f.song.getMasteringChain().getEffectChain();
    f.um.beginNewTransaction();
    mastering.addEffect ("carveLimiter", nullptr, &f.um);
    CHECK (mastering.getState().isValid());
    CHECK (f.song.getMasteringChain().getState().isValid());

    f.um.undo();
    CHECK (! f.song.getMasteringChain().getState().isValid());
    CHECK (f.song.toXmlString() == before);
}

TEST_CASE ("forEachEffectChain visits every owner's chain", "[song][effects]")
{
    Owners f;

    for (auto [name, chain] : f.chains())
        chain.addEffect (name, nullptr, &f.um);

    juce::StringArray visited;
    f.song.forEachEffectChain ([&visited] (EffectChain chain) { visited.addArray (typesOf (chain)); });

    CHECK (visited == juce::StringArray { "generator", "group", "return", "master", "mastering" });
}

// An automation lane and a modulator's assignment name their effect by id.
// Removing the effect used to leave both behind, driving nothing: a lane the
// editor still listed, and a dead node in every save after.
// model::findModelProblems found it once the property driver aimed a lane at
// an effect and then removed the effect.
TEST_CASE ("Removing an effect takes what drives it along, and undo brings both back", "[song][effects][undo]")
{
    Owners f;
    auto chain = f.generator.getEffectChain();
    auto kept = chain.addEffect ("reverb", nullptr, &f.um);
    auto removed = chain.addEffect ("chorus", nullptr, &f.um);

    f.generator.addAutomationLane (removed.getId(), "mix", &f.um).addPoint (0.0, 0.5f, &f.um);
    f.generator.addAutomationLane (kept.getId(), "mix", &f.um).addPoint (0.0, 0.5f, &f.um);
    f.generator.addAutomationLane (AutomationLane::volumeTarget, {}, &f.um).addPoint (0.0, 0.5f, &f.um);

    auto lfo = f.generator.addModifier (GenModifier::lfoKind, &f.um);
    lfo.addAssign (removed.getId(), "mix", &f.um);
    lfo.addAssign (kept.getId(), "mix", &f.um);

    f.um.beginNewTransaction();
    chain.removeEffect (removed, &f.um);

    CHECK (! f.generator.findAutomationLane (removed.getId(), "mix").has_value());
    CHECK (f.generator.findAutomationLane (kept.getId(), "mix").has_value());
    CHECK (f.generator.findAutomationLane (AutomationLane::volumeTarget, {}).has_value());
    REQUIRE (lfo.getAssigns().size() == 1);
    CHECK (lfo.getAssigns().front().getTarget() == kept.getId());
    CHECK (carve::test::describeModelProblems (f.song).toStdString() == "");

    // One press of undo: the effect, its lane and its assignment.
    REQUIRE (f.um.undo());
    CHECK (chain.findEffect (removed.getId()).has_value());
    CHECK (f.generator.findAutomationLane (removed.getId(), "mix").has_value());
    CHECK (lfo.getAssigns().size() == 2);
    CHECK (carve::test::describeModelProblems (f.song).toStdString() == "");
}

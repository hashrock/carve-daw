// Copying a generator and swapping its instrument: the two edits that take a
// whole generator apart and put it back together, so the ones where a
// reference left pointing at the wrong thing would go unnoticed until a
// knob or a clip did something odd.

#include <catch2/catch_test_macros.hpp>

#include "ModelAssertions.h"
#include "model/SongModel.h"

using namespace carve::model;

namespace
{
// A synth with a bit of everything that can point at something else.
struct Fixture
{
    Song song = Song::create ("Copies");
    juce::UndoManager um;
    Generator source = song.addGenerator ("Lead", Generator::synthType, &um);
    Pattern pattern = source.createPattern (&um, 4.0);
    Effect compressor = source.getEffectChain().addEffect ("compressor", nullptr, &um);

    Fixture()
    {
        pattern.addNote (0.0, 1.0, 60, 100, &um);
        compressor.setSidechainSourceId (source.getId(), &um);

        source.addAutomationLane (compressor.getId(), "threshold", &um).addPoint (1.0, 0.5f, &um);
        source.addAutomationLane (AutomationLane::instrumentTarget, "cutoff", &um).addPoint (2.0, 0.3f, &um);

        auto lfo = source.addModifier (GenModifier::lfoKind, &um);
        lfo.addAssign (compressor.getId(), "ratio", &um);
        lfo.addAssign (AutomationLane::instrumentTarget, "cutoff", &um);

        juce::ValueTree knobs ("PLUGIN");
        knobs.setProperty ("type", "4osc", nullptr);
        source.setInternalState (knobs, &um);

        song.getPlaylist().addClip (source, pattern, 8.0, &um);
    }
};
} // namespace

TEST_CASE ("A copied generator owns copies of everything in it", "[song][generators]")
{
    Fixture f;
    auto other = f.song.addGenerator ("Bass", Generator::synthType, &f.um);
    auto copy = f.song.duplicateGenerator (f.source, &f.um);

    // Straight after its source, under its own name and id.
    REQUIRE (f.song.getGenerator (1).getId() == copy.getId());
    REQUIRE (f.song.getGenerator (2).getId() == other.getId());
    CHECK (copy.getName() == "Lead copy");
    CHECK (copy.getId() != f.source.getId());
    CHECK (f.song.duplicateGenerator (f.source, &f.um).getName() == "Lead copy 2");

    // Its pattern, notes and all, under a fresh id.
    REQUIRE (copy.getNumPatterns() == 1);
    const auto copiedPattern = copy.getPattern (0);
    CHECK (copiedPattern.getId() != f.pattern.getId());
    CHECK (copiedPattern.getName() == f.pattern.getName());
    CHECK (copiedPattern.getNumNotes() == 1);

    // The instrument's settings.
    CHECK (copy.getInternalState()["type"].toString() == "4osc");

    // Its effect, under a fresh id, keyed from the copy rather than the source.
    REQUIRE (copy.getEffectChain().getEffects().size() == 1);
    const auto copiedEffect = copy.getEffectChain().getEffects()[0];
    CHECK (copiedEffect.getId() != f.compressor.getId());
    CHECK (copiedEffect.getSidechainSourceId() == copy.getId());
    CHECK (f.compressor.getSidechainSourceId() == f.source.getId());

    // The lanes and the modulator follow the effect to its new id.
    CHECK (copy.findAutomationLane (copiedEffect.getId(), "threshold").has_value());
    CHECK (copy.findAutomationLane (AutomationLane::instrumentTarget, "cutoff").has_value());
    CHECK (! copy.findAutomationLane (f.compressor.getId(), "threshold").has_value());

    REQUIRE (copy.getModifiers().size() == 1);
    CHECK (copy.getModifiers()[0].getId() != f.source.getModifiers()[0].getId());
    CHECK (copy.getModifiers()[0].getAssigns()[0].getTarget() == copiedEffect.getId());

    // Its clip, on its own row, playing its own pattern.
    int sourceClips = 0, copyClips = 0;

    for (const auto& clip : f.song.getPlaylist().getClips())
    {
        if (clip.getGeneratorId() == f.source.getId())
            ++sourceClips;

        if (clip.getGeneratorId() == copy.getId())
        {
            ++copyClips;
            CHECK (clip.getPatternId() == copiedPattern.getId());
            CHECK (clip.getStart() == 8.0);
        }
    }

    CHECK (sourceClips == 1);
    CHECK (copyClips == 1);
}

TEST_CASE ("A copy is one undo step", "[song][generators][undo]")
{
    Fixture f;
    const auto before = f.song.state.toXmlString();

    f.um.beginNewTransaction();
    f.song.duplicateGenerator (f.source, &f.um);
    REQUIRE (f.song.getNumGenerators() == 2);

    f.um.undo();
    CHECK (f.song.state.toXmlString() == before);
}

TEST_CASE ("Replacing the instrument keeps the notes and what they play through", "[song][generators]")
{
    Fixture f;
    f.source.replaceInstrument (Generator::pianoType, nullptr, &f.um);

    CHECK (f.source.getType() == Generator::pianoType);
    CHECK (f.source.getName() == "Lead");

    // The old instrument's settings are not the new one's (they stay, kept
    // for the old type, for an undo to find), and what was aimed at its
    // parameters goes.
    CHECK (f.source.getInternalState ("4osc").isValid());
    CHECK (! f.source.getInternalState ("piano").isValid());
    CHECK (! f.source.findAutomationLane (AutomationLane::instrumentTarget, "cutoff").has_value());
    REQUIRE (f.source.getModifiers().size() == 1);
    REQUIRE (f.source.getModifiers()[0].getAssigns().size() == 1);
    CHECK (f.source.getModifiers()[0].getAssigns()[0].getTarget() == f.compressor.getId());

    // Everything else.
    CHECK (f.source.getNumPatterns() == 1);
    CHECK (f.source.getPattern (0).getNumNotes() == 1);
    CHECK (f.source.getEffectChain().getEffects().size() == 1);
    CHECK (f.source.findAutomationLane (f.compressor.getId(), "threshold").has_value());
    CHECK (f.song.getPlaylist().getClips().size() == 1);
}

TEST_CASE ("Replacing a sampler's instrument lets go of its samples", "[song][generators]")
{
    Song song = Song::create ("Swap");
    juce::UndoManager um;
    auto sampler = song.addGenerator ("Hit", Generator::samplerType, &um);
    sampler.setSingleSound (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("hit.wav"), &um);
    REQUIRE (sampler.getSounds().size() == 1);

    um.beginNewTransaction();
    sampler.replaceInstrument (Generator::synthType, nullptr, &um);
    CHECK (sampler.getSounds().empty());
    CHECK (sampler.getType() == Generator::synthType);

    um.undo();
    CHECK (sampler.isSampler());
    CHECK (sampler.getSounds().size() == 1);
}

TEST_CASE ("Replacing a singer's instrument drops every voice setting", "[song][generators]")
{
    Song song = Song::create ("Swap");
    juce::UndoManager um;
    auto singer = song.addGenerator ("Vox", Generator::utauType, &um);

    // A value off its default in every field, so each is stored.
    for (const auto& field : Generator::getVoiceStyleFields())
        singer.setVoiceStyleValue (field.id, field.high, &um);

    for (const auto& field : Generator::getVoiceStyleFields())
        REQUIRE (singer.state.hasProperty (field.id));

    singer.replaceInstrument (Generator::synthType, nullptr, &um);

    for (const auto& field : Generator::getVoiceStyleFields())
    {
        INFO (field.id.toString());
        CHECK (! singer.state.hasProperty (field.id));
    }
}

TEST_CASE ("Removing a generator clears sidechains naming it on every chain", "[song][generators]")
{
    Song song = Song::create ("Keys");
    juce::UndoManager um;
    auto kick = song.addGenerator ("Kick", Generator::synthType, &um);
    auto group = song.addGroup ("Bus", &um);
    auto ret = song.addReturn ("Verb", &um);

    std::vector<Effect> keyed {
        group.getEffectChain().addEffect ("compressor", nullptr, &um),
        ret.getEffectChain().addEffect ("compressor", nullptr, &um),
        song.getMasterBus().getEffectChain().addEffect ("compressor", nullptr, &um),
        song.getMasteringChain().getEffectChain().addEffect ("compressor", nullptr, &um),
    };

    for (auto& effect : keyed)
        effect.setSidechainSourceId (kick.getId(), &um);

    song.removeGenerator (kick, &um);

    for (const auto& effect : keyed)
        CHECK (effect.getSidechainSourceId().isEmpty());
}

// Every type the app makes has its row in the type table: a type left out
// would quietly get the unknown row's no-abilities answers everywhere.
TEST_CASE ("Every generator type is in the type table", "[song][generators]")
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
        CHECK (juce::String (getGeneratorTypeInfo (type).type) == type);

        // The note lanes these open in the piano roll are the singer's and
        // the slicer's own, and were asked of the type by name before the
        // table had a word for them.
        CHECK (getGeneratorTypeInfo (type).readsSingParams == (type == Generator::utauType));
        CHECK (getGeneratorTypeInfo (type).drawsSungPitch == getGeneratorTypeInfo (type).singsLyrics);
        CHECK (getGeneratorTypeInfo (type).readsSliceSettings == (type == Generator::breakType));
        CHECK (getGeneratorTypeInfo (type).readsPlayModes == (type == Generator::breakType));
        CHECK (getGeneratorTypeInfo (type).readsTechniques == (type == Generator::electricBassType));
    }

    CHECK (juce::String (getGeneratorTypeInfo ("from-a-later-version").type).isEmpty());

    // The families the playlist, the mixer and the sync go by.
    Song song = Song::create ("Families");
    auto audio = song.addGenerator ("A", Generator::referenceType, nullptr);
    auto visual = song.addGenerator ("V", Generator::visualSamplerType, nullptr);
    auto kit = song.addGenerator ("K", Generator::drumKitType, nullptr);

    CHECK (audio.isAudio());
    CHECK (! audio.playsPatterns());
    CHECK (audio.makesSound());
    CHECK (! visual.makesSound());
    CHECK (! visual.playsPatterns());
    CHECK (! visual.canReplaceInstrument());
    CHECK (kit.canReplaceInstrument());
    CHECK (kit.playsSamplerSounds());
    CHECK (! kit.isSampler());   // one type each: a kit is not "a sampler"
    CHECK (kit.hasPads());
    CHECK (! visual.hasPads());

    const auto sounding = song.getSoundingGenerators();
    REQUIRE (sounding.size() == 2);
    CHECK (sounding[0].getId() == audio.getId());
    CHECK (sounding[1].getId() == kit.getId());
}

namespace
{
std::vector<juce::String> namesInOrder (const Song& song)
{
    std::vector<juce::String> names;

    for (const auto& generator : song.getGenerators())
        names.push_back (generator.getName());

    return names;
}
} // namespace

TEST_CASE ("Moving a generator moves its row, in one undo step", "[song][generators][undo]")
{
    auto song = Song::create ("Rows");
    juce::UndoManager um;
    auto drums = song.addGenerator ("Drums", Generator::drumKitType, &um);
    song.addGenerator ("Bass", Generator::synthType, &um);
    auto video = song.addGenerator ("Video", Generator::visualSamplerType, &um);
    song.addGenerator ("Vox", Generator::audioType, &um);

    using Names = std::vector<juce::String>;

    // Down past the others, and up to the top: every kind goes anywhere.
    um.beginNewTransaction();
    CHECK (song.moveGenerator (drums, 2, &um));
    CHECK (namesInOrder (song) == Names { "Bass", "Video", "Drums", "Vox" });

    um.beginNewTransaction();
    CHECK (song.moveGenerator (video, 0, &um));
    CHECK (namesInOrder (song) == Names { "Video", "Bass", "Drums", "Vox" });

    // Past either end is the end.
    um.beginNewTransaction();
    CHECK (song.moveGenerator (video, 99, &um));
    CHECK (namesInOrder (song) == Names { "Bass", "Drums", "Vox", "Video" });

    // Where it already is: nothing changes, and nothing is left to undo --
    // the first undo below takes back the move before it.
    um.beginNewTransaction();
    CHECK_FALSE (song.moveGenerator (video, 3, &um));

    // Each move is one step back.
    um.undo();
    CHECK (namesInOrder (song) == Names { "Video", "Bass", "Drums", "Vox" });
    um.undo();
    CHECK (namesInOrder (song) == Names { "Bass", "Video", "Drums", "Vox" });
    um.redo();
    CHECK (namesInOrder (song) == Names { "Video", "Bass", "Drums", "Vox" });
}

TEST_CASE ("A song keeps its row order through a save", "[song][generators][xml]")
{
    auto song = Song::create ("Rows");
    juce::UndoManager um;
    song.addGenerator ("A", Generator::synthType, &um);
    song.addGenerator ("B", Generator::visualSamplerType, &um);
    auto c = song.addGenerator ("C", Generator::audioType, &um);

    song.moveGenerator (c, 0, &um);

    const auto loaded = Song::fromXml (song.toXmlString());
    REQUIRE (loaded);
    CHECK (carve::test::describeModelProblems (*loaded).toStdString() == "");
    CHECK (namesInOrder (*loaded) == std::vector<juce::String> { "C", "A", "B" });
}

TEST_CASE ("Solo is not an edit, and a reference's solo is the only one", "[song][generators][undo]")
{
    Song song = Song::create ("Solo");
    juce::UndoManager um;
    auto lead = song.addGenerator ("Lead", Generator::synthType, &um);
    auto first = song.addGenerator ("Ref A", Generator::referenceType, &um);
    auto second = song.addGenerator ("Ref B", Generator::referenceType, &um);
    um.clearUndoHistory();

    lead.setSoloed (true);
    first.setSoloed (true);
    CHECK (first.isSoloed());
    CHECK (lead.isSoloed());   // the mix's solos are not the references' business

    // Soloing B takes A's away in the same click, so there is no moment --
    // and no undo -- that leaves both, or neither, playing.
    um.beginNewTransaction();
    second.setSoloed (true);
    CHECK (second.isSoloed());
    CHECK (! first.isSoloed());
    CHECK (! um.canUndo());

    // Mute is part of the mix, and stays undoable.
    um.beginNewTransaction();
    lead.setMuted (true, &um);
    REQUIRE (um.undo());
    CHECK (! lead.isMuted());
    CHECK (second.isSoloed());
}

// A reference's solo is the A/B switch between the mix and one reference,
// so setSoloed keeps it to one. A copy of the soloed reference used to come
// soloed too -- two references playing over each other -- which
// findModelProblems reports.
TEST_CASE ("A copy of the soloed reference is not soloed", "[song][reference]")
{
    auto song = Song::create ("Refs");
    juce::UndoManager um;
    auto reference = song.addGenerator ("Ref", Generator::referenceType, &um);
    reference.setSoloed (true);

    auto copy = song.duplicateGenerator (reference, &um);

    CHECK (reference.isSoloed());
    CHECK (! copy.isSoloed());
    CHECK (carve::test::describeModelProblems (song).toStdString() == "");
}

// A song begun from a UST and its backing (src/model/UstSongImport.h), the
// OpenUtau projects read for it (UstxImport.cpp), and the clip offset the two
// are lined up with (PlaylistItem::moveHeadTo).
//
// Every UST, project, zip and sound here is made in the test. Kana are spelled
// out in UTF-8 bytes, as in UstImportTests.cpp.

#include <cmath>
#include <memory>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <juce_audio_formats/juce_audio_formats.h>
#include <rapidcheck.h>

#include "ModelAssertions.h"
#include "app/UstVoiceReport.h"
#include "model/PatternSplit.h"
#include "model/UstSongImport.h"

using namespace carve;
using namespace carve::model;
using namespace carve::model::ustsong;
using Catch::Matchers::WithinAbs;

namespace
{
juce::String u8 (const char* utf8)  { return juce::String (juce::CharPointer_UTF8 (utf8)); }

const auto a  = u8 ("\xe3\x81\x82");   // あ
const auto ka = u8 ("\xe3\x81\x8b");   // か

struct Folder
{
    juce::File file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("carve-ust-song-" + juce::Uuid().toString());

    Folder()   { file.createDirectory(); }
    ~Folder()  { file.deleteRecursively(); }

    juce::File write (const juce::String& name, const juce::String& text) const
    {
        const auto made = file.getChildFile (name);
        made.replaceWithText (text, false, false, "\n");
        return made;
    }

    juce::File sound (const juce::String& name, double seconds) const
    {
        const auto made = file.getChildFile (name);
        juce::AudioBuffer<float> samples (1, (int) (seconds * 8000.0));
        samples.clear();
        juce::WavAudioFormat wav;
        auto out = std::make_unique<juce::FileOutputStream> (made);
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (out.get(), 8000.0, 1, 16, {}, 0));
        REQUIRE (writer != nullptr);
        (void) out.release();   // the writer's now
        writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
        return made;
    }

    juce::File zip (const juce::String& name, const juce::Array<juce::File>& files) const
    {
        juce::ZipFile::Builder builder;

        for (const auto& f : files)
            builder.addFile (f, 9, "song/" + f.getFileName());

        const auto made = file.getChildFile (name);
        made.create();
        juce::FileOutputStream out (made);
        REQUIRE (builder.writeToStream (out, nullptr));
        return made;
    }
};

// Two bars of rest at 150 BPM, then two notes.
juce::String ust (int tempo = 150, int numNotes = 2)
{
    auto text = "[#VERSION]\nUST Version1.2\n[#SETTING]\nTempo=" + juce::String (tempo) + "\n"
                "[#0000]\nLength=3840\nLyric=R\nNoteNum=60\n";

    for (int i = 1; i <= numNotes; ++i)
        text << "[#" << juce::String (i).paddedLeft ('0', 4) << "]\nLength=480\nLyric=" << a << "\nNoteNum=" << 60 + i << "\nPreUtterance=60\n";

    return text + "[#TRACKEND]\n";
}

// As OpenUtau writes one: a stale bpm at the top, the real ones under tempos,
// lists level with their key, notes with their pitch on one line.
juce::String ustx()
{
    return u8 ("\xef\xbb\xbf") +
           "name: New Project\ncomment: \"\"\nustx_version: \"0.6\"\nresolution: 480\nbpm: 120\nbeat_per_bar: 4\nbeat_unit: 4\n"
           "expressions:\n  vel:\n    name: velocity\n    options: []\n"
           "time_signatures:\n- bar_position: 0\n  beat_per_bar: 3\n  beat_unit: 4\n- bar_position: 2\n  beat_per_bar: 4\n  beat_unit: 4\n"
           "tempos:\n- position: 0\n  bpm: 170\n- position: 1920\n  bpm: 180\n- position: 3840\n  bpm: 170\n"
           "tracks:\n- singer: Someone\\CVC\n  phonemizer: Some.Phonemizer\n  track_name: \"lead: main\"\n  mute: true\n"
           "- singer: Someone\n  mute: false\n"
           "- singer: Nobody\n  mute: false\n"
           "voice_parts:\n"
           "- name: New Part\n  comment: \"\"\n  track_no: 0\n  position: 1920\n  notes:\n"
           "  - position: 480\n    duration: 240\n    tone: 62\n    lyric: " + ka + "\n"
           "    pitch:\n      data:\n      - {x: -50, y: 0, shape: io}\n      - {x: 50, y: 0, shape: l}\n      snap_first: true\n"
           "    vibrato: {length: 0, period: 175, depth: 25, in: 10, out: 10, shift: 0, drift: 0}\n"
           "    phoneme_expressions:\n    - {index: 0, abbr: vel, value: 120}\n    - {index: 0, abbr: vol, value: 80}\n    - {index: 1, abbr: vol, value: 5}\n"
           "    phoneme_overrides:\n    - index: 0\n      overlap_delta: 12.4\n      preutter_delta: -7\n"
           "  - position: 720\n    duration: 240\n    tone: 65\n    lyric: +\n"
           "    pitch:\n      data:\n      - {x: -40, y: 99, shape: o}\n      - {x: 40, y: 0, shape: io}\n      snap_first: true\n"
           "    vibrato: {length: 50, period: 180, depth: 30, in: 10, out: 10, shift: 0, drift: 0}\n"
           "    phoneme_expressions: []\n    phoneme_overrides: []\n"
           "  curves:\n  - xs:\n    - 480\n    - 600\n    ys:\n    - 0\n    - 100\n    abbr: pitd\n"
           "- name: talk\n  comment: >-\n    a comment\n    of two lines\n  track_no: 1\n  position: 0\n  notes:\n"
           "  - position: 0\n    duration: 480\n    tone: 50\n    lyric: \"\\u3042\"\n"
           "    pitch:\n      data: []\n      snap_first: false\n"
           "- name: Empty\n  track_no: 2\n  position: 0\n  notes: []\n  curves: []\n"
           "wave_parts: []\n";
}

Prepared prepared (const Reading& reading)  { return prepare (reading, Song::create ("Untitled"), {}); }

// Everything a song is made of, but for the ids: two that say the same are
// the same song to whoever opens them.
juce::String shapeOf (const Song& song)
{
    juce::String shape;
    shape << song.getTempo() << '\n';

    for (const auto& change : song.getTempoChanges())
        shape << change.getStartBeat() << ' ' << change.getBpm() << '\n';

    for (const auto& change : song.getTimeSigChanges())
        shape << change.getStartBeat() << ' ' << change.getSignature().numerator << '/' << change.getSignature().denominator << '\n';

    for (const auto& generator : song.getGenerators())
    {
        shape << generator.getType() << ' ' << generator.getName() << '\n';

        for (const auto& pattern : generator.getPatterns())
            shape << "  " << pattern.getName() << ' ' << pattern.getLengthBeats() << ' ' << pattern.getNumNotes() << '\n';

        for (const auto& item : song.getPlaylist().getItems())
            if (item.getGeneratorId() == generator.getId())
                shape << "  at " << item.getStart() << " for " << juce::String (item.getLengthBeats (song).value_or (-1.0), 6)
                      << ' ' << FileRef::getFileName (item.state) << '\n';
    }

    return shape;
}
} // namespace

TEST_CASE ("An OpenUtau project's tracks, tempo changes and signatures", "[ust]")
{
    const auto project = voice::ust::parseProject (voice::decodeVoicebankText (juce::MemoryBlock (ustx().toRawUTF8(), ustx().getNumBytesAsUTF8())));
    REQUIRE (project);
    REQUIRE (project->tracks.size() == 2);   // the third has no notes

    const auto& lead = project->tracks[0];
    CHECK (lead.name == "lead: main");
    REQUIRE (lead.tempos.size() == 3);       // tempos:, not bpm:
    CHECK (lead.tempos[0] == std::pair (0.0, 170.0));
    CHECK (lead.tempos[1] == std::pair (4.0, 180.0));

    REQUIRE (lead.notes.size() == 2);
    const auto& first = lead.notes[0];
    CHECK_THAT (first.start, WithinAbs (5.0, 1e-9));   // the part's place and the note's in it
    CHECK (first.lyric == ka);
    CHECK (first.velocity == 80);
    CHECK (first.consonant == -20);
    CHECK (first.overlapDelta == 12);
    CHECK (first.preutterDelta == -7);
    REQUIRE (first.pitchPoints.size() == 2);
    CHECK (first.pitchPoints[1].shape == 's');
    CHECK (! first.vibrato);

    const auto& held = lead.notes[1];
    CHECK (held.lyric == a);                            // "+" after か: held on あ
    CHECK_THAT (held.pitchPoints[0].semitones, WithinAbs (-3.0, 1e-9));   // from the note before
    REQUIRE (held.vibrato);
    CHECK_THAT (held.vibrato->depthCents, WithinAbs (30.0, 1e-9));

    CHECK_THAT (lead.deviationAt (5.125), WithinAbs (0.5, 1e-9));
    CHECK_THAT (lead.deviationAt (4.9), WithinAbs (0.0, 1e-9));
    CHECK_THAT (lead.deviationAt (6.0), WithinAbs (0.0, 1e-9));

    CHECK (project->tracks[1].name == "talk");
    CHECK (project->tracks[1].notes[0].lyric == a);

    REQUIRE (project->signatures.size() == 2);
    CHECK (project->signatures[0].numerator == 3);
    CHECK_THAT (project->signatures[1].beat, WithinAbs (6.0, 1e-9));

    // A beat unit no int holds, as a damaged file may say: read as 4.
    const auto damaged = voice::ust::parseProject (ustx().replace ("beat_unit: 4", "beat_unit: 9999999999999999994"));
    REQUIRE (damaged);
    REQUIRE (! damaged->signatures.empty());
    CHECK (damaged->signatures[0].denominator == 4);

    CHECK (! voice::ust::parseProject ({}));
    CHECK (! voice::ust::parseProject ("not: a project\n"));
    CHECK (! voice::ust::parseProject ("voice_parts: [[[[{{{{"));
}

TEST_CASE ("What a project says that is not read is counted as a UST's is", "[ust]")
{
    const auto noteWith = [] (const juce::String& expressions)
    {
        return "  - position: 0\n    duration: 480\n    tone: 60\n    lyric: a\n    phoneme_expressions: [" + expressions + "]\n";
    };
    const auto project = voice::ust::parseProject ("tracks:\n- singer: Someone\nvoice_parts:\n- track_no: 0\n  position: 0\n  notes:\n"
                                                   // Where OpenUtau starts them, and one that is read.
                                                   + noteWith ("{index: 0, abbr: atk, value: 100}, {index: 0, abbr: dec, value: 0}, "
                                                               "{index: 0, abbr: norm, value: 86}, {index: 0, abbr: mod, value: 0}, {index: 0, abbr: vol, value: 50}")
                                                   + noteWith ("{index: 0, abbr: atk, value: 40}, {index: 1, abbr: dec, value: 30}")
                                                   + noteWith ("{index: 0, abbr: gen, value: -5}, {index: 0, abbr: mod, value: 20}"));
    REQUIRE (project);
    REQUIRE (project->tracks.size() == 1);
    CHECK (project->tracks[0].notes.size() == 3);
    CHECK (project->tracks[0].numWithEnvelope == 1);
    CHECK (project->tracks[0].numWithFlags == 1);
    CHECK (project->tracks[0].numWithModulation == 1);
    CHECK (app::describeUstLeftOut (project->tracks).size() == 3);
}

TEST_CASE ("A project's voice colours are the notes', by their names", "[ust]")
{
    const auto noteWith = [] (int position, const juce::String& expressions)
    {
        return "  - position: " + juce::String (position) + "\n    duration: 480\n    tone: 60\n    lyric: a\n    phoneme_expressions: [" + expressions + "]\n";
    };
    const auto project = voice::ust::parseProject ("tracks:\n- singer: Someone\n  voice_color_names:\n  - \"\"\n  - Power\nvoice_parts:\n"
                                                   "- track_no: 0\n  position: 0\n  notes:\n"
                                                   + noteWith (0, "{index: 0, abbr: clr, value: 1}")
                                                   + noteWith (480, "{index: 0, abbr: clr, value: 0}")
                                                   + noteWith (960, "{index: 1, abbr: clr, value: 1}")    // not the note's own
                                                   + noteWith (1440, "{index: 0, abbr: clr, value: 7}"));   // no such one
    REQUIRE (project);
    REQUIRE (project->tracks.size() == 1);
    REQUIRE (project->tracks[0].notes.size() == 4);
    CHECK (project->tracks[0].notes[0].colour == "Power");

    for (size_t i = 1; i < 4; ++i)
        CHECK (project->tracks[0].notes[i].colour.isEmpty());

    auto song = Song::create ("Colours");
    auto pattern = song.addGenerator ("Singer", Generator::utauType, nullptr).addPattern ("P", 4.0, nullptr);
    voice::ust::applyToPattern (project->tracks[0], pattern, {}, nullptr);
    REQUIRE (pattern.getNumNotes() == 4);
    CHECK (pattern.getNote (0).getSingColour() == juce::String ("Power"));
    CHECK (! pattern.getNote (1).getSingColour());
}

TEST_CASE ("A project's dynamics are the pattern's", "[ust]")
{
    using Controller = Pattern::Controller;

    // Two parts on one track, two bars apart; the first's curve ends off its
    // rest, and the second's runs past the last note and the pattern.
    const auto part = [] (int position, const juce::String& xs, const juce::String& ys)
    {
        return "- track_no: 0\n  position: " + juce::String (position) + "\n  notes:\n"
               "  - position: 0\n    duration: 1920\n    tone: 60\n    lyric: a\n"
               "  curves:\n  - {xs: [" + xs + "], ys: [" + ys + "], abbr: dyn}\n";
    };
    const auto projectWith = [] (const juce::String& parts) { return voice::ust::parseProject ("tracks:\n- singer: Someone\nvoice_parts:\n" + parts); };
    const auto project = projectWith (part (0, "480, 960, 1440", "0, -120, 60") + part (3840, "0, 2880", "-240, 120"));
    REQUIRE (project);

    auto song = Song::create ("Ustx");
    const auto patternOf = [&song] (const voice::ust::ImportedUst& track)
    {
        auto pattern = song.addGenerator ("V", Generator::utauType, nullptr).createPattern (nullptr, 4.0);
        voice::ust::applyToPattern (track, pattern, {}, nullptr);
        return pattern;
    };

    const auto pattern = patternOf (project->tracks[0]);
    const auto dbAt = [&pattern] (double beat) { return pattern.getControllerValue (Controller::singDynamics, beat); };
    REQUIRE_THAT (pattern.getLengthBeats(), WithinAbs (12.0, 1e-9));

    CHECK_THAT (dbAt (0.5), WithinAbs (0.0, 1e-4));
    CHECK_THAT (dbAt (1.5), WithinAbs (-6.0, 1e-4));    // half way down
    CHECK_THAT (dbAt (2.0), WithinAbs (-12.0, 1e-4));   // tenths of a dB
    CHECK_THAT (dbAt (3.0), WithinAbs (6.0, 1e-4));
    CHECK_THAT (dbAt (3.1), WithinAbs (0.0, 1e-4));     // past the curve's end
    CHECK_THAT (dbAt (7.9), WithinAbs (0.0, 1e-4));     // and up to the next one's start
    CHECK_THAT (dbAt (8.0), WithinAbs (-24.0, 1e-4));
    CHECK_THAT (dbAt (11.0), WithinAbs (-6.0, 1e-4));   // on its way to a point past the end
    CHECK_THAT (dbAt (12.0), WithinAbs (0.0, 1e-4));

    // At half the tempo, on the same notes.
    auto slower = project->tracks[0];
    slower.tempos = { { 0.0, 60.0 } };
    const auto moved = patternOf (voice::ust::withTempos (slower, { { 0.0, 120.0 } }));
    CHECK_THAT (moved.getControllerValue (Controller::singDynamics, 4.0), WithinAbs (-12.0, 1e-4));

    // One drawn flat at rest is none.
    const auto flat = projectWith (part (0, "0, 480", "0, 0"));
    REQUIRE (flat);
    CHECK (! patternOf (flat->tracks[0]).hasControllerPoints (Controller::singDynamics));
}

TEST_CASE ("A project's pitch curve and offsets reach the singer's pattern", "[ust]")
{
    const auto project = voice::ust::parseProject (ustx());
    REQUIRE (project);

    auto song = Song::create ("Ustx");
    auto pattern = song.addGenerator ("V", Generator::utauType, nullptr).createPattern (nullptr, 4.0);
    voice::ust::applyToPattern (project->tracks[0], pattern, {}, nullptr);

    const auto notes = pattern.getNotes();
    REQUIRE (notes.size() == 2);
    CHECK (notes[0].getSingParam (Note::SingParam::overlap) == 12);
    CHECK (notes[0].getSingParam (Note::SingParam::preutter) == -7);
    CHECK (pattern.hasControllerPoints (Pattern::Controller::singPitch));

    // Half a semitone up in the middle of the curve, over a line that is
    // otherwise flat on the note.
    CHECK_THAT (pattern.getControllerValue (Pattern::Controller::singPitch, 5.125), WithinAbs (0.5, 0.15));
}

TEST_CASE ("A tempo no song has is not taken from a UST", "[ust]")
{
    const auto parsed = voice::ust::parse ("[#SETTING]\nTempo=150\n[#0000]\nLength=480\nLyric=a\nNoteNum=60\n"
                                           "[#0001]\nLength=480\nLyric=a\nNoteNum=60\nTempo=50000\n");
    REQUIRE (parsed);
    CHECK (parsed->tempos.size() == 1);
    CHECK_THAT (parsed->getTempo(), WithinAbs (150.0, 1e-9));
}

TEST_CASE ("A part at another tempo keeps its notes where they were in seconds", "[ust]")
{
    const auto part = voice::ust::parse (ust (240));
    REQUIRE (part);
    const std::vector<std::pair<double, double>> tempos { { 0.0, 170.0 }, { 2.0, 180.0 } };
    const auto moved = voice::ust::withTempos (*part, tempos);

    REQUIRE (moved.notes.size() == part->notes.size());

    for (size_t i = 0; i < moved.notes.size(); ++i)
    {
        CHECK_THAT (moved.msAt (moved.notes[i].start), WithinAbs (part->msAt (part->notes[i].start), 1e-6));
        CHECK_THAT (moved.msAt (moved.notes[i].start + moved.notes[i].length),
                    WithinAbs (part->msAt (part->notes[i].start + part->notes[i].length), 1e-6));
    }
}

TEST_CASE ("A zip's UST and backing make a song", "[ustsong]")
{
    const Folder folder;
    const auto zip = folder.zip ("pack.zip", { folder.write ("tune_hamo.ust", ust (150, 1)), folder.write ("tune_main.ust", ust (150, 5)),
                                               folder.write ("readme.txt", "hello"), folder.sound ("tune vocal.wav", 6.0),
                                               folder.sound ("tune off vocal.wav", 4.0) });

    const auto reading = read ({ zip });
    REQUIRE (reading.parts.size() == 2);
    CHECK (reading.parts[0].name == "tune_main");   // the one with the most in it
    REQUIRE (reading.backings.size() == 2);
    CHECK (reading.backings[0].name == "tune off vocal.wav");
    CHECK (reading.unreadable.isEmpty());

    const auto place = folder.file.getChildFile ("unpacked");
    const auto backing = unpack (reading.backings[0], place);
    REQUIRE (backing);
    CHECK (backing->existsAsFile());
    CHECK (unpack (reading.backings[0], place) == backing);   // and not a second time

    auto song = Song::create ("Untitled");
    juce::UndoManager um;
    const auto result = commit (prepared (reading), song, *backing, "Backing", &um);

    REQUIRE (result.singers.size() == 2);
    CHECK_THAT (song.getTempo(), WithinAbs (150.0, 1e-9));
    REQUIRE (song.getNumGenerators() == 3);
    CHECK (song.getGenerator (0).isUtau());
    CHECK (song.getGenerator (2).getName() == "Backing");

    const auto clips = song.getPlaylist().getClips();
    REQUIRE (clips.size() == 2);
    CHECK (clips[0].getStart() == 0.0);

    // The rest the file starts with is still in front of the first note.
    CHECK_THAT (song.getGenerator (0).getPattern (0).getNotes().front().getStart(), WithinAbs (8.0, 1e-9));

    const auto audio = song.getPlaylist().getAudioClips();
    REQUIRE (audio.size() == 1);
    CHECK (audio[0].getStart() == 0.0);
    CHECK_THAT (audio[0].getLengthSeconds(), WithinAbs (4.0, 1e-3));

    // A different file under the same name is put beside it, not over it.
    const auto other = folder.zip ("again/pack.zip", { folder.write ("x.ust", ust()), folder.sound ("tune off vocal.wav", 5.0) });
    const auto again = read ({ other });
    REQUIRE (again.backings.size() == 1);
    const auto second = unpack (again.backings[0], place);
    REQUIRE (second);
    CHECK (*second != *backing);
    CHECK (backing->existsAsFile());
}

TEST_CASE ("A zip's backing is unpacked inside the folder it is given, whatever the zip is called", "[ustsong]")
{
    const Folder folder;
    const auto reading = read ({ folder.zip ("..zip", { folder.write ("tune.ust", ust()), folder.sound ("tune.wav", 1.0) }) });
    REQUIRE (reading.backings.size() == 1);

    const auto place = folder.file.getChildFile ("unpacked");

    for (const auto* name : { "~carve-test.wav", "\"~carve-test.wav", "tune.wav" })
    {
        auto backing = reading.backings[0];
        backing.name = name;
        const auto file = unpack (backing, place);
        INFO (name);
        REQUIRE (file);
        CHECK (file->getParentDirectory().getParentDirectory() == place);
    }
}

TEST_CASE ("The UST and its backing make the same song in either order", "[ustsong]")
{
    const Folder folder;
    const auto file = folder.write ("tune.ustx", ustx());
    const auto sound = folder.sound ("off.wav", 9.0);
    const auto reading = read ({ file });
    REQUIRE (reading.parts.size() == 2);

    // Together.
    auto together = Song::create ("Untitled");
    commit (prepared (reading), together, sound, "Backing", nullptr);

    // The UST, then the backing onto the empty track it left.
    auto ustFirst = Song::create ("Untitled");
    const auto left = commit (prepared (reading), ustFirst, {}, "Backing", nullptr);
    REQUIRE (left.backingTrack);
    CHECK (ustFirst.getPlaylist().getAudioClips().empty());
    REQUIRE (placeBacking (ustFirst, *left.backingTrack, sound, nullptr));

    // The backing onto a new audio track, or dropped on an empty playlist
    // (which names the track after it), then the UST.
    for (const auto* name : { "Audio 1", "off" })
    {
        auto backingFirst = Song::create ("Untitled");
        const auto track = backingFirst.addGenerator (name, Generator::audioType, nullptr);
        CHECK (takesParts (backingFirst));
        REQUIRE (placeBacking (backingFirst, track, sound, nullptr));
        CHECK (takesParts (backingFirst));

        juce::UndoManager um;
        const auto before = shapeOf (backingFirst);
        commit (prepared (reading), backingFirst, {}, "Backing", &um);
        CHECK (shapeOf (backingFirst) == shapeOf (together));
        CHECK (! takesParts (backingFirst));

        um.undo();
        CHECK (shapeOf (backingFirst) == before);
    }

    CHECK (shapeOf (ustFirst) == shapeOf (together));

    // A name the user gave stays, and so does a backing already there.
    auto named = Song::create ("Untitled");
    placeBacking (named, named.addGenerator ("My mix", Generator::audioType, nullptr), sound, nullptr);
    commit (prepared (reading), named, folder.sound ("another.wav", 2.0), "Backing", nullptr);
    CHECK (named.getGenerator (named.getNumGenerators() - 1).getName() == "My mix");
    CHECK (named.getPlaylist().getAudioClips().size() == 1);
}

TEST_CASE ("Only a song with nothing but its backing takes a UST in", "[ustsong]")
{
    auto song = Song::create ("Untitled");
    CHECK (! takesParts (song));   // an empty one is as good as new
    song.addGenerator ("Audio 1", Generator::audioType, nullptr);
    CHECK (takesParts (song));
    song.addGenerator ("Synth", Generator::synthType, nullptr);
    CHECK (! takesParts (song));
}

TEST_CASE ("A backing that cannot be read gives way to the next, and is said to", "[ustsong]")
{
    const Folder folder;
    const auto tune = folder.write ("tune.ust", ust (150));
    const auto broken = folder.write ("off vocal.wav", "not audio");
    const auto place = folder.file.getChildFile ("unpacked");
    const auto reading = read ({ folder.zip ("pack.zip", { tune, broken, folder.sound ("tune.wav", 3.0) }) });
    REQUIRE (reading.backings.size() == 2);
    CHECK (reading.backings[0].name == "off vocal.wav");

    const auto choice = chooseBacking (reading, place);
    CHECK (choice.file.getFileName() == "tune.wav");
    CHECK (choice.unreadable == juce::StringArray { "off vocal.wav" });

    auto song = Song::create ("Untitled");
    const auto result = commit (prepared (reading), song, choice.file, "Backing", nullptr);
    CHECK (result.backingPlaced);

    const auto report = app::describeUstBacking (reading, choice, result);
    CHECK (report.loaded == "Loaded the backing (tune.wav), one of 2 audio files");
    CHECK (report.problems == juce::StringArray { "Could not read off vocal.wav" });

    // None of them can be: the track is there, empty, and that is what is said.
    const auto none = read ({ tune, broken });
    const auto noChoice = chooseBacking (none, place);
    CHECK (noChoice.file == juce::File());
    auto without = Song::create ("Untitled");
    const auto left = commit (prepared (none), without, noChoice.file, "Backing", nullptr);
    CHECK (! left.backingPlaced);
    CHECK (without.getPlaylist().getAudioClips().empty());
    const auto bad = app::describeUstBacking (none, noChoice, left);
    CHECK (bad.loaded.isEmpty());
    CHECK (bad.problems.size() == 2);

    // The song has a backing: it stays, and the one that came is not said
    // to be in.
    const auto kept = commit (prepared (reading), song, choice.file, "Backing", nullptr);
    CHECK (kept.backingKept);
    CHECK (song.getPlaylist().getAudioClips().size() == 1);
    const auto said = app::describeUstBacking (reading, choice, kept);
    CHECK (said.loaded.isEmpty());
    CHECK (said.problems.size() == 1);

    // With no audio along there is nothing to say.
    const auto alone = read ({ tune });
    const auto quiet = app::describeUstBacking (alone, {}, left);
    CHECK ((quiet.loaded.isEmpty() && quiet.problems.isEmpty()));
}

TEST_CASE ("A UST joins a song begun with pictures", "[ustsong]")
{
    const Folder folder;
    const auto reading = read ({ folder.write ("tune.ust", ust (150)) });
    const auto backing = folder.sound ("off.wav", 4.0);

    auto song = Song::create ("Untitled");
    song.setTempo (120.0, nullptr);
    const auto video = song.addGenerator ("Video", Generator::visualSamplerType, nullptr);
    song.getPlaylist().addVisualClip (video, folder.write ("a.gif", "x"), 8.0, 4.0, nullptr);
    const auto recorded = song.addGenerator ("Audio 1", Generator::audioType, nullptr);
    CHECK (! takesParts (song));

    const auto ready = prepared (reading);
    CHECK (changesTempo (ready, song));
    CHECK (app::describeAddingUst (ready, song).contains ("120 BPM now, 150 BPM after"));

    juce::UndoManager um;
    um.beginNewTransaction();
    const auto before = shapeOf (song);
    const auto result = commit (ready, song, backing, "Backing", &um);

    CHECK (result.backingPlaced);
    CHECK_THAT (song.getTempo(), WithinAbs (150.0, 1e-9));
    REQUIRE (song.getPlaylist().getVisualClips().size() == 1);
    CHECK (song.getPlaylist().getVisualClips()[0].getStart() == 8.0);

    // Not a song that is only its backing: the track keeps its name.
    CHECK (song.findGenerator (recorded.getId())->getName() == "Audio 1");
    CHECK (! changesTempo (ready, song));
    CHECK (! app::describeAddingUst (ready, song).contains ("BPM"));

    um.undo();
    CHECK (shapeOf (song) == before);
}

TEST_CASE ("What is no UST is said to be none", "[ustsong]")
{
    const Folder folder;
    const auto reading = read ({ folder.write ("broken.ust", "nothing here"), folder.write ("broken.ustx", "nor: here") });
    CHECK (reading.parts.empty());
    CHECK (reading.unreadable.size() == 2);
    CHECK (read ({ folder.write ("fake.zip", "PK") }).parts.empty());
    CHECK (hasExtensionIn ("/a/B.USTX", fileWildcard));
    CHECK (! hasExtensionIn ("/a/ust", fileWildcard));
}

TEST_CASE ("A UST's preutterance is read once there is a voicebank", "[ust]")
{
    const auto parsed = voice::ust::parse (ust());
    REQUIRE (parsed);
    CHECK (voice::ust::needsOtoTiming (*parsed));

    auto song = Song::create ("Later");
    auto pattern = song.addGenerator ("V", Generator::utauType, nullptr).createPattern (nullptr, 4.0);
    voice::ust::applyToPattern (*parsed, pattern, {}, nullptr);
    CHECK (pattern.getNotes()[0].getSingParam (Note::SingParam::preutter) == 0);

    pattern.getNotes()[1].setLyric (ka, nullptr);   // the user's by now
    const auto written = voice::ust::applyTiming (*parsed, pattern, [] (const juce::String&, const juce::String&, int)
    {
        return std::optional (std::pair (40.0, 10.0));
    }, nullptr);

    CHECK (written == 1);
    CHECK (pattern.getNotes()[0].getSingParam (Note::SingParam::preutter) == 20);
    CHECK (pattern.getNotes()[1].getSingParam (Note::SingParam::preutter) == 0);
}

//==============================================================================
TEST_CASE ("A clip moved before the song leaves its head out, and gets it back", "[ustsong][playlist]")
{
    auto song = Song::create ("Offset");
    song.setTempo (120.0, nullptr);
    auto singer = song.addGenerator ("V", Generator::utauType, nullptr);
    auto pattern = singer.addPattern ("P", 16.0, nullptr);
    pattern.addNote (0.0, 1.0, 60, 100, nullptr);
    pattern.addNote (8.0, 1.0, 62, 100, nullptr);
    auto clip = song.getPlaylist().addClip (singer, pattern, 0.0, nullptr);
    const auto untouched = clip.state.createCopy();

    PlaylistItem item (clip.state);
    CHECK_THAT (item.getHeadSeconds (song), WithinAbs (0.0, 1e-9));

    item.moveHeadTo (0.25, song, nullptr);
    CHECK_THAT (clip.getStart(), WithinAbs (0.5, 1e-9));
    CHECK (clip.getOffset() == 0.0);

    item.moveHeadTo (-1.0, song, nullptr);   // two beats
    CHECK (clip.getStart() == 0.0);
    CHECK_THAT (clip.getOffset(), WithinAbs (2.0, 1e-9));
    CHECK_THAT (clip.getLength (16.0), WithinAbs (14.0, 1e-9));
    CHECK_THAT (item.getHeadSeconds (song), WithinAbs (-1.0, 1e-9));
    CHECK_THAT (clip.patternBeatAt (1.0, 16.0), WithinAbs (3.0, 1e-9));

    const auto rest = patternsplit::withoutHead (pattern, clip.getOffset());
    REQUIRE (rest.getNumNotes() == 1);
    CHECK_THAT (rest.getNotes()[0].getStart(), WithinAbs (6.0, 1e-9));

    CHECK (findModelProblems (song).empty());

    item.moveHeadTo (0.0, song, nullptr);
    CHECK (clip.state.isEquivalentTo (untouched));
}

TEST_CASE ("Moving a clip's head keeps its other end on what it plays", "[ustsong][playlist]")
{
    REQUIRE (rc::check ("whatever the clip and wherever it goes", []
    {
        auto song = Song::create ("Offset");
        song.setTempo (*rc::gen::inRange (40, 300), nullptr);
        song.addTempoChange (*rc::gen::inRange (1, 40), *rc::gen::inRange (40, 300), nullptr);

        const auto startBeat = *rc::gen::inRange (0, 200) / 4.0;
        const auto length = *rc::gen::inRange (1, 200) / 4.0;
        const auto to = *rc::gen::inRange (-60000, 60000) / 1000.0;
        const bool isAudio = *rc::gen::arbitrary<bool>();

        auto playlist = song.getPlaylist();
        std::optional<PlaylistItem> item;

        if (isAudio)
        {
            item = PlaylistItem (playlist.addAudioClip (song.addGenerator ("A", Generator::audioType, nullptr), juce::File(),
                                                        startBeat, length, nullptr).state);
        }
        else
        {
            auto synth = song.addGenerator ("S", Generator::synthType, nullptr);
            auto pattern = synth.addPattern ("P", 16.0, nullptr);
            auto clip = playlist.addClip (synth, pattern, startBeat, nullptr);

            if (*rc::gen::arbitrary<bool>())
                clip.setLength (length, nullptr);

            item = PlaylistItem (clip.state);
        }

        // How much of the pattern (beats) or the file (seconds) it covers
        // from its head: what a move must not change.
        auto covered = [&]
        {
            return isAudio ? AudioClip (item->state).getOffsetSeconds() + AudioClip (item->state).getLengthSeconds()
                           : PlaylistClip (item->state).getOffset() + *item->getLengthBeats (song);
        };

        const auto before = covered();
        item->moveHeadTo (to, song, nullptr);

        RC_ASSERT (std::abs (covered() - before) < 1.0e-6);
        RC_ASSERT (item->getStart() >= 0.0);
        RC_ASSERT (findModelProblems (song).empty());

        const auto landed = item->getHeadSeconds (song);

        // Held back only where nothing of it would have been left.
        const auto shortest = isAudio ? AudioClip::minLengthSeconds - before
                                      : (PlaylistClip::minLengthBeats - before) * 60.0 / song.getTempo();
        RC_ASSERT (std::abs (landed - std::max (to, shortest)) < 1.0e-6);

        // The same number again is no move at all.
        const auto once = item->state.createCopy();
        item->moveHeadTo (landed, song, nullptr);
        RC_ASSERT (std::abs (item->getHeadSeconds (song) - landed) < 1.0e-6);
        RC_ASSERT (std::abs ((double) once[ids::start] - item->getStart()) < 1.0e-6);
    }));
}

TEST_CASE ("A clip that leaves its pattern's head out splits where it is cut", "[ustsong][playlist]")
{
    auto song = Song::create ("Split");
    song.setTempo (120.0, nullptr);
    auto synth = song.addGenerator ("S", Generator::synthType, nullptr);
    auto pattern = synth.addPattern ("P", 16.0, nullptr);

    for (int beat = 0; beat < 16; ++beat)
        pattern.addNote (beat, 1.0, 40 + beat, 100, nullptr);

    auto clip = song.getPlaylist().addClip (synth, pattern, 0.0, nullptr);
    PlaylistItem (clip.state).moveHeadTo (-1.0, song, nullptr);   // starts on beat 2

    const auto result = patternsplit::splitClip (song, clip, { 4.0 }, nullptr);
    REQUIRE (result);
    REQUIRE (result->clips.size() == 2);
    CHECK_THAT (result->clips[0].getStart(), WithinAbs (0.0, 1e-9));
    CHECK_THAT (result->clips[1].getStart(), WithinAbs (4.0, 1e-9));

    const auto firstHalf = synth.findPattern (result->clips[0].getPatternId());
    const auto secondHalf = synth.findPattern (result->clips[1].getPatternId());
    REQUIRE ((firstHalf && secondHalf));
    CHECK (firstHalf->getNotes().front().getPitch() == 42);
    CHECK (secondHalf->getNotes().front().getPitch() == 46);
    CHECK_THAT (secondHalf->getLengthBeats(), WithinAbs (10.0, 1e-9));
}

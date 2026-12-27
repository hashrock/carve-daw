// A UTAU sequence (.ust) read into a singer's pattern (src/model/UstImport.h):
// the notes, their timing offsets, and the Mode2 pitch and vibrato turned into
// a drawn pitch that, added to the singer's own line, is the UST's line.
//
// Kana are spelled out in UTF-8 bytes, so the file compiles the same whatever
// the compiler's source encoding.

#include <algorithm>
#include <cmath>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "app/UstVoiceReport.h"
#include "model/Singing.h"
#include "model/UstImport.h"

using namespace carve;
using Catch::Matchers::WithinAbs;
using Controller = model::Pattern::Controller;

namespace
{
juce::String u8 (const char* utf8)  { return juce::String (juce::CharPointer_UTF8 (utf8)); }

const auto a  = u8 ("\xe3\x81\x82");   // あ
const auto ka = u8 ("\xe3\x81\x8b");   // か

struct Fixture
{
    model::Song song = model::Song::create ("Ust");
    juce::UndoManager um;
    model::Generator singer = song.addGenerator ("V", model::Generator::utauType, &um);
    model::Pattern pattern = singer.createPattern (&um, 4.0);
};

// Two notes straight after each other, a rest, then one more.
juce::String ust (const juce::String& secondNoteExtra = {})
{
    return "[#VERSION]\nUST Version1.2\n"
           "[#SETTING]\nTempo=120.00\nProjectName=Test\n"
           "[#0000]\nLength=480\nLyric=" + a + "\nNoteNum=60\nIntensity=80\nVelocity=150\n"
           "[#0001]\nLength=960\nLyric=" + ka + "\nNoteNum=62\nPreUtterance=\nVoiceOverlap=\n" + secondNoteExtra +
           "[#0002]\nLength=480\nLyric=R\nNoteNum=60\n"
           "[#0003]\nLength=240\nLyric=" + a + "\nNoteNum=64\nFlags=g-5\n"
           "[#TRACKEND]\n";
}

// The line the imported pattern sings at a beat: the singer's own, plus what
// was drawn.
double sungAt (const model::Pattern& pattern, const voice::ust::ApplyOptions& options, double beat)
{
    const auto ordered = model::singing::inSingingOrder (pattern.getNotes());
    const auto segments = model::singing::lineSegments (ordered, options.voice, options.songMsPerBeat);
    const auto own = model::singing::linePitchAt (segments, beat, options.songMsPerBeat, true);
    REQUIRE (own);
    return *own + pattern.getControllerValue (Controller::singPitch, beat);
}
} // namespace

TEST_CASE ("A UST's notes, lyrics and rests", "[ust]")
{
    const auto parsed = voice::ust::parse (ust());
    REQUIRE (parsed);

    REQUIRE (parsed->notes.size() == 3);
    CHECK (parsed->name == "Test");
    CHECK (parsed->numRests == 1);
    CHECK (parsed->numWithFlags == 1);
    CHECK_THAT (parsed->lengthBeats, WithinAbs (4.5, 1e-9));

    const auto& first = parsed->notes[0];
    CHECK (first.lyric == a);
    CHECK (first.pitch == 60);
    CHECK (first.velocity == 80);
    CHECK (first.consonant == -50);   // Velocity 150: a shorter consonant
    CHECK_THAT (first.length, WithinAbs (1.0, 1e-9));

    CHECK_THAT (parsed->notes[1].start, WithinAbs (1.0, 1e-9));
    CHECK (! parsed->notes[1].preutterMs);   // empty: the oto.ini's
    CHECK_THAT (parsed->notes[2].start, WithinAbs (4.0, 1e-9));
    CHECK (parsed->notes[2].pitchPoints.empty());

    CHECK (! voice::ust::parse ("[#SETTING]\nTempo=120\n"));
    CHECK (! voice::ust::parse ("not a ust"));
}

TEST_CASE ("A UST's tempo turns its milliseconds into beats", "[ust]")
{
    const auto parsed = voice::ust::parse ("[#SETTING]\nTempo=120\n"
                                           "[#0000]\nLength=960\nLyric=a\nNoteNum=60\n"
                                           "[#0001]\nLength=480\nLyric=a\nNoteNum=60\nTempo=60\n");
    REQUIRE (parsed);
    REQUIRE (parsed->tempos.size() == 2);
    CHECK_THAT (parsed->msAt (2.0), WithinAbs (1000.0, 1e-6));
    CHECK_THAT (parsed->msAt (3.0), WithinAbs (2000.0, 1e-6));
    CHECK_THAT (parsed->beatAt (1500.0), WithinAbs (2.5, 1e-9));
    CHECK_THAT (parsed->beatAt (500.0), WithinAbs (1.0, 1e-9));
}

TEST_CASE ("A UST with no pitch of its own sings the singer's own line", "[ust]")
{
    Fixture f;
    const auto parsed = voice::ust::parse (ust());
    REQUIRE (parsed);

    voice::ust::ApplyOptions options;
    options.voice = { 30.0, 5.5, 40.0 };
    const auto result = voice::ust::applyToPattern (*parsed, f.pattern, options, &f.um);

    CHECK (result.numNotes == 3);
    CHECK (result.numWithPitch == 0);
    CHECK (! f.pattern.hasControllerPoints (Controller::singPitch));

    const auto notes = model::singing::inSingingOrder (f.pattern.getNotes());
    REQUIRE (notes.size() == 3);
    CHECK (notes[0].getLyric() == a);
    CHECK (notes[0].getVelocity() == 80);
    CHECK (notes[0].getSingParam (model::Note::SingParam::consonant) == -50);
    CHECK (notes[1].getLyric() == ka);
    CHECK_THAT (f.pattern.getLengthBeats(), WithinAbs (8.0, 1e-9));   // grown to whole bars
}

TEST_CASE ("A UST's Mode2 pitch and vibrato are what the pattern sings", "[ust]")
{
    // The second note: from the first one's pitch 40 ms before its start, up
    // to its own by 60 ms after, a quarter tone over at 200 ms, back by 400;
    // a vibrato over its last half.
    const auto parsed = voice::ust::parse (ust ("PBS=-40;0\nPBW=100,140,200\nPBY=0,5,0\nPBM=,s,\n"
                                                "VBR=50,200,40,20,20,0,0\n"));
    REQUIRE (parsed);
    const auto& note = parsed->notes[1];
    REQUIRE (note.pitchPoints.size() == 4);
    CHECK_THAT (note.pitchPoints[0].semitones, WithinAbs (-2.0, 1e-9));   // from the note before
    CHECK_THAT (voice::ust::pitchOffsetAt (note, 60.0), WithinAbs (0.0, 1e-9));
    CHECK_THAT (voice::ust::pitchOffsetAt (note, 200.0), WithinAbs (0.5, 1e-9));
    CHECK_THAT (voice::ust::pitchOffsetAt (note, 130.0), WithinAbs (0.25, 1e-9));   // straight
    REQUIRE (note.vibrato);
    CHECK_THAT (voice::ust::vibratoAt (note, 1000.0, 400.0), WithinAbs (0.0, 1e-9));   // not yet

    Fixture f;
    voice::ust::ApplyOptions options;
    options.voice = { 30.0, 5.5, 40.0 };
    const auto result = voice::ust::applyToPattern (*parsed, f.pattern, options, &f.um);
    CHECK (result.numWithPitch == 1);
    CHECK (result.numWithVibrato == 1);

    const auto notes = model::singing::inSingingOrder (f.pattern.getNotes());
    CHECK (notes[1].getSingParam (model::Note::SingParam::vibrato)
           == model::Note::minSingParam (model::Note::SingParam::vibrato));

    // Tempo 120 here and in the song: 500 ms a beat. The second note
    // starts at beat 1 (500 ms).
    const auto beatOf = [] (double msIntoSecond) { return 1.0 + msIntoSecond / 500.0; };
    const auto tolerance = 0.03;   // drawn points 1/64 beat apart

    for (const auto ms : { 60.0, 130.0, 200.0, 300.0, 450.0, 520.0, 600.0, 700.0, 850.0, 950.0 })
    {
        INFO ("ms into the note: " << ms);
        const auto expected = 62.0 + voice::ust::pitchOffsetAt (note, ms) + voice::ust::vibratoAt (note, 1000.0, ms);
        CHECK_THAT (sungAt (f.pattern, options, beatOf (ms)), WithinAbs (expected, tolerance));
    }

    // The first note, before the second's line reaches back, and the last,
    // after the rest: untouched.
    CHECK_THAT (f.pattern.getControllerValue (Controller::singPitch, 0.5), WithinAbs (0.0, 1e-6));
    CHECK_THAT (f.pattern.getControllerValue (Controller::singPitch, 4.2), WithinAbs (0.0, 1e-6));

    // One undo step takes it all back.
    f.um.undo();
    CHECK (f.pattern.getNotes().empty());
    CHECK (! f.pattern.hasControllerPoints (Controller::singPitch));
}

TEST_CASE ("A UST's preutterance and overlap, against the oto.ini's", "[ust]")
{
    const auto parsed = voice::ust::parse ("[#SETTING]\nTempo=120\n"
                                           "[#0000]\nLength=480\nLyric=a\nNoteNum=60\nPreUtterance=80\nVoiceOverlap=10\nVelocity=0\n"
                                           "[#0001]\nLength=480\nLyric=ka\nNoteNum=60\nPreUtterance=50\n");
    REQUIRE (parsed);

    Fixture f;
    voice::ust::ApplyOptions options;
    juce::StringArray asked;
    options.otoTiming = [&asked] (const juce::String& lyric, const juce::String& before, int)
        -> std::optional<std::pair<double, double>>
    {
        asked.add (before + "|" + lyric);
        return std::pair { 50.0, 20.0 };
    };

    const auto result = voice::ust::applyToPattern (*parsed, f.pattern, options, &f.um);
    CHECK (asked.joinIntoString (",") == "|a,a|ka");
    CHECK (result.numWithTiming == 1);

    const auto notes = model::singing::inSingingOrder (f.pattern.getNotes());
    using P = model::Note::SingParam;
    // Velocity 0: consonant twice as long, which UTAU applies to the UST's
    // preutterance (80 -> 160) as Carve does to the oto.ini's (50 -> 100).
    CHECK (notes[0].getSingParam (P::consonant) == 100);
    CHECK (notes[0].getSingParam (P::preutter) == 60);
    CHECK (notes[0].getSingParam (P::overlap) == -20);
    CHECK (notes[1].getSingParam (P::preutter) == 0);   // the same as the oto.ini
    CHECK (notes[1].getSingParam (P::overlap) == 0);    // not in the UST
}

TEST_CASE ("A UST's start point moves the sound as UTAU leaves its head out", "[ust]")
{
    using P = model::Note::SingParam;
    const auto noteWith = [] (const juce::String& extra)
    {
        const auto parsed = voice::ust::parse ("[#SETTING]\nTempo=120\n[#0000]\nLength=480\nLyric=a\nNoteNum=60\n" + extra + "\n");
        REQUIRE (parsed);
        return *parsed;
    };
    const voice::ust::OtoTiming oto = [] (const juce::String&, const juce::String&, int) { return std::optional (std::pair (100.0, 40.0)); };
    const auto offsetsOf = [] (const model::Pattern& pattern)
    {
        const auto note = pattern.getNotes()[0];
        return std::pair (note.getSingParam (P::preutter), note.getSingParam (P::overlap));
    };
    const auto apply = [] (const voice::ust::ImportedUst& ust, model::Pattern& pattern, const voice::ust::OtoTiming& otoTiming)
    {
        voice::ust::ApplyOptions options;
        options.otoTiming = otoTiming;
        voice::ust::applyToPattern (ust, pattern, options, nullptr);
    };
    Fixture f;

    // The oto.ini's own timing: the start point alone, voicebank or none.
    apply (noteWith ("StartPoint=30"), f.pattern, {});
    CHECK (offsetsOf (f.pattern) == std::pair (30, 30));
    apply (noteWith ("StartPoint=-20"), f.pattern, oto);
    CHECK (offsetsOf (f.pattern) == std::pair (-20, -20));

    // The preutterance shortened by what is left out: the consonant stays
    // where it was, twice as long or not.
    apply (noteWith ("StartPoint=30\nPreUtterance=70\nVoiceOverlap=10"), f.pattern, oto);
    CHECK (offsetsOf (f.pattern) == std::pair (0, 0));
    apply (noteWith ("StartPoint=60\nPreUtterance=70\nVelocity=0"), f.pattern, oto);
    CHECK (offsetsOf (f.pattern) == std::pair (0, 60));

    // Those two together or not at all, and once there is a voicebank to ask.
    const auto stated = noteWith ("StartPoint=50\nPreUtterance=70");
    apply (stated, f.pattern, {});
    CHECK (offsetsOf (f.pattern) == std::pair (0, 0));
    CHECK (voice::ust::applyTiming (stated, f.pattern, oto, nullptr) == 1);
    CHECK (offsetsOf (f.pattern) == std::pair (20, 50));

    // Too far in to be this: said, and left out.
    const auto tooFar = noteWith ("StartPoint=400");
    CHECK (tooFar.numWithStartPoint == 1);
    apply (tooFar, f.pattern, oto);
    CHECK (offsetsOf (f.pattern) == std::pair (0, 0));
}

namespace
{
// Notes straight after each other, each with these lines of its own; an empty
// one is a rest.
juce::String notesWith (const juce::StringArray& extras)
{
    auto text = juce::String ("[#SETTING]\nTempo=120\n");

    for (int i = 0; i < extras.size(); ++i)
        text << "[#" << juce::String (i).paddedLeft ('0', 4) << "]\nLength=480\nNoteNum=60\nLyric=" << (extras[i].isEmpty() ? "R" : "a") << "\n"
             << extras[i] << "\n";

    return text + "[#TRACKEND]\n";
}

int envelopesIn (const juce::StringArray& envelopes)
{
    juce::StringArray extras;

    for (const auto& envelope : envelopes)
        extras.add (envelope.isEmpty() ? envelope : "Envelope=" + envelope);

    const auto parsed = voice::ust::parse (notesWith (extras));
    REQUIRE (parsed);
    return (int) std::count_if (parsed->notes.begin(), parsed->notes.end(), [] (const auto& note) { return note.envelope.has_value(); });
}
} // namespace

TEST_CASE ("A UST's envelopes are read where they are more than crossfades", "[ust]")
{
    // UTAU's own, however much of it is written.
    CHECK (envelopesIn ({ "0,5,35,0,100,100,0" }) == 0);
    CHECK (envelopesIn ({ "0,5,35,0,100,100,0,%" }) == 0);
    CHECK (envelopesIn ({ "0,5,35,0,100,100,0,%,0,10,100" }) == 0);

    // Said nothing, or cut short: UTAU sings its own.
    CHECK (envelopesIn ({ " ", "0,5,35" }) == 0);

    // What tools write on every note, half a dB from level.
    CHECK (envelopesIn ({ "0,0,10,0,100,96,0", "0,0,10,0,100,96,0" }) == 0);

    // UTAU's crossfade buttons: P2P3, P1P4, and UTAU-Synth's.
    CHECK (envelopesIn ({ "0,5,153.4,0,100,100,0", "0,153.4,35,0,100,100,0" }) == 0);
    CHECK (envelopesIn ({ "0,5,20,0,100,100,100,%,68", "68,5,35,100,100,100,0" }) == 0);
    CHECK (envelopesIn ({ "5.0,1.0,0.0,100.0,100.0,100.0,100.0,7.0,80.0,1.0,100.0,0.0,1.0,100.0,1.0,100.0",
                          "80.0,0.0,1.0,100.0,100.0,100.0,100.0,7.0,35.0,1.0,100.0,0.0,1.0,100.0,1.0,100.0" }) == 0);

    // A level of its own, at any of the points.
    CHECK (envelopesIn ({ "0,5,35,0,60,100,0" }) == 1);
    CHECK (envelopesIn ({ "0,5,35,0,100,60,0" }) == 1);
    CHECK (envelopesIn ({ "0,5,35,0,100,100,0,%,0,200,40" }) == 1);
    CHECK (envelopesIn ({ "5,5,35,150,100,100,0" }) == 1);
    CHECK (envelopesIn ({ "0,5,35,0,100,100,150,%,20" }) == 1);

    // A fade by hand: into the rest after it, out of the one before, and one
    // the next note does not come in under.
    CHECK (envelopesIn ({ "0,5,300,0,100,100,0", "", "0,300,35,0,100,100,0" }) == 2);
    CHECK (envelopesIn ({ "0,5,300,0,100,100,0", "0,5,35,0,100,100,0" }) == 1);

    // As long as the overlap the file states is the overlap, not a fade.
    const auto stated = voice::ust::parse (notesWith ({ "Envelope=0,5,90,0,100,100,0", "VoiceOverlap=90\nEnvelope=0,5,35,0,100,100,0",
                                                        "VoiceOverlap=80\nEnvelope=0,80,35,0,100,100,0" }));
    REQUIRE (stated);
    CHECK (std::none_of (stated->notes.begin(), stated->notes.end(), [] (const auto& note) { return note.envelope.has_value(); }));
}

TEST_CASE ("A UST's envelopes are the pattern's dynamics", "[ust]")
{
    // At 120 BPM a note is 500 ms, a beat.
    Fixture f;
    const auto apply = [&f] (const juce::StringArray& extras, const voice::ust::OtoTiming& otoTiming = {})
    {
        const auto parsed = voice::ust::parse (notesWith (extras));
        REQUIRE (parsed);
        auto pattern = f.singer.createPattern (nullptr, 4.0);
        voice::ust::ApplyOptions options;
        options.otoTiming = otoTiming;
        voice::ust::applyToPattern (*parsed, pattern, options, nullptr);
        return pattern;
    };
    const auto dbAt = [] (const model::Pattern& pattern, double ms) { return pattern.getControllerValue (Controller::singDynamics, ms / 500.0); };
    const auto gainAt = [&dbAt] (const model::Pattern& pattern, double ms) { return juce::Decibels::decibelsToGain ((double) dbAt (pattern, ms)); };

    // Only crossfades: nothing is drawn, and what was drawn before stays.
    CHECK (! apply ({ "Envelope=0,5,35,0,100,100,0", "Envelope=0,5,35,0,100,100,0" }).hasControllerPoints (Controller::singDynamics));

    // Swelling to 200% over the note, level before it and after. The ends are
    // the singer's crossfades, not the envelope's 5 and 35 ms fades.
    {
        const auto pattern = apply ({ "", "Envelope=0,5,35,0,100,100,0", "Envelope=0,5,35,0,50,200,0", "Envelope=0,5,35,0,100,100,0", "" });
        CHECK_THAT (dbAt (pattern, 700.0), WithinAbs (0.0, 1e-3));
        CHECK_THAT (gainAt (pattern, 1003.0), WithinAbs (0.5, 0.01));
        CHECK_THAT (gainAt (pattern, 1235.0), WithinAbs (1.25, 0.03));   // straight in gain, as UTAU draws it
        CHECK_THAT (gainAt (pattern, 1480.0), WithinAbs (2.0, 0.01));
        CHECK_THAT (dbAt (pattern, 1510.0), WithinAbs (0.0, 1e-3));
        CHECK_THAT (dbAt (pattern, 1900.0), WithinAbs (0.0, 1e-3));
    }

    // A fade out by hand into the rest after it, to the lowest there is, and
    // back at rest for the next phrase.
    {
        const auto pattern = apply ({ "Envelope=0,5,300,0,100,100,0", "", "Envelope=0,5,35,0,100,100,0" });
        CHECK_THAT (dbAt (pattern, 190.0), WithinAbs (0.0, 1e-3));
        CHECK_THAT (gainAt (pattern, 350.0), WithinAbs (0.5, 0.02));
        CHECK_THAT (dbAt (pattern, 500.0), WithinAbs (-24.0, 1e-3));
        CHECK_THAT (dbAt (pattern, 520.0), WithinAbs (0.0, 1e-3));
    }

    // The point in the middle, and a fade in after a rest: no ramp towards it
    // over the notes before.
    {
        const auto pattern = apply ({ "Envelope=0,5,35,0,100,100,0", "", "Envelope=0,200,35,0,100,100,0,%,0,150,50" });
        CHECK_THAT (dbAt (pattern, 400.0), WithinAbs (0.0, 1e-3));
        CHECK_THAT (dbAt (pattern, 980.0), WithinAbs (0.0, 1e-3));
        CHECK_THAT (dbAt (pattern, 1003.0), WithinAbs (-24.0, 1e-3));
        CHECK_THAT (gainAt (pattern, 1100.0), WithinAbs (0.5, 0.02));
        CHECK_THAT (gainAt (pattern, 1200.0), WithinAbs (1.0, 0.02));
        CHECK_THAT (gainAt (pattern, 1350.0), WithinAbs (0.5, 0.02));
    }

    // From where the sound starts, its preutterance before the note, once the
    // one before is gone (its overlap): the file's, or the oto.ini's.
    const auto fromOto = [] (const juce::String&, const juce::String&, int) { return std::optional (std::pair (100.0, 40.0)); };

    for (const auto& pattern : { apply ({ "Envelope=0,5,35,0,100,100,0", "PreUtterance=100\nVoiceOverlap=40\nEnvelope=0,5,35,0,50,50,0" }),
                                 apply ({ "Envelope=0,5,35,0,100,100,0", "Envelope=0,5,35,0,50,50,0" }, fromOto) })
    {
        CHECK_THAT (dbAt (pattern, 399.0), WithinAbs (0.0, 1e-2));
        CHECK_THAT (gainAt (pattern, 441.0), WithinAbs (0.5, 0.01));
    }
}

TEST_CASE ("A UST's old Mode1 pitch is what the pattern sings", "[ust]")
{
    // At 120 a value every 5.2 ms, from 52 ms before the note: at rest until it
    // starts, then up to 100 cents over by 52 ms after, held to 104 ms.
    juce::String bend = "0";

    for (int i = 1; i <= 30; ++i)
        bend << "," << juce::jlimit (0, 100, (i - 10) * 10);

    const auto parsed = voice::ust::parse (ust ("PBStart=-52.083333333\nPitchBend=" + bend + "\nVBR=50,200,40,20,20,0,0\n"));
    REQUIRE (parsed);
    const auto& note = parsed->notes[1];
    REQUIRE (note.pitchPoints.size() == 4);   // where it bends, and back after the last
    CHECK_THAT (note.pitchPoints[0].ms, WithinAbs (0.0, 5.3));
    CHECK_THAT (voice::ust::pitchOffsetAt (note, 26.0), WithinAbs (0.5, 0.01));
    CHECK_THAT (voice::ust::pitchOffsetAt (note, 80.0), WithinAbs (1.0, 1e-9));
    CHECK_THAT (voice::ust::pitchOffsetAt (note, 200.0), WithinAbs (0.0, 1e-9));
    CHECK (note.vibrato);
    CHECK (app::describeUstLeftOut ({ *parsed }).size() == 1);   // the flags of the last note

    Fixture f;
    voice::ust::ApplyOptions options;
    options.voice = { 30.0, 5.5, 40.0 };
    CHECK (voice::ust::applyToPattern (*parsed, f.pattern, options, &f.um).numWithPitch == 1);

    for (const auto ms : { 26.0, 80.0, 200.0, 700.0 })
    {
        INFO ("ms into the note: " << ms);
        CHECK_THAT (sungAt (f.pattern, options, 1.0 + ms / 500.0),
                    WithinAbs (62.0 + voice::ust::pitchOffsetAt (note, ms) + voice::ust::vibratoAt (note, 1000.0, ms), 0.06));
    }

    // Mode2's is the one sung where a note has both, and all 0 is none.
    const auto both = voice::ust::parse (ust ("PBS=-40\nPBW=100\nPBStart=0\nPitchBend=0,50,100\n"));
    REQUIRE (both);
    CHECK (both->notes[1].pitchPoints.size() == 2);
    const auto level = voice::ust::parse (ust ("PBStart=-20\nPitchBend=0,0,,0\n"));
    REQUIRE (level);
    CHECK (level->notes[1].pitchPoints.empty());
}

TEST_CASE ("What a UST says that is not read is said, with how many notes", "[ust]")
{
    const auto plain = voice::ust::parse (notesWith ({ "StartPoint=42\nModulation=0\nFlags=", "StartPoint=\nModuration=0" }));
    REQUIRE (plain);
    CHECK (plain->numWithStartPoint == 0);
    CHECK (plain->numWithModulation == 0);
    CHECK (app::describeUstLeftOut ({ *plain }).isEmpty());

    const auto parsed = voice::ust::parse (notesWith ({ "StartPoint=420\nModulation=40", "StartPoint=-350\nModuration=30", "Modulation=-20",
                                                        "Envelope=0,5,35,0,60,60,0" }));
    REQUIRE (parsed);
    CHECK (parsed->numWithStartPoint == 2);
    CHECK (parsed->numWithModulation == 3);

    // One line for each kind, over all the parts.
    CHECK (app::describeUstLeftOut ({ *parsed, *plain, *parsed })
           == juce::StringArray { "The start point (STP) on 4 notes is too far in, and was not read.",
                                  "Modulation on 6 notes was not read." });
}

// Found by the UST fuzzer (fuzz/corpus/ust): numbers no UTAU writes, which
// put notes at infinity, cast a double far outside an int's range, and made
// the drawn pitch of one long note take for ever.
TEST_CASE ("A UST's broken numbers stay numbers", "[ust]")
{
    const auto parsed = voice::ust::parse ("[#SETTING]\nTempo=1e-300\n"
                                           "[#0000]\nLength=1e999\nLyric=R\n"
                                           "[#0001]\nLength=1e300\nLyric=a\nNoteNum=1e300\nVBR=65,180,35\n"
                                           "PBS=-1e999;5\nPBW=1e308,1e308\n");
    REQUIRE (parsed);
    REQUIRE (parsed->notes.size() == 1);

    const auto& note = parsed->notes[0];
    CHECK (note.pitch == 127);
    CHECK (std::isfinite (note.start));
    CHECK (std::isfinite (note.length));
    CHECK (parsed->getTempo() == model::TempoChange::minBpm);

    for (const auto& point : note.pitchPoints)
        CHECK (std::isfinite (point.ms));

    Fixture f;
    voice::ust::applyToPattern (*parsed, f.pattern, {}, &f.um);
    CHECK (std::isfinite (f.pattern.getLengthBeats()));

    // The vibrato is drawn, but as a bounded number of points, not one every
    // 1/64 of a beat for ten thousand bars.
    const auto points = f.pattern.getControllerPoints (Controller::singPitch);
    CHECK (! points.empty());
    CHECK (points.size() < 10000);
}

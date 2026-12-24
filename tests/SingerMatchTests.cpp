// The voicebanks a project's singers are found among (voice/SingerMatch.h),
// and what the parts of an opened UST get for theirs. The folders are made
// here, as OpenUtau, a zip and the sound library leave them.

#include <catch2/catch_test_macros.hpp>

#include "app/UstVoiceReport.h"
#include "model/UstSongImport.h"
#include "voice/SingerMatch.h"

using namespace carve;
using voice::singers::folded;
using voice::singers::findVoicebanks;
using voice::singers::match;

namespace
{
juce::String u8 (const char* utf8)  { return juce::String (juce::CharPointer_UTF8 (utf8)); }

const auto hayane = u8 ("\xe3\x83\x8f\xe3\x83\xa4\xe3\x83\x8d");              // ハヤネ
const auto halfHayane = u8 ("\xef\xbe\x8a\xef\xbe\x94\xef\xbe\x88");          // the same, half width

struct Singers
{
    juce::File root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("carve-singers-" + juce::Uuid().toString());

    Singers()   { root.createDirectory(); }
    ~Singers()  { root.deleteRecursively(); }

    // A voicebank of one sound, whose name is `name` if it has one.
    juce::File add (const juce::String& path, const juce::String& name = {}, const juce::String& otoIn = {}) const
    {
        const auto folder = root.getChildFile (path);
        const auto oto = (otoIn.isEmpty() ? folder : folder.getChildFile (otoIn)).getChildFile ("oto.ini");
        oto.create();
        oto.replaceWithText ("a.wav=a,0,50,0,40,10\n");

        if (name.isNotEmpty())
            folder.getChildFile ("character.txt").replaceWithText ("name=" + name + "\n");

        return folder;
    }

    std::vector<juce::File> all() const  { return findVoicebanks ({ root }); }
};

juce::String ustxOf (const juce::StringArray& singers)
{
    juce::String tracks = "tracks:\n", parts = "voice_parts:\n";

    for (int i = 0; i < singers.size(); ++i)
    {
        tracks << "- singer: " << singers[i] << "\n  track_name: T" << i << "\n";
        parts << "- name: P\n  track_no: " << i << "\n  position: 0\n  notes:\n  - position: 0\n    duration: 480\n    tone: 60\n    lyric: a\n";
    }

    return "ustx_version: \"0.6\"\ntempos:\n- position: 0\n  bpm: 120\n" + tracks + parts;
}
} // namespace

TEST_CASE ("Names are compared without case, width or the space around them", "[singer]")
{
    CHECK (folded ("  Zetto ") == "zetto");
    CHECK (folded (u8 ("\xef\xbc\xba\xef\xbd\x85\xef\xbd\x94\xef\xbd\x94\xef\xbd\x8f\xe3\x80\x80")) == "zetto");   // full width, and its space
    CHECK (folded (halfHayane) == hayane);
    CHECK (folded (u8 ("\xef\xbc\x88\xe7\x97\x85\xef\xbc\x89")) == u8 ("(\xe7\x97\x85)"));                       // （病）

    // ガパヅヴ: half width with marks after, and full with combining ones.
    const auto whole = u8 ("\xe3\x82\xac\xe3\x83\x91\xe3\x83\x85\xe3\x83\xb4");
    CHECK (folded (u8 ("\xef\xbd\xb6\xef\xbe\x9e\xef\xbe\x8a\xef\xbe\x9f\xef\xbe\x82\xef\xbe\x9e\xef\xbd\xb3\xef\xbe\x9e")) == whole);
    CHECK (folded (u8 ("\xe3\x82\xab\xe3\x82\x99\xe3\x83\x8f\xe3\x82\x9a\xe3\x83\x84\xe3\x82\x99\xe3\x82\xa6\xe3\x82\x99")) == whole);

    // The same for other scripts, on every system: é, ế (two marks), 한글.
    CHECK (folded (u8 ("e\xcc\x81")) == u8 ("\xc3\xa9"));
    CHECK (folded (u8 ("e\xcc\x82\xcc\x81")) == u8 ("\xe1\xba\xbf"));
    CHECK (folded (u8 ("\xe1\x84\x92\xe1\x85\xa1\xe1\x86\xab\xe1\x84\x80\xe1\x85\xb3\xe1\x86\xaf")) == u8 ("\xed\x95\x9c\xea\xb8\x80"));
    CHECK (folded (hayane) != folded (u8 ("\xe3\x81\xaf\xe3\x82\x84\xe3\x81\xad")));                             // hiragana is another name
}

TEST_CASE ("Voicebanks are found where they are kept", "[singer]")
{
    const Singers s;
    const auto plain = s.add ("Plain");
    const auto pitched = s.add ("zip/Pitched", "P", "C4");       // its recordings a level down
    const auto cvc = s.add ("Singer/CVC", "S CVC");
    s.root.getChildFile ("Empty/Nothing").createDirectory();
    s.add ("1/2/3/4/TooDeep");

    const auto found = s.all();
    const auto has = [&found] (const juce::File& f) { return std::find (found.begin(), found.end(), f) != found.end(); };
    CHECK (has (plain));
    CHECK (has (pitched));
    CHECK (has (cvc));
    CHECK (! has (s.root));
    CHECK (! has (pitched.getParentDirectory()));                // only holds it
    CHECK (! has (s.root.getChildFile ("Empty")));
    CHECK (! has (s.root.getChildFile ("1/2/3/4/TooDeep")));

    // A voicebank given as the place itself, once however often it is given.
    CHECK (findVoicebanks ({ plain, plain }) == std::vector<juce::File> { plain });
    CHECK (findVoicebanks ({ s.root.getChildFile ("gone") }).empty());
    CHECK (findVoicebanks ({ s.root }, [] { return true; }).empty());
}

TEST_CASE ("A singer is found by its folder, then by its name", "[singer]")
{
    const Singers s;
    const auto cvc = s.add (hayane + "_hayane/" + hayane + "_CVC", "Hayane");
    const auto zetto = s.add ("ZettoV2", "Zetto");
    const auto named = s.add ("Other", "ZettoV2");

    CHECK (match (hayane + "_hayane\\" + hayane + "_CVC", s.all()) == cvc);
    CHECK (match (hayane + "_hayane/" + hayane + "_CVC", s.all()) == cvc);
    CHECK (match ("elsewhere\\" + halfHayane + "_cvc ", s.all()) == cvc);
    CHECK (match ("zettov2", s.all()) == zetto);                 // the folder before the name
    CHECK (match ("zetto", s.all()) == zetto);
    CHECK (match ("Zett", s.all()) == std::nullopt);             // no guessing
    CHECK (match ("", s.all()) == std::nullopt);
    CHECK (match ("\\", s.all()) == std::nullopt);

    // As UTAU writes one.
    CHECK (match ("C:\\Program Files\\UTAU\\voice\\Other\\", s.all()) == named);
    CHECK (match ("%VOICE%Other", s.all()) == named);
}

TEST_CASE ("Of several the one with more of the path in common is taken", "[singer]")
{
    const Singers s;
    const auto a = s.add ("A/CVC", "One"), b = s.add ("B/CVC", "One"), deep = s.add ("x/B/CVC");
    CHECK (match ("B\\CVC", s.all()) == b);
    CHECK (match ("X\\B\\CVC", s.all()) == deep);
    CHECK (match ("CVC", s.all()) == a);                         // the first
    CHECK (match ("B\\One", s.all()) == b);                      // by name too
}

TEST_CASE ("Each part of a project is sung by its own singer", "[singer][ustsong]")
{
    const Singers s;
    const auto main = s.add ("Main"), choir = s.add ("Group/Choir"), last = s.add ("Last");
    const auto file = s.root.getChildFile ("song.ustx");
    file.replaceWithText (ustxOf ({ "Main", "Group\\Choir", "Main", "Nobody", "\"\"" }));

    const auto reading = model::ustsong::read ({ file });
    REQUIRE (reading.parts.size() == 5);
    CHECK (reading.parts[1].singer == "Group\\Choir");

    const auto voices = model::ustsong::chooseVoices (reading, s.all(), last);
    REQUIRE (voices.size() == 5);
    CHECK (voices[0].folder == main);
    CHECK (voices[1].folder == choir);
    CHECK (voices[3].folder == last);
    CHECK (voices[4].folder == last);
    CHECK (voices[1].isSingers);
    CHECK (! voices[3].isSingers);
    CHECK (voices[3].otoTiming);

    const auto prepared = model::ustsong::prepare (reading, model::Song::create ("Untitled"), voices);
    REQUIRE (prepared.singers.size() == 5);
    CHECK (prepared.singers[0].getVoicebankFolder() == main);
    CHECK (prepared.singers[1].getVoicebankFolder() == choir);
    CHECK (prepared.singers[2].getVoicebankFolder() == main);
    CHECK (prepared.singers[4].getVoicebankFolder() == last);

    const auto said = app::describeUstVoices (reading.parts, voices);
    REQUIRE (said.size() == 4);
    CHECK (said[0] == "T0, T2: found Main");
    CHECK (said[1] == "T1: found Choir");
    CHECK (said[2] == "T3: Nobody not found, so Last was loaded instead");
    CHECK (said[3] == "T4: no singer named, so Last was loaded");

    // With nothing to sing in their place, those wait for one.
    const auto without = model::ustsong::chooseVoices (reading, s.all(), {});
    CHECK (without[0].folder == main);
    CHECK (without[3].folder == juce::File());
    CHECK (model::ustsong::prepare (reading, model::Song::create ("Untitled"), without).singers[3].getSounds().empty());
    CHECK (app::describeUstVoices (reading.parts, without)[2] == "T3: Nobody not found. Choose a voicebank");
}

TEST_CASE ("A UST's VoiceDir names its singer", "[singer][ust]")
{
    const auto parsed = voice::ust::parse ("[#SETTING]\nTempo=120\nVoiceDir=%VOICE%Someone\n[#0000]\nLength=480\nLyric=a\nNoteNum=60\n[#TRACKEND]\n");
    REQUIRE (parsed);
    CHECK (parsed->singer == "%VOICE%Someone");
}

TEST_CASE ("OpenUtau's singers are looked for where it installs them", "[singer]")
{
    const auto folder = voice::singers::openUtauFolder();
    CHECK (folder.getFileName() == "Singers");
    CHECK (folder.getParentDirectory().getFileName() == "OpenUtau");
    const auto data = folder.getParentDirectory().getParentDirectory();

   #if JUCE_MAC
    CHECK (data == juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library"));
   #elif JUCE_WINDOWS
    CHECK (data == juce::File::getSpecialLocation (juce::File::userDocumentsDirectory));
   #else
    const auto stated = juce::SystemStats::getEnvironmentVariable ("XDG_DATA_HOME", {});
    CHECK (data == (stated.isNotEmpty() ? juce::File (stated)
                                        : juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".local/share")));
   #endif

    // As it lays them out: a singer's folder with a name but no sounds, and
    // its voicebanks inside, each a singer to the .ustx.
    const Singers s;
    const auto single = s.add ("Singers/Teto/Single"), connected = s.add ("Singers/Teto/Connected", "Teto VCV");
    s.root.getChildFile ("Singers/Teto/character.txt").replaceWithText ("name=Teto\n");
    const auto found = findVoicebanks ({ s.root.getChildFile ("Singers") });
    CHECK (match ("Teto\\Single", found) == single);
    CHECK (match ("Teto/Connected", found) == connected);
}

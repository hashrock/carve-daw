// A voicebank's zip, unpacked by the app (src/voice/VoicebankArchive.h): the
// names of a zip from Japanese Windows (Shift_JIS, no UTF-8 flag), the folder
// that is the bank, paths that would leave the folder, and the install
// itself, read back by Voicebank::load (#166).
//
// The zips are built here byte by byte, so each test says exactly what is
// in its directory. Kana are spelled in bytes, as
// in VoicebankTests.cpp, so the file compiles the same in any encoding.

#include <catch2/catch_test_macros.hpp>

#include "voice/Voicebank.h"
#include "voice/VoicebankArchive.h"

namespace
{

namespace archive = carve::voice::archive;

juce::String u8 (const char* utf8)  { return juce::String (juce::CharPointer_UTF8 (utf8)); }

const auto a  = u8 ("\xe3\x81\x82");   // あ
const auto ka = u8 ("\xe3\x81\x8b");   // か
const auto ga = u8 ("\xe3\x81\x8c");   // が, composed

// Shift_JIS: あ is 82 A0, か is 82 A9.
const std::string sjisA ("\x82\xa0", 2);
const std::string sjisKa ("\x82\xa9", 2);

constexpr juce::uint16 utf8Flag = 1u << 11;

juce::uint32 crc32 (const std::string& data)
{
    juce::uint32 crc = 0xffffffff;

    for (const auto byte : data)
    {
        crc ^= (juce::uint8) byte;

        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

// A zip of stored entries, each named by raw bytes, with or without the
// UTF-8 flag. A name ending in '/' is a folder.
struct ZipBuilder
{
    struct Item { std::string name, data; juce::uint16 flags = 0; bool deflated = false; };
    std::vector<Item> items;

    ZipBuilder& add (std::string name, std::string data = {}, juce::uint16 flags = 0)
    {
        items.push_back ({ std::move (name), std::move (data), flags });
        return *this;
    }

    // Deflated, as zip tools pack nearly everything: raw deflate, no zlib
    // header (negative window bits).
    ZipBuilder& addDeflated (std::string name, std::string data)
    {
        items.push_back ({ std::move (name), std::move (data), 0, true });
        return *this;
    }

    static std::string deflate (const std::string& data)
    {
        juce::MemoryOutputStream packed;

        {
            juce::GZIPCompressorOutputStream zipper (packed, 9, -15);
            zipper.write (data.data(), data.size());
        }

        return { static_cast<const char*> (packed.getData()), packed.getDataSize() };
    }

    juce::MemoryBlock build() const
    {
        juce::MemoryOutputStream out, directory;

        auto put16 = [] (juce::OutputStream& s, int v)  { s.writeShort ((short) v); };
        auto put32 = [] (juce::OutputStream& s, juce::uint32 v)  { s.writeInt ((int) v); };

        for (const auto& item : items)
        {
            const auto offset = (juce::uint32) out.getPosition();
            const auto crc = crc32 (item.data);
            const auto size = (juce::uint32) item.data.size();
            const auto stored = item.deflated ? deflate (item.data) : item.data;
            const auto storedSize = (juce::uint32) stored.size();
            const int method = item.deflated ? 8 : 0;

            put32 (out, 0x04034b50);
            put16 (out, 20); put16 (out, item.flags); put16 (out, method); put16 (out, 0); put16 (out, 0x21);
            put32 (out, crc); put32 (out, storedSize); put32 (out, size);
            put16 (out, (int) item.name.size()); put16 (out, 0);
            out.write (item.name.data(), item.name.size());
            out.write (stored.data(), stored.size());

            put32 (directory, 0x02014b50);
            put16 (directory, 20); put16 (directory, 20); put16 (directory, item.flags); put16 (directory, method);
            put16 (directory, 0); put16 (directory, 0x21);
            put32 (directory, crc); put32 (directory, storedSize); put32 (directory, size);
            put16 (directory, (int) item.name.size()); put16 (directory, 0); put16 (directory, 0);
            put16 (directory, 0); put16 (directory, 0);
            put32 (directory, item.name.back() == '/' ? 0x10u : 0u);
            put32 (directory, offset);
            directory.write (item.name.data(), item.name.size());
        }

        const auto directoryOffset = (juce::uint32) out.getPosition();
        out.write (directory.getData(), directory.getDataSize());

        put32 (out, 0x06054b50);
        put16 (out, 0); put16 (out, 0);
        put16 (out, (int) items.size()); put16 (out, (int) items.size());
        put32 (out, (juce::uint32) directory.getDataSize()); put32 (out, directoryOffset);
        put16 (out, 0);

        return out.getMemoryBlock();
    }
};

struct TempFolder
{
    TempFolder()   { folder.createDirectory(); }
    ~TempFolder()  { folder.deleteRecursively(); }

    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getNonexistentChildFile ("carve-voicebank-archive-test", "", false);
};

// A bank as Japanese Windows zips one: its folder あ, a pitch folder in it,
// and every name in Shift_JIS without the flag. The oto.ini is Shift_JIS too.
ZipBuilder windowsBank()
{
    ZipBuilder zip;
    zip.add (sjisA + "/")
       .add (sjisA + "/oto.ini", "")
       .add (sjisA + "/C4/")
       .add (sjisA + "/C4/oto.ini", sjisKa + ".wav=" + sjisKa + "C4,0,10,-100,5,2\r\n")
       .add (sjisA + "/C4/" + sjisKa + ".wav", "RIFF....not really a wav")
       .add (sjisA + "/prefix.map", "C4\t\tC4\r\n");
    return zip;
}

std::vector<archive::Entry> entriesOf (const ZipBuilder& zip)
{
    return archive::readEntries (zip.build());
}

} // namespace

TEST_CASE ("a zip's names are read as the UTF-8 or Shift_JIS they are, whatever the UTF-8 flag says", "[voicebank-archive]")
{
    const auto entries = entriesOf (ZipBuilder()
                                        .add (sjisKa + ".wav", "x")
                                        .add (std::string (ka.toRawUTF8()) + ".wav", "x", utf8Flag)
                                        .add (std::string (a.toRawUTF8()) + ".wav", "x")   // UTF-8, flag forgotten
                                        .add ("plain/oto.ini", "x")
                                        .add (sjisKa + ".wav", "x", utf8Flag));            // flagged, and not UTF-8

    REQUIRE (entries.size() == 5);
    CHECK (entries[0].path == ka + ".wav");
    CHECK (entries[1].path == ka + ".wav");
    CHECK (entries[2].path == a + ".wav");
    CHECK (entries[3].path == "plain/oto.ini");
    CHECK (entries[3].index == 3);
    CHECK (entries[4].path == ka + ".wav");
    CHECK (entries[0].size == 1);
}

TEST_CASE ("a folder entry is one, and a Windows backslash separates folders", "[voicebank-archive]")
{
    const auto entries = entriesOf (ZipBuilder().add ("bank/").add ("bank\\C4\\oto.ini", "x"));

    REQUIRE (entries.size() == 2);
    CHECK (entries[0].isDirectory);
    CHECK (! entries[1].isDirectory);
    CHECK (entries[1].path == "bank/C4/oto.ini");
}

#if JUCE_MAC || JUCE_IOS
TEST_CASE ("a name a Mac zipped decomposed is composed, as oto.ini spells it", "[voicebank-archive]")
{
    // か followed by the combining voiced mark U+3099.
    const auto decomposed = std::string (ka.toRawUTF8()) + "\xe3\x82\x99" + ".wav";
    const auto entries = entriesOf (ZipBuilder().add (decomposed, "x", utf8Flag));

    REQUIRE (entries.size() == 1);
    CHECK (entries[0].path == ga + ".wav");
}
#endif

TEST_CASE ("what is not a zip has no entries", "[voicebank-archive]")
{
    CHECK (archive::readEntries (juce::MemoryBlock()).empty());
    CHECK (archive::readEntries (juce::MemoryBlock ("not a zip at all", 16)).empty());

    // A directory said to start past the end of the file.
    auto zip = ZipBuilder().add ("oto.ini", "x").build();
    auto* bytes = static_cast<juce::uint8*> (zip.getData());
    bytes[zip.getSize() - 6] = 0xfe;
    CHECK (archive::readEntries (zip).empty());
}

TEST_CASE ("a path that would leave the folder it is unpacked into is refused", "[voicebank-archive]")
{
    CHECK (archive::safeRelativePath ("bank/C4/oto.ini") == "bank/C4/oto.ini");
    CHECK (archive::safeRelativePath ("bank//C4/") == "bank/C4");
    CHECK (archive::safeRelativePath ("bank\\C4\\a.wav") == "bank/C4/a.wav");
    CHECK (archive::safeRelativePath ("../evil.wav").isEmpty());
    CHECK (archive::safeRelativePath ("bank/../../evil.wav").isEmpty());
    CHECK (archive::safeRelativePath ("/etc/passwd").isEmpty());
    CHECK (archive::safeRelativePath ("C:/Windows/evil.wav").isEmpty());
    CHECK (archive::safeRelativePath ("./oto.ini").isEmpty());
    CHECK (archive::safeRelativePath ("~/evil.wav").isEmpty());      // found by fuzz/targets/ZipFuzz.cpp
    CHECK (archive::safeRelativePath ("~root/evil.wav").isEmpty());
    CHECK (archive::safeRelativePath ("bank/a:b.wav").isEmpty());
    CHECK (archive::safeRelativePath ("bank/a~b.wav") == "bank/a~b.wav");
    CHECK (archive::safeRelativePath ("").isEmpty());
}

TEST_CASE ("the bank is the deepest folder holding every oto.ini", "[voicebank-archive]")
{
    bool found = false;

    // One folder at the top, oto.ini in it and in its pitch folders.
    CHECK (archive::findBankRoot (entriesOf (windowsBank()), found) == a + "/");
    CHECK (found);

    // No oto.ini of its own, only the pitch folders'.
    CHECK (archive::findBankRoot (entriesOf (ZipBuilder().add ("bank/C4/oto.ini", "x").add ("bank/G3/oto.ini", "x")),
                                  found) == "bank/");

    // Zipped from inside the bank's folder.
    CHECK (archive::findBankRoot (entriesOf (ZipBuilder().add ("oto.ini", "x").add ("C4/oto.ini", "x")), found).isEmpty());
    CHECK (found);

    // A Mac's metadata copy of the oto.ini is not another bank.
    CHECK (archive::findBankRoot (entriesOf (ZipBuilder().add ("bank/oto.ini", "x").add ("__MACOSX/bank/._oto.ini", "x")),
                                  found) == "bank/");

    // No oto.ini at all.
    CHECK (archive::findBankRoot (entriesOf (ZipBuilder().add ("song.ust", "x")), found).isEmpty());
    CHECK (! found);
}

TEST_CASE ("a bank zipped on Japanese Windows unpacks under its own names and sings", "[voicebank-archive]")
{
    TempFolder temp;
    const auto zipFile = temp.folder.getChildFile ("bank.zip");
    const auto zipBytes = windowsBank().add ("__MACOSX/._junk", "x").build();
    REQUIRE (zipFile.replaceWithData (zipBytes.getData(), zipBytes.getSize()));

    const auto installed = temp.folder.getChildFile ("Voicebanks");
    std::vector<double> reported;
    const auto result = archive::install (zipFile, installed, [&] (double f) { reported.push_back (f); return true; });

    REQUIRE (result.problem == archive::InstallResult::Problem::none);
    CHECK (result.folder == installed.getChildFile (a));
    CHECK (result.folder.getChildFile ("C4").getChildFile (ka + ".wav").existsAsFile());
    CHECK (! installed.getChildFile ("__MACOSX").exists());
    REQUIRE (! reported.empty());
    CHECK (reported.back() == 1.0);

    // Nothing but the bank and the staging folder's absence.
    CHECK (installed.findChildFiles (juce::File::findDirectories, false).size() == 1);

    juce::String error;
    const auto bank = carve::voice::Voicebank::load (result.folder, error);
    REQUIRE (bank != nullptr);

    const auto* entry = bank->resolve (ka, {}, 60);
    REQUIRE (entry != nullptr);
    CHECK (entry->file.existsAsFile());

    SECTION ("the same zip again is the folder already there")
    {
        const auto again = archive::install (zipFile, installed);
        CHECK (again.folder == result.folder);
        CHECK (installed.findChildFiles (juce::File::findDirectories, false).size() == 1);
    }

    SECTION ("another bank under the same name goes beside it")
    {
        const auto otherFile = temp.folder.getChildFile ("other.zip");
        const auto other = windowsBank().add (sjisA + "/C4/extra.wav", "x").build();
        REQUIRE (otherFile.replaceWithData (other.getData(), other.getSize()));

        const auto second = archive::install (otherFile, installed);
        REQUIRE (second.problem == archive::InstallResult::Problem::none);
        CHECK (second.folder == installed.getChildFile (a + " 2"));
    }
}

TEST_CASE ("a deflated entry unpacks to what was packed", "[voicebank-archive]")
{
    TempFolder temp;
    const auto zipFile = temp.folder.getChildFile ("deflated.zip");
    std::string recording;

    for (int i = 0; i < 5000; ++i)
        recording += (char) ('a' + i % 7);

    const auto zipBytes = ZipBuilder().addDeflated ("bank/oto.ini", "a.wav=a,0,0,0,0,0")
                                      .addDeflated ("bank/a.wav", recording)
                                      .build();
    REQUIRE (zipFile.replaceWithData (zipBytes.getData(), zipBytes.getSize()));
    REQUIRE ((juce::int64) zipBytes.getSize() < (juce::int64) recording.size());   // it really is packed

    const auto result = archive::install (zipFile, temp.folder.getChildFile ("Voicebanks"));

    REQUIRE (result.problem == archive::InstallResult::Problem::none);
    juce::MemoryBlock unpacked;
    REQUIRE (result.folder.getChildFile ("a.wav").loadFileAsData (unpacked));
    CHECK (unpacked.toString().toStdString() == recording);
}

TEST_CASE ("a zip entry that would land outside the bank's folder is not unpacked", "[voicebank-archive]")
{
    TempFolder temp;
    const auto zipFile = temp.folder.getChildFile ("evil.zip");
    const auto zipBytes = ZipBuilder().add ("oto.ini", "a.wav=a,0,0,0,0,0").add ("../escaped.wav", "x").build();
    REQUIRE (zipFile.replaceWithData (zipBytes.getData(), zipBytes.getSize()));

    const auto result = archive::install (zipFile, temp.folder.getChildFile ("Voicebanks"));

    REQUIRE (result.problem == archive::InstallResult::Problem::none);
    CHECK (result.folder.getFileName() == "evil");   // the bank is the zip's top, so named after the zip
    CHECK (result.folder.getChildFile ("oto.ini").existsAsFile());
    CHECK (! temp.folder.getChildFile ("escaped.wav").exists());
    CHECK (! temp.folder.getChildFile ("Voicebanks").getChildFile ("escaped.wav").exists());
}

TEST_CASE ("a zip with no voicebank in it, or no zip at all, is said so and leaves nothing", "[voicebank-archive]")
{
    using Problem = archive::InstallResult::Problem;
    TempFolder temp;
    const auto installed = temp.folder.getChildFile ("Voicebanks");

    const auto songs = temp.folder.getChildFile ("songs.zip");
    const auto zipBytes = ZipBuilder().add ("song.ust", "x").build();
    REQUIRE (songs.replaceWithData (zipBytes.getData(), zipBytes.getSize()));
    CHECK (archive::install (songs, installed).problem == Problem::noOtoIni);

    const auto text = temp.folder.getChildFile ("text.zip");
    REQUIRE (text.replaceWithText ("hello"));
    CHECK (archive::install (text, installed).problem == Problem::notAZip);

    CHECK (archive::install (temp.folder.getChildFile ("missing.zip"), installed).problem == Problem::notAZip);
    CHECK ((! installed.exists() || installed.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0));
}

TEST_CASE ("a cancelled install leaves nothing behind", "[voicebank-archive]")
{
    TempFolder temp;
    const auto zipFile = temp.folder.getChildFile ("bank.zip");
    const auto zipBytes = windowsBank().build();
    REQUIRE (zipFile.replaceWithData (zipBytes.getData(), zipBytes.getSize()));

    const auto installed = temp.folder.getChildFile ("Voicebanks");
    int calls = 0;
    const auto result = archive::install (zipFile, installed, [&] (double) { return ++calls < 2; });

    CHECK (result.problem == archive::InstallResult::Problem::cancelled);
    CHECK (installed.getNumberOfChildFiles (juce::File::findFilesAndDirectories | juce::File::ignoreHiddenFiles) == 0);
    CHECK (installed.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0);
}

// A UTAU voicebank's text files, as Voicebank::load reads a singer's folder:
// oto.ini (at the top and in a subfolder, merged), prefix.map, character.txt
// and character.yaml, in Shift_JIS or UTF-8. Then what the singer does with
// the bank once it is loaded: resolve lyrics to recordings (as written,
// following on, in romaji, a CVVC's VC, an ARPAsing bank's diphones) and lay
// notes out on them (voice::utau::layoutNote, which the UTAU singer and the
// piano roll's phoneme band both use).
//
// The bank is files in a folder, and load reads a folder, so the input is
// cut into those files and written to a scratch folder of this process's:
//
//   oto.ini \0\0 sub/oto.ini \0\0 prefix.map \0\0 character.txt \0\0 character.yaml
//
// A part that is missing (fewer separators) is a file that is not there.
// The recordings themselves (the .wav files) are never opened here.

#include <fstream>

#include "FuzzSupport.h"
#include "voice/Arpasing.h"
#include "voice/UtauLayout.h"
#include "voice/Voicebank.h"

using namespace carve;

namespace
{

// One per process (libFuzzer's -jobs run several), gone when it exits.
struct ScratchFolder
{
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("carve-fuzz-voicebank-" + juce::String (juce::Time::currentTimeMillis())
                                           + "-" + juce::String (juce::Random::getSystemRandom().nextInt()));

    ScratchFolder()   { folder.getChildFile ("sub").createDirectory(); }
    ~ScratchFolder()  { folder.deleteRecursively(); }
};

const juce::File& scratchFolder()
{
    static const ScratchFolder scratch;
    return scratch.folder;
}

std::vector<juce::MemoryBlock> splitParts (const std::uint8_t* data, size_t size)
{
    std::vector<juce::MemoryBlock> parts (1);

    for (size_t i = 0; i < size; ++i)
    {
        if (i + 1 < size && data[i] == 0 && data[i + 1] == 0 && parts.size() < 5)
        {
            parts.emplace_back();
            ++i;
            continue;
        }

        parts.back().append (data + i, 1);
    }

    return parts;
}

// Written in place with a plain stream: File::replaceWithData writes a
// temporary and moves it over, safely and fifty times slower, which made the
// disk this target's speed limit.
void writeOrRemove (const juce::File& file, const std::vector<juce::MemoryBlock>& parts, size_t index)
{
    if (index < parts.size())
    {
        std::ofstream out (file.getFullPathName().toStdString(), std::ios::binary | std::ios::trunc);
        out.write (static_cast<const char*> (parts[index].getData()), (std::streamsize) parts[index].getSize());
    }
    else
    {
        file.deleteFile();
    }
}

// The lyrics to ask the bank for: the usual ones, and the aliases it says
// it has (the first field after each '=' of its oto.ini, which is what a
// user would type to reach one).
juce::StringArray lyricsToTry (const juce::String& otoText)
{
    juce::StringArray lyrics { "", "a", "ka", "kya", "nn", "-", "R",
                               juce::String (juce::CharPointer_UTF8 ("\xe3\x81\x82")),         // あ
                               juce::String (juce::CharPointer_UTF8 ("\xe3\x81\x8b")),         // か
                               juce::String (juce::CharPointer_UTF8 ("- \xe3\x81\x8b")),       // - か
                               juce::String (juce::CharPointer_UTF8 ("a \xe3\x81\x8b")),       // a か
                               "hh ah", "- hh", "hello", "+~",
                               juce::String (juce::CharPointer_UTF8 ("\xea\xb0\x95")),         // 강
                               juce::String (juce::CharPointer_UTF8 ("\xec\x9d\x98\xea\xb0\x80")) };   // 의가

    for (const auto& line : juce::StringArray::fromLines (otoText))
    {
        if (lyrics.size() > 40)
            break;

        if (const auto alias = line.fromFirstOccurrenceOf ("=", false, false).upToFirstOccurrenceOf (",", false, false);
            alias.isNotEmpty())
            lyrics.addIfNotAlreadyThere (alias);
    }

    return lyrics;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    if (size > 128 * 1024)
        return 0;

    const auto parts = splitParts (data, size);
    const auto& folder = scratchFolder();

    writeOrRemove (folder.getChildFile ("oto.ini"), parts, 0);
    writeOrRemove (folder.getChildFile ("sub").getChildFile ("oto.ini"), parts, 1);
    writeOrRemove (folder.getChildFile ("prefix.map"), parts, 2);
    writeOrRemove (folder.getChildFile ("character.txt"), parts, 3);
    writeOrRemove (folder.getChildFile ("character.yaml"), parts, 4);

    // The text decoder on its own, on every part, since it is what decides
    // what every later step sees.
    for (const auto& part : parts)
        (void) voice::decodeVoicebankText (part);

    (void) voice::Voicebank::readName (folder);

    juce::String error;
    const auto bank = voice::Voicebank::load (folder, error);

    if (bank == nullptr)
    {
        CARVE_FUZZ_CHECK (error.isNotEmpty());
        return 0;
    }

    CARVE_FUZZ_CHECK (bank->getNumAliases() > 0);
    (void) bank->getPreviewEntry();

    const auto lyrics = lyricsToTry (voice::decodeVoicebankText (parts[0]));

    for (int i = 0; i < lyrics.size(); ++i)
    {
        const auto& lyric = lyrics[i];
        const auto& previous = lyrics[(i + 7) % lyrics.size()];
        const auto& next = lyrics[(i + 3) % lyrics.size()];

        for (auto pitch : { 0, 48, 60, 72, 127 })
        {
            (void) bank->find (lyric);
            (void) bank->resolve (lyric, previous, pitch);
            (void) bank->resolve (lyric, {}, pitch);
            (void) bank->resolveVC (lyric, next, pitch);
            (void) bank->resolveDiphone (previous, lyric, pitch);
        }

        voice::utau::NoteInput note;
        note.lyric = lyric;
        note.pitch = 60 + i % 12;
        note.lengthMs = 50.0 + 37.0 * (i % 11);
        note.timing = { (i * 37) % 201 - 100, (i * 13) % 101 - 50, (i * 7) % 61 - 30 };
        note.hasPrevious = (i % 2) == 0;
        note.previousLyric = previous;
        note.previousLengthMs = 120.0;
        note.hasNext = (i % 3) != 0;
        note.nextLyric = next;
        note.nextPitch = 62;
        note.nextStartMs = note.lengthMs;

        if (bank->singsPhones())
        {
            const auto placed = voice::utau::phonesFor (*bank, { { previous, 0.0, 200.0, false },
                                                              { lyric, 200.0, note.lengthMs, true },
                                                              { next, 200.0 + note.lengthMs, 300.0, true } });

            if (placed.size() > 1)
                note.phones = placed[1];
        }

        const auto layout = voice::utau::layoutNote (*bank, note);

        for (const auto* part : { layout.main ? &*layout.main : nullptr, layout.vc ? &*layout.vc : nullptr })
            if (part != nullptr)
            {
                (void) part->startMs();
                (void) part->consonantEndMs();
                (void) voice::utau::askedEdges (part->entry, part->anchorMs, note.timing);
            }

        for (const auto& part : layout.more)
            (void) part.consonantEndMs();
    }

    return 0;
}

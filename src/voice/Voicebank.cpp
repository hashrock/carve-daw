#include "Voicebank.h"

#include <map>
#include <mutex>
#include <optional>
#include <string>

#include <carve_singing.h>

#if JUCE_WINDOWS
 #include <windows.h>
#else
 #include <iconv.h>
#endif

namespace carve::voice
{

//==============================================================================
// Text

namespace
{
    juce::String decodeShiftJis (const char* data, size_t size)
    {
       #if JUCE_WINDOWS
        const auto wide = MultiByteToWideChar (932, 0, data, (int) size, nullptr, 0);

        if (wide <= 0)
            return {};

        std::vector<wchar_t> buffer ((size_t) wide);
        MultiByteToWideChar (932, 0, data, (int) size, buffer.data(), wide);
        return juce::String (buffer.data(), (size_t) wide);
       #else
        // CP932 is Microsoft's Shift_JIS, which is what Windows UTAU wrote:
        // plain SHIFT_JIS lacks its extensions (the circled numbers, ～ and a
        // few more a voicebank author might use). Both libiconv and glibc
        // know it by this name.
        auto cd = iconv_open ("UTF-8", "CP932");

        if (cd == (iconv_t) -1)
            cd = iconv_open ("UTF-8", "SHIFT_JIS");

        if (cd == (iconv_t) -1)
            return {};

        std::string out;
        out.resize (size * 3 + 16);

        auto* in = const_cast<char*> (data);
        auto inLeft = size;
        auto* outPtr = out.data();
        auto outLeft = out.size();

        while (inLeft > 0)
        {
            if (iconv (cd, &in, &inLeft, &outPtr, &outLeft) == (size_t) -1)
            {
                // A byte that is not Shift_JIS: skip it and carry on, so one
                // bad line costs that line rather than the whole file.
                if (errno == EILSEQ || errno == EINVAL)
                {
                    ++in;
                    --inLeft;
                    continue;
                }

                break;
            }
        }

        iconv_close (cd);
        out.resize (out.size() - outLeft);
        return juce::String (juce::CharPointer_UTF8 (out.c_str()));
       #endif
    }
}

juce::String decodeVoicebankText (const juce::MemoryBlock& bytes)
{
    auto* data = static_cast<const char*> (bytes.getData());
    auto size = bytes.getSize();

    if (size >= 3 && (juce::uint8) data[0] == 0xef && (juce::uint8) data[1] == 0xbb && (juce::uint8) data[2] == 0xbf)
    {
        data += 3;
        size -= 3;
    }

    if (juce::CharPointer_UTF8::isValidString (data, (int) size))
        return juce::String::fromUTF8 (data, (int) size);

    return decodeShiftJis (data, size);
}

juce::String readVoicebankText (const juce::File& file)
{
    juce::MemoryBlock bytes;

    if (! file.loadFileAsData (bytes))
        return {};

    return decodeVoicebankText (bytes);
}

//==============================================================================
// Text to and from carve-core

namespace
{
    // As long as the string itself stands.
    CarveText text (const juce::String& s)  { return { s.toRawUTF8(), s.getNumBytesAsUTF8() }; }

    juce::String string (CarveText t)  { return juce::String::fromUTF8 (t.text, (int) t.len); }

    // What `write` leaves in a buffer of `capacity` bytes.
    template <typename Write>
    juce::String written (size_t capacity, Write&& write)
    {
        std::vector<char> buffer (capacity, 0);
        write (buffer.data(), buffer.size());
        return juce::String::fromUTF8 (buffer.data());
    }
}

juce::String vowelOf (const juce::String& lyric)
{
    const auto vowel = carve_kana_vowel_of (text (lyric));
    return vowel != 0 ? juce::String::charToString ((juce::juce_wchar) vowel) : juce::String();
}

juce::StringArray consonantsOf (const juce::String& lyric)
{
    return juce::StringArray::fromTokens (written (32, [&] (char* out, size_t size) { carve_kana_consonants_of (text (lyric), out, size); }),
                                          " ", {});
}

juce::String romajiToKana (const juce::String& romaji)
{
    return written (romaji.getNumBytesAsUTF8() * 3 + 1,
                    [&] (char* out, size_t size) { carve_kana_from_romaji (text (romaji), out, size); });
}

int midiNoteFromName (const juce::String& name)  { return carve_midi_note_from_name (text (name)); }

//==============================================================================
// The voicebank

juce::String Voicebank::readName (const juce::File& folder)
{
    const auto character = readVoicebankText (folder.getChildFile ("character.txt"));
    const auto name = written (character.getNumBytesAsUTF8() + 1,
                               [&] (char* out, size_t size) { carve_voicebank_name (text (character), out, size); });
    return name.isNotEmpty() ? name : folder.getFileName();
}

// A step "x y" sings y on to its cutoff; in the same recording, the step out
// of y ("y d") starts where y gives way to the next sound. A cutoff set past
// that (Milk English's "y uw" runs 240 ms on into "uw d"'s d) would have a
// note sing the next sound too, so the step is stopped where the one out of
// it starts to cross into it: that one's start and overlap.
void Voicebank::limitDiphonesToTheirSounds()
{
    // An alias's two sounds, without the register's prefix and suffix or a
    // take's number ("uw l5A3" -> uw, l).
    juce::StringArray affixes;

    for (int note = 0; note < 128; ++note)
    {
        CarveText prefix {}, suffix {};
        carve_voicebank_register (core.get(), note, &prefix, &suffix);

        for (const auto& affix : { string (prefix), string (suffix) })
            if (affix.isNotEmpty())
                affixes.addIfNotAlreadyThere (affix);
    }

    auto soundsOf = [&affixes] (juce::String alias) -> std::pair<juce::String, juce::String>
    {
        for (const auto& affix : affixes)
        {
            if (alias.endsWith (affix))
                alias = alias.dropLastCharacters (affix.length());

            if (alias.startsWith (affix))
                alias = alias.substring (affix.length());
        }

        const auto tokens = juce::StringArray::fromTokens (alias, " ", {});

        if (tokens.size() != 2)
            return {};

        auto bare = [] (const juce::String& s) { return s.trimCharactersAtEnd ("0123456789"); };
        return { bare (tokens[0]), bare (tokens[1]) };
    };

    std::map<juce::String, std::vector<OtoEntry*>> byFile;

    for (auto& entry : entries)
        byFile[entry.file.getFullPathName()].push_back (&entry);

    for (auto& [file, inFile] : byFile)
    {
        for (auto* entry : inFile)
        {
            const auto [from, to] = soundsOf (entry->alias);

            if (to.isEmpty() || to == "-")
                continue;

            const auto anchor = entry->offsetMs + entry->preutterMs;
            std::optional<double> limit;

            for (const auto* other : inFile)
            {
                const auto [otherFrom, otherTo] = soundsOf (other->alias);

                if (otherFrom != to || otherTo.isEmpty() || otherTo == to || other->offsetMs + other->preutterMs <= anchor)
                    continue;

                const auto stop = other->offsetMs + juce::jmax (0.0, other->overlapMs);

                if (! limit || stop < *limit)
                    limit = stop;
            }

            // Only where it leaves the sound something to sing.
            if (limit && *limit > entry->offsetMs + entry->consonantMs + 30.0)
                entry->endLimitMs = *limit;
        }
    }
}

// The folder's own oto.ini first, then its subfolders' in name order, and
// theirs: a singer's folder holds banks, and a bank's folder can hold pitch
// subfolders.
juce::Array<juce::File> Voicebank::otoFilesIn (const juce::File& folder)
{
    juce::Array<juce::File> otoFiles;

    if (auto own = folder.getChildFile ("oto.ini"); own.existsAsFile())
        otoFiles.add (own);

    auto subfolders = folder.findChildFiles (juce::File::findDirectories, false);
    subfolders.sort();

    for (const auto& sub : subfolders)
    {
        if (auto oto = sub.getChildFile ("oto.ini"); oto.existsAsFile())
            otoFiles.add (oto);

        auto inner = sub.findChildFiles (juce::File::findDirectories, false);
        inner.sort();

        for (const auto& deeper : inner)
            if (auto oto = deeper.getChildFile ("oto.ini"); oto.existsAsFile())
                otoFiles.add (oto);
    }

    return otoFiles;
}

// Every file that decides which recording sings what, and when it was last
// changed.
juce::String Voicebank::signatureOf (const juce::File& folder, const juce::Array<juce::File>& otoFiles)
{
    juce::String signature;

    auto add = [&signature] (const juce::File& file)
    {
        signature << file.getFullPathName() << ":" << file.getLastModificationTime().toMilliseconds() << ";";
    };

    for (const auto& oto : otoFiles)
        add (oto);

    // Without one, its time is 0: adding or removing it is a change too.
    add (folder.getChildFile ("prefix.map"));
    add (folder.getChildFile ("character.yaml"));
    return signature;
}

std::shared_ptr<const Voicebank> Voicebank::load (const juce::File& folderToLoad, juce::String& error)
{
    if (! folderToLoad.isDirectory())
    {
        error = "Voicebank folder not found: " + folderToLoad.getFullPathName();
        return {};
    }

    auto bank = std::make_shared<Voicebank>();
    bank->folder = folderToLoad;
    bank->name = readName (folderToLoad);

    // Before the reading: a file changed during it is read again next time.
    const auto otoFiles = otoFilesIn (folderToLoad);
    bank->signature = signatureOf (folderToLoad, otoFiles);

    juce::StringArray otos;

    for (const auto& oto : otoFiles)
        otos.add (readVoicebankText (oto));

    std::vector<CarveText> otoTexts;

    for (const auto& oto : otos)
        otoTexts.push_back (text (oto));

    // Text OpenUtau writes: UTF-8, whatever the encoding it names for the
    // bank's other files.
    juce::String characterYaml;

    if (const auto yaml = folderToLoad.getChildFile ("character.yaml"); yaml.existsAsFile())
        characterYaml = yaml.loadFileAsString();

    const auto prefixMap = readVoicebankText (folderToLoad.getChildFile ("prefix.map"));
    bank->core.reset (carve_voicebank_new (otoTexts.data(), (int) otoTexts.size(), text (prefixMap), text (characterYaml)));
    bank->entries.resize ((size_t) carve_voicebank_size (bank->core.get()));

    if (bank->entries.empty())
    {
        error = "No oto.ini with any entries in " + folderToLoad.getFileName();
        return {};
    }

    for (size_t i = 0; i < bank->entries.size(); ++i)
    {
        CarveOtoEntry read {};
        carve_voicebank_entry (bank->core.get(), (int) i, &read);

        auto& entry = bank->entries[i];
        entry.alias = string (read.alias);
        entry.file = otoFiles[read.oto].getSiblingFile (string (read.wav));
        entry.offsetMs = read.times.offset_ms;
        entry.consonantMs = read.times.consonant_ms;
        entry.cutoffMs = read.times.cutoff_ms;
        entry.preutterMs = read.times.preutter_ms;
        entry.overlapMs = read.times.overlap_ms;
    }

    const auto kind = carve_voicebank_kind (bank->core.get());
    bank->arpasing = kind == 1;
    bank->korean = kind == 2;

    if (bank->arpasing)
        bank->limitDiphonesToTheirSounds();

    error = {};
    return bank;
}

std::shared_ptr<const Voicebank> Voicebank::loadShared (const juce::File& folderToLoad, juce::String& error)
{
    static std::mutex mutex;
    static std::map<juce::String, std::weak_ptr<const Voicebank>> cache;

    const std::lock_guard<std::mutex> lock (mutex);
    const auto key = folderToLoad.getFullPathName();

    // Asked on every resync, for every singer -- which is every pointer move
    // of a note drag. Parsing the bank each time cost a third of a second on
    // an iPad, so the files' paths and times are compared first, and an
    // unchanged bank is handed back as it is.
    if (auto it = cache.find (key); it != cache.end())
        if (auto existing = it->second.lock(); existing != nullptr
             && folderToLoad.isDirectory() && existing->signature == signatureOf (folderToLoad, otoFilesIn (folderToLoad)))
        {
            error = {};
            return existing;
        }

    auto loaded = load (folderToLoad, error);

    if (loaded == nullptr)
        return {};

    // Handed out shared when it matches, so every generator singing from this
    // bank holds the same one.

    if (auto it = cache.find (key); it != cache.end())
        if (auto existing = it->second.lock(); existing != nullptr && existing->signature == loaded->signature)
            return existing;

    cache[key] = loaded;
    return loaded;
}

void Voicebank::FreeCore::operator() (CarveVoicebank* bank) const  { carve_voicebank_free (bank); }

const OtoEntry* Voicebank::entryAt (int number) const
{
    return number >= 0 ? &entries[(size_t) number] : nullptr;
}

const OtoEntry* Voicebank::find (const juce::String& alias) const
{
    return entryAt (carve_voicebank_find (core.get(), text (alias)));
}

const OtoEntry* Voicebank::lookupAt (const juce::String& alias, int midiNote) const
{
    return entryAt (carve_voicebank_lookup (core.get(), text (alias), midiNote));
}

const OtoEntry* Voicebank::resolve (const juce::String& lyric, const juce::String& previousLyric, int midiNote) const
{
    return entryAt (carve_voicebank_resolve (core.get(), text (lyric), text (previousLyric), midiNote));
}

const OtoEntry* Voicebank::resolveVC (const juce::String& lyric, const juce::String& nextLyric, int midiNote) const
{
    return entryAt (carve_voicebank_resolve_vc (core.get(), text (lyric), text (nextLyric), midiNote));
}

const OtoEntry* Voicebank::getPreviewEntry() const  { return entryAt (carve_voicebank_preview (core.get())); }

const OtoEntry* Voicebank::resolveDiphone (const juce::String& previous, const juce::String& symbol, int midiNote) const
{
    // OpenUtau's ARPAsing stand-ins, for vowels a bank may not have
    // recorded every step into or out of.
    auto closeTo = [] (const juce::String& s) -> juce::StringArray
    {
        static const std::map<juce::String, juce::StringArray> close {
            { "aa", { "ah", "ae" } }, { "ae", { "ah", "aa" } }, { "ah", { "aa", "ae" } }, { "ax", { "ah", "aa" } },
            { "ao", { "ow", "aa" } }, { "ow", { "ao" } }, { "eh", { "ae", "ey" } }, { "ih", { "iy" } }, { "iy", { "ih" } },
            { "ix", { "ih", "iy" } }, { "uh", { "uw" } }, { "uw", { "uh" } }, { "ux", { "uw" } },
            { "er", { "ah" } }, { "axr", { "er", "ah" } }, { "dx", { "d", "t" } }
        };

        const auto it = close.find (s);
        return it != close.end() ? it->second : juce::StringArray();
    };

    juce::StringArray befores { previous }, afters { symbol };
    befores.addArray (closeTo (previous));
    afters.addArray (closeTo (symbol));

    for (const auto& to : afters)
        for (const auto& from : befores)
            if (auto* entry = lookupAt (from + " " + to, midiNote))
                return entry;

    if (symbol == "-")
        return nullptr;

    for (const auto& to : afters)
        for (const auto& alias : { "- " + to, to })
            if (auto* entry = lookupAt (alias, midiNote))
                return entry;

    return nullptr;
}

} // namespace carve::voice

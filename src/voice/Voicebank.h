#pragma once

#include <memory>
#include <vector>

#include <juce_core/juce_core.h>

struct CarveVoicebank;

namespace carve::voice
{

// The text files a UTAU voicebank is described by -- oto.ini, character.txt,
// prefix.map -- are Shift_JIS from Windows UTAU, or UTF-8 from OpenUtau and
// newer tools: text::decode (base/JapaneseText.h) tells them apart.
juce::String decodeVoicebankText (const juce::MemoryBlock&);
juce::String readVoicebankText (const juce::File&);

// One line of an oto.ini: which stretch of which recording sings an alias.
// All times are in milliseconds from the start of the file, as UTAU writes
// them.
//
//   offset      where the sound begins
//   consonant   how long the part after offset is that must never be
//               stretched (the consonant, in a CV sample; the vowel-to-
//               consonant transition, in a VCV one)
//   cutoff      where the sound ends: negative, that far after offset;
//               positive, that far before the end of the file; zero, at the
//               end of the file
//   preutter    how far after offset the note itself begins -- everything
//               before it (the consonant) sounds before the note's start
//   overlap     how far after offset this sound has faded in over the end of
//               the one before
struct OtoEntry
{
    juce::String alias;
    juce::File file;
    double offsetMs = 0.0, consonantMs = 0.0, cutoffMs = 0.0, preutterMs = 0.0, overlapMs = 0.0;

    // Where in the file its sound has to stop, in ms from the file's start,
    // if before its cutoff: 0 for nowhere. An ARPAsing bank records a string
    // of sounds to a file, and an entry whose cutoff runs on into the next
    // one ("y uw" on into the d of "uw d") would sing that too.
    double endLimitMs = 0.0;
};

// The vowel a lyric ends on, as connected (VCV) voicebanks name it: "a", "i",
// "u", "e", "o", or "n" for ん. Kana (either script, small kana and ー
// included) and romaji both work. Empty for anything else -- a rest, a breath,
// an alias the table does not know.
juce::String vowelOf (const juce::String& lyric);

// The names a lyric's first consonant goes by in a CVVC bank's VC aliases,
// most likely first: "k" for か, "sh" then "s" for し, "ky" then "k" for
// きゃ, "n" for ん. Empty for a lyric that starts on a vowel.
juce::StringArray consonantsOf (const juce::String& lyric);

// A voicebank: every oto.ini under its folder, merged. A singer's folder
// usually holds several banks -- single-sound (CV), connected (VCV), extras
// -- each in a subfolder with its own oto.ini, and a lyric is sung from
// whichever has the best alias for it (see resolve). carve-core reads the
// files' text and picks the recordings (carve-core/src/singing/voicebank.rs);
// what is here finds the files and decodes them.
class Voicebank
{
public:
    // Reads the folder and the oto.ini files at most two levels below it.
    // Nothing on failure, with the reason in `error`.
    static std::shared_ptr<const Voicebank> load (const juce::File& folder, juce::String& error);

    // The same, but shared: two generators singing from one voicebank parse
    // its files once. A folder whose oto.ini files, prefix.map or
    // character.yaml changed since is read again.
    static std::shared_ptr<const Voicebank> loadShared (const juce::File& folder, juce::String& error);

    // The name from character.txt, or the folder's name.
    static juce::String readName (const juce::File& folder);

    juce::File getFolder() const      { return folder; }
    juce::String getName() const      { return name; }
    int getNumAliases() const         { return (int) entries.size(); }

    const OtoEntry* find (const juce::String& alias) const;

    // Which recording sings `lyric` on `midiNote`, given the lyric of the note
    // it follows on from -- empty when it starts a phrase (nothing directly
    // before it). In order, the first alias the voicebank has:
    //
    //   - the lyric as written, when it is already an alias with a space in
    //     it ("a か", "- か"): whoever typed that meant it
    //   - following on: "<vowel of the previous lyric> <lyric>" -- the
    //     connected sound, which is what makes a VCV bank sing legato
    //   - starting a phrase: "- <lyric>"
    //   - "<lyric>", then "- <lyric>", then "* <lyric>"
    //
    // Each is tried in the voice colour asked for (see getColours), then with
    // the pitch's prefix/suffix of the bank's own voice (the bank's
    // recordings for that register: prefix.map, or for a bank without one
    // character.yaml's subbanks), then without. A lyric in romaji
    // that finds nothing is tried again as the kana it spells. Nothing when
    // none of them is there.
    const OtoEntry* resolve (const juce::String& lyric, const juce::String& previousLyric, int midiNote, int colour = 0) const;

    // The voice colours to choose from (whisper, power: the names in
    // character.yaml's subbanks), the bank's own voice first. That one's name
    // is empty, unless every subbank has a name. Only one: nothing to choose.
    const juce::StringArray& getColours() const   { return colours; }

    // A colour's place in them, as `colour` is below and above: 0, the bank's
    // own voice, for one it does not have -- a song keeps the name through a
    // change of singer.
    int colourNamed (const juce::String& colour) const   { return juce::jmax (0, colours.indexOf (colour)); }

    // A CVVC bank's VC part: the recording that takes `lyric`'s vowel into
    // the consonant `nextLyric` starts with ("a k" before か), sung at the
    // end of a note that runs straight into the next. Nothing when the bank
    // has a connected (VCV) recording of the pair -- that already sings the
    // consonant -- or no VC for it, or the next lyric starts on a vowel.
    const OtoEntry* resolveVC (const juce::String& lyric, const juce::String& nextLyric, int midiNote, int colour = 0) const;

    // An English bank of ARPAsing diphones ("- hh", "hh ah", "ow -"), which
    // sings words through voice::arpasing rather than a recording a lyric:
    // what its character.yaml says (OpenUtau's default_phonemizer), or, for
    // one without, whether it has the diphones.
    bool isArpasing() const   { return arpasing; }

    // A Korean bank of romanised syllables and the steps between them ("geu",
    // "eu g"), which sings Hangul through voice::korean. Known by its
    // aliases: the vowels eo and eu are no other language's here.
    bool isKoreanCvvc() const   { return korean; }

    // Either: the notes are sung from recordings placed over the whole phrase
    // (utau::phonesFor), not one found for each lyric.
    bool singsPhones() const   { return arpasing || korean; }

    // An alias in the note's register (prefix.map or subbanks), or without one.
    const OtoEntry* lookupAt (const juce::String& alias, int midiNote, int colour = 0) const;

    // The recording live notes (a keyboard, the piano roll's previews) are
    // played from: the bank's plain "あ" (a Korean one's "a"), or failing that its first alias.
    const OtoEntry* getPreviewEntry() const;

    // carve-core's side of it, for what else asks it (UtauLayout), and the
    // entry one of its numbers is: nullptr for -1.
    const CarveVoicebank* getCore() const   { return core.get(); }
    const OtoEntry* entryAt (int number) const;

private:
    struct FreeCore  { void operator() (CarveVoicebank*) const; };

    juce::File folder;
    juce::String name;
    std::unique_ptr<CarveVoicebank, FreeCore> core;
    std::vector<OtoEntry> entries;   // by carve-core's numbers
    juce::StringArray colours;
    static juce::Array<juce::File> otoFilesIn (const juce::File& folder);
    static juce::String signatureOf (const juce::File& folder, const juce::Array<juce::File>& otoFiles);

    juce::String signature;   // the described files' paths and times, to tell a changed bank
    bool arpasing = false, korean = false;
};

// Hiragana for a lyric typed in romaji ("ka" -> か, "kya" -> きゃ, "nn" ->
// ん, "kka" -> っか, "-" -> ー), or empty when it is not romaji.
juce::String romajiToKana (const juce::String& romaji);

// For the piano roll's note names and prefix.map: "C4" is MIDI 60, as UTAU
// has it. -1 for anything that is not a note name.
int midiNoteFromName (const juce::String&);

} // namespace carve::voice

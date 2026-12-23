#pragma once

#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "MidiPatternIO.h"
#include "SongModel.h"
#include "UstImport.h"
#include "voice/VoicebankArchive.h"

// A song begun from what a cover starts with: a UST and the backing it is sung
// over. Each part of the UST becomes a UTAU Singer whose one pattern is placed
// from the first bar -- the rest the file starts with is what lines it up with
// the backing, so it is kept -- and the backing lands at 0 seconds on an audio
// track of its own. With no backing at hand that track is made all the same,
// empty, for the user to load one into.
//
// They come in either order. A song that holds nothing but its backing takes
// the UST in (takesParts), and ends up as the one that got them the other way
// round.
//
// The same three steps as a MIDI file's (MidiSongImport.h), and for the same
// reason: read and prepare can run on another thread, commit is the message
// thread's.
namespace carve::model::ustsong
{

// What can be opened: a .ust, a .ustx, or the zip they are handed out in.
inline constexpr const char* fileWildcard = "*.ust;*.ustx;*.zip";

// What can be the backing: what a wave clip plays.
inline constexpr const char* audioWildcard = "*.wav;*.aiff;*.aif;*.flac;*.ogg;*.mp3;*.m4a;*.caf";

inline bool hasExtensionIn (const juce::String& path, const char* wildcard)
{
    const auto extension = path.fromLastOccurrenceOf (".", true, false);

    if (! path.containsChar ('.'))
        return false;

    return juce::StringArray::fromTokens (wildcard, ";", {}).contains ("*" + extension, true);
}

// An audio file that came along: on disk already, or still in a zip.
struct Backing
{
    juce::File file;                                     // the audio, or the zip it is in
    std::optional<voice::archive::Entry> entry;
    juce::String name;                                   // the audio file's own
    juce::int64 size = 0;
};

struct Reading
{
    // The parts, the one with the most notes first, all under one set of
    // tempo changes: that part's. A file at another tempo keeps its notes
    // where they were in seconds.
    std::vector<voice::ust::ImportedUst> parts;
    std::vector<midiio::ImportedSong::Tempo> tempos;
    std::vector<midiio::ImportedSong::Signature> signatures;

    // What came along that could be the backing, the likeliest first.
    std::vector<Backing> backings;

    // The files (or the entries of a zip) that say they are a UST and could
    // not be read as one.
    juce::StringArray unreadable;
};

// On any thread. Audio files among `files` count as what came along.
Reading read (const juce::Array<juce::File>& files);

// The backing as a file on disk: itself, or unpacked into `folder` -- once,
// however often the same zip is opened. Nothing when it could not be.
std::optional<juce::File> unpack (const Backing&, const juce::File& folder);

// The likeliest of what came along that can be played, on disk; the ones
// before it that could not be unpacked or read as audio are named. On any
// thread; gives up between files once `shouldStop` says so.
struct BackingChoice
{
    juce::File file;
    juce::StringArray unreadable;
};

BackingChoice chooseBacking (const Reading&, const juce::File& folder, const std::function<bool()>& shouldStop = {});

// What a part is sung with. No folder for none at hand.
struct Voice
{
    juce::File folder;
    voice::ust::OtoTiming otoTiming;
    bool isSingers = false;            // the voicebank the part names, not one in its place
};

// On any thread: for each part the one of `voicebanks` that is its singer's
// (voice::singers::match), or `otherwise` where there is none, or it cannot
// be read.
std::vector<Voice> chooseVoices (const Reading&, const std::vector<juce::File>& voicebanks, const juce::File& otherwise);

struct Prepared
{
    Song scratch;
    std::vector<Generator> singers;    // in scratch, one for each part
    std::vector<midiio::ImportedSong::Tempo> tempos;
    std::vector<midiio::ImportedSong::Signature> signatures;
};

// On any thread, as long as nothing else holds `scratch`: the singers built,
// each with its voice loaded where it has one (`voices`, a part's each).
Prepared prepare (const Reading&, Song scratch, const std::vector<Voice>& voices);

// Whether a UST belongs in this song rather than in a new one: it holds one
// audio track with at most one file on it, and nothing else.
bool takesParts (const Song&);

struct Result
{
    std::vector<Generator> singers;
    std::optional<Generator> backingTrack;
    bool backingPlaced = false;
    bool backingKept = false;          // the song had one already, so the one given was left out
};

// Whether commit changes what tempo or signature `song` is in.
bool changesTempo (const Prepared&, const Song&);

// On the message thread, into a new song, one that takesParts, or one the
// user asked to have it added to: its tempo and signatures become the UST's
// (notes and pictures keep their beats, audio its seconds), the singers go
// above its backing track (a new one called `backingName` if it has no audio
// track), and `backing`, if that is a file, onto the track unless one of the
// song's audio tracks holds something already.
Result commit (const Prepared&, Song& target, const juce::File& backing, const juce::String& backingName,
               juce::UndoManager*);

// The file on an audio track, from the start of the song. Nothing when it
// cannot be read as audio.
std::optional<AudioClip> placeBacking (Song&, const Generator& track, const juce::File&, juce::UndoManager*);

} // namespace carve::model::ustsong

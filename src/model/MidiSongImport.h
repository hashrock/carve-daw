#pragma once

#include <functional>
#include <vector>

#include "MidiPatternIO.h"
#include "SongModel.h"

// A whole MIDI file brought in as part of a song: one generator per part, on
// a built-in instrument chosen from the part's General MIDI program, playing
// the part from the start of the song.
//
// The instrument is a first guess so the song plays the moment it lands --
// drums on a drum kit, a bass on a bass, a piano on the piano, the rest on
// the synth. Generator::replaceInstrument changes it afterwards and keeps
// the patterns, which is why there is no "no instrument yet" kind of
// generator for an import to make.
//
// Each part is cut into pieces of a few bars and the pieces that play the
// same notes are folded into one pattern (patternsplit), so a song written as
// loops comes in as its loops, placed one after another. Pieces with nothing
// in them are left off the playlist. A bar line a note of the part is held
// across is not cut at -- the note would be struck again there -- so that
// piece runs on to the next.
//
// A big file takes a while, so the work is in three steps, and the long one
// can run on another thread: makeScratchFor (message thread) gives the import
// a song of its own with the song's bars, prepare (any thread) builds the
// generators there, and commit (message thread) moves them into the song.
// addToSong is the three in a row.
namespace carve::model::midiio
{

struct SongImportOptions
{
    // How long each piece is. 0 leaves every part as one pattern.
    int barsPerPiece = 4;

    // Whether the file's tempo and time signatures replace the song's -- its
    // tempo changes and signature changes all go, and where the file states
    // none the song plays at 120bpm in 4/4, as the file means. The caller
    // decides: into an empty song they should, while into one already
    // arranged they would move everything there.
    bool takeTempoAndSignature = true;
};

struct SongImportResult
{
    std::vector<Generator> generators;   // in the file's order
    int numPatterns = 0;                 // across all of them
};

// The built-in instrument a part starts on (a Generator type).
const char* instrumentFor (const ImportedSong::Part&);

// What prepare built: the generators and their clips, in a song nothing else
// sees, and what commit needs to put them in the real one.
struct PreparedImport
{
    Song scratch;
    std::vector<Generator> generators;   // in scratch, in the file's order
    std::vector<ImportedSong::Tempo> tempos;
    std::vector<ImportedSong::Signature> signatures;
    bool takeTempoAndSignature = true;
};

// On the message thread: a song for the import to be built in, holding
// target's tempo and signatures, since the pieces are cut on its bar lines.
Song makeScratchFor (const Song& target);

// On any thread, as long as nothing else holds `scratch`. Where the options
// take the file's tempo and signatures they replace the scratch's first.
// `shouldStop` is asked between parts; once it says yes what comes back is
// unfinished, for throwing away. `onProgress` hears, after each part, how
// many of the file's parts are built, on the thread prepare runs on.
PreparedImport prepare (const ImportedSong&, Song scratch, const SongImportOptions&,
                        const std::function<bool()>& shouldStop = {},
                        const std::function<void (int partsDone, int numParts)>& onProgress = {});

// On the message thread: the prepared generators and clips added to `target`
// (and its tempo map replaced, if the options said so). Quick next to
// prepare: one undoable step per generator and per clip, not per note.
SongImportResult commit (const PreparedImport&, Song& target, juce::UndoManager*);

// The song's tempo, signatures and every change of them replaced by a file's:
// what commit does where the options say so.
void takeTempoAndSignature (const std::vector<ImportedSong::Tempo>&, const std::vector<ImportedSong::Signature>&,
                            Song&, juce::UndoManager*);

// Adds the import to the song. Nothing is removed: the generators are added
// after the ones already there.
SongImportResult addToSong (const ImportedSong&, Song&, const SongImportOptions&, juce::UndoManager*);

} // namespace carve::model::midiio

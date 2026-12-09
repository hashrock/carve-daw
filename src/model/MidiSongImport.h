#pragma once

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
// in them are left off the playlist.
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

// Adds the import to the song. Nothing is removed: the generators are added
// after the ones already there.
SongImportResult addToSong (const ImportedSong&, Song&, const SongImportOptions&, juce::UndoManager*);

} // namespace carve::model::midiio

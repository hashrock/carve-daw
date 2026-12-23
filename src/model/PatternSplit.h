#pragma once

#include <optional>
#include <vector>

#include "SongModel.h"

// Cutting a pattern placement into pieces, and folding patterns that ended up
// holding the same thing back into one.
//
// The pieces are not two placements of the same pattern with an offset into it
// (PlaylistClip::getOffset): they are there to be edited and repeated apart.
// The repeat a cut lands in becomes new patterns instead, one per piece, holding exactly the notes
// and curves that piece played. Everything else about the placement stays as
// it was: repeats no cut lands in keep playing the original pattern, and the
// transpose goes with every piece.
//
// A long imported MIDI track is one pattern placed once; cut every few bars
// and merged, it becomes the handful of loops it was written as. That is why
// both halves live here, below the UI: the playlist's split and the song
// import are the same two calls.
namespace carve::model::patternsplit
{

// Writes the stretch of `source` from `from` to `to` (beats into it) into
// `target`, shifted to start at 0, and sets target's length to the stretch's.
// target is expected to be empty: what it held is not cleared.
//
// A note that crosses `from` comes in as the part of it after the cut, and one
// that crosses `to` is cut there -- so two neighbouring stretches between
// them sound what the whole did, apart from the attack a held note gets again
// at the cut. A note that runs past the source's own end is left as it is when
// `to` is that end, since cutting there would change what it plays. Curves
// carry their value across both cuts with a point at each end.
void copySpan (const Pattern& source, double from, double to, Pattern& target, juce::UndoManager*);

// What a placement that leaves out the first `offset` beats of `source` plays:
// the rest of it, as copySpan writes it, in a pattern of its own that belongs
// to no song. Empty when the offset is past the pattern's end.
Pattern withoutHead (const Pattern& source, double offset);

// The most placements one split makes. Past this it refuses: a long enough
// placement cut every bar would otherwise fill the generator with patterns
// faster than anything could show them -- and a damaged MIDI file can say a
// song is millions of bars long.
inline constexpr int maxPieces = 1024;

struct SplitResult
{
    // The placements that replace the one that was cut, in time order.
    std::vector<PlaylistClip> clips;

    // The patterns made for the pieces, in the order they were added.
    std::vector<Pattern> createdPatterns;

    // Whether the original pattern went with its last placement.
    bool removedSource = false;
};

// Cuts a pattern placement at each of `songBeats`. Cuts on or outside its
// ends are ignored, and so are cuts that would leave a stretch shorter than
// Pattern::minLengthBeats (its pattern would be longer than the stretch, and
// the placement would grow); with none left, or more than maxPieces placements to make,
// nothing is touched and the result is empty. Counted as placements rather
// than cuts: a cut inside a repeat of a repeating placement makes up to four
// (spec/midiimport.qnt, splitPieces). A cut exactly where a repeat of the pattern starts needs no new
// pattern, so it makes none.
//
// When the placement was the original pattern's last one, and the generator
// has another pattern to keep, the original goes too: what the user cut was
// the pattern, and the pieces are what is left of it.
std::optional<SplitResult> splitClip (const Song&, const PlaylistClip&, std::vector<double> songBeats,
                                      juce::UndoManager*);

// Whether splitClip would do anything with these cuts, without doing it:
// what the Split menu enables its items by, so an item it offers is never
// one the model then refuses.
bool wouldSplit (const Song&, const PlaylistClip&, std::vector<double> songBeats);

// Whether two patterns would play the same thing: the same length, the same
// notes with everything a note carries, and the same curves. Names and ids
// do not count.
bool haveSameContent (const Pattern&, const Pattern&);

// Folds each of `candidates` that has the same content as an earlier one of
// them into that earlier one: its placements are pointed there and it is
// removed from the generator. Earlier means earlier in the generator's list.
// Returns how many were removed.
//
// Only the candidates, never the generator's other patterns: a clone the user
// made to change later is the same as its original until they do, and must
// not be folded away under them. A split passes the pieces it made; an import
// passes everything it made.
int mergeIdenticalPatterns (const Song&, const Generator&, const std::vector<Pattern>& candidates,
                            juce::UndoManager*);

} // namespace carve::model::patternsplit

#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "VocalModel.h"

// Lyrics and notes -> what the modelled voice's body does, and when: carve-core's
// reading and planning (instruments/vocal_model's lyric.rs, part.rs and
// score.rs), for the app. For the message thread.
namespace carve::voice::vocal
{

// English adds v, th, dh, zh, ng, l (air past the tongue's sides), rr (the
// English r: glides from the r-coloured vowel), fl (the flap of little's t),
// and ek, eg (English k and g, with a burst of their own).
enum class Cons : std::uint8_t { none, k, g, t, d, p, b, s, z, sh, hy, f, h, ch, ts, j, m, n, ny, r, y, w,
                                 v, th, dh, zh, ng, l, rr, fl, ek, eg };

// The English vowels, as Mora::v: 1 + their offset from vIY (control
// characters, so none collides with a Japanese vowel or N, Q, -).
constexpr char enVowelChar (Vowel v)   { return (char) (1 + (int) v - (int) vIY); }

struct Mora
{
    Cons c = Cons::none;
    bool pal = false;    // a contracted sound (きゃ): passes through the い shape
    char v = 'a';        // a i u e o, or N (ん), Q (っ), - (ー); or an English vowel (enVowelChar)

    // English syllables: the consonants before c (st, tw: c is the last of
    // them), those after the vowel, where a diphthong goes, and the stress
    // (0 weak, 1 primary, 2 secondary).
    bool en = false;
    std::uint8_t nPre = 0, nCoda = 0;
    std::array<Cons, 3> pre {};
    std::array<Cons, 4> coda {};
    char v2 = 0;         // a diphthong's second vowel (enVowelChar), 0 for none
    std::uint8_t stress = 1;
    bool cont = false;   // "+": the rest of the word on the note before (planPart shares it out)
};

// Hiragana, katakana and romaji (a run of letters is one mora). Anything it
// cannot read -- spaces, punctuation -- is skipped. UTF-8 in. Full-width
// letters are read as letters; half-width katakana are not read.
std::vector<Mora> parseLyrics (const std::string& utf8);

// English, as carve-core's english.rs reads it (words through the pronouncing
// dictionary, or ARPAbet written out). Each vowel is a syllable. An extender
// alone ("+", "+~", "+*") is a single Mora with `cont`: the rest of the word
// on the note before (planPart shares it out).
std::vector<Mora> parseEnglish (const std::string& utf8);

// A sound as the body sings it, for showing where it is: from when the
// tongue or lips start towards it to when the next takes over [s]. Recorded
// by the planning from the same arithmetic that times its moves, so what is
// shown is what is sung.
struct PhoneSpan
{
    enum class Kind : std::uint8_t { consonant, vowel, held };

    Kind kind = Kind::vowel;
    Cons c = Cons::none;      // a consonant's
    char v = 0, v2 = 0;       // a vowel's (Mora::v, v2); a held one, the vowel held on; Q for っ
    double start = 0, end = 0;
};

// What it sings, in ARPAbet for the English singer ("hh", "ow"; a diphthong
// as one) and in romaji for the Japanese one.
std::string phoneName (const PhoneSpan&, bool english);

// A note of a part as the DAW has it, and the moras it is sung as (a note
// with two kana sings them in equal halves).
struct PartNote
{
    double start = 0, length = 0;   // seconds
    int midi = 60;
    int velocity = 100;
    std::string lyric;              // UTF-8; empty sings あ
};

// A point of a pitch drawn by hand over a part: when, on the part's clock, and
// how far from the pitch the voice sings by itself there (PitchLine).
struct Bend
{
    double seconds = 0.0, semitones = 0.0;

    bool operator== (const Bend&) const = default;
};

// A part's notes in singing order -> each note's events, at absolute times
// on the part's clock. Velocity scales the note's dynamics (100 = as planned).
// A note whose lyric reads as nothing has no events.
// `center` is the middle of the voice's range (Options::center), `strength`
// how much is made of the melody's shape (0: as written), `speed` how quickly
// it moves into every note: 2 takes half the time.
// `english` reads the lyrics with parseEnglish (and shares a word out over
// the extenders after it) rather than parseLyrics. `drawn` is the pitch drawn
// over the part, in time order, straight between its points.
std::vector<std::vector<Event>> planPart (const std::vector<PartNote>& notes, double center, double strength, double speed = 1,
                                          bool english = false, const std::vector<Bend>& drawn = {});

// The same part's sounds, note by note, as planPart sings them (the piano
// roll's phoneme band). A vowel ends where the next sound starts.
std::vector<std::vector<PhoneSpan>> describePart (const std::vector<PartNote>& notes, double center, double strength,
                                                  double speed = 1, bool english = false);

// The pitch a part is sung at by itself -- scoops, overshoots and all, the
// vibrato left out -- worked out from the plan's own moves: what the piano
// roll draws over the notes, and what a drawn pitch is measured from.
class PitchLine
{
public:
    PitchLine (const std::vector<PartNote>& notes, double strength, double speed, bool english);

    // A MIDI note, with a fraction; nothing when the part sings nothing.
    std::optional<double> at (double seconds) const;

    // Whether a note sings: its lyric reads as something.
    bool sings (size_t note) const;

private:
    struct Planned;
    std::shared_ptr<const Planned> planned;
};

} // namespace carve::voice::vocal

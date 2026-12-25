#include "Korean.h"

#include <algorithm>
#include <array>
#include <optional>

#include "LyricText.h"

namespace carve::voice::korean
{

namespace
{
    // The jamo by their places in Unicode's order. A doubled letter is the
    // tense consonant; K T P Ch are the aspirated ones.
    namespace onset
    {
        enum : int { G, GG, N, D, DD, R, M, B, BB, S, SS, none, J, JJ, Ch, K, T, P, H };
    }

    namespace coda
    {
        enum : int { none, G, GG, GS, N, NJ, NH, D, L, LG, LM, LB, LS, LT, LP, LH, M, B, BS, S, SS, NG, J, Ch, K, T, P, H };
    }

    constexpr int vowelYeo = 6, vowelUi = 19, vowelI = 20;
    constexpr int numOnsets = 19, numVowels = 21, numCodas = 28;
    constexpr juce::juce_wchar firstSyllable = 0xac00, lastSyllable = 0xd7a3;

    // As the banks spell them.
    constexpr std::array<const char*, numOnsets> onsetNames { "g", "kk", "n", "d", "tt", "r", "m", "b", "pp", "s",
                                                              "ss", "", "j", "jj", "ch", "k", "t", "p", "h" };

    struct Vowel
    {
        const char* glide;
        const char* tail;   // what is held, and what the next sound is entered from
    };

    constexpr std::array<Vowel, numVowels> vowels { { { "", "a" }, { "", "e" }, { "y", "a" }, { "y", "e" }, { "", "eo" },
                                                      { "", "e" }, { "y", "eo" }, { "y", "e" }, { "", "o" }, { "w", "a" },
                                                      { "w", "e" }, { "w", "e" }, { "y", "o" }, { "", "u" }, { "w", "eo" },
                                                      { "w", "e" }, { "w", "i" }, { "y", "u" }, { "", "eu" }, { "", "i" },
                                                      { "", "i" } } };

    //==========================================================================
    // Reading a lyric

    template <size_t n>
    int longestStart (const juce::String& text, const std::array<std::pair<const char*, int>, n>& names)
    {
        int best = -1, length = -1;

        for (int i = 0; i < (int) n; ++i)
            if (const juce::String name (names[(size_t) i].first); name.length() > length && text.startsWith (name))
            {
                best = i;
                length = name.length();
            }

        return best;
    }

    std::optional<Syllable> romanised (const juce::String& lyric)
    {
        using Name = std::pair<const char*, int>;
        static constexpr std::array<Name, 24> starts { {
            { "", onset::none }, { "g", onset::G }, { "kk", onset::GG }, { "gg", onset::GG }, { "n", onset::N },
            { "d", onset::D }, { "tt", onset::DD }, { "dd", onset::DD }, { "r", onset::R }, { "l", onset::R },
            { "m", onset::M }, { "b", onset::B }, { "pp", onset::BB }, { "bb", onset::BB }, { "s", onset::S },
            { "ss", onset::SS }, { "j", onset::J }, { "jj", onset::JJ }, { "ch", onset::Ch }, { "k", onset::K },
            { "t", onset::T }, { "p", onset::P }, { "h", onset::H }, { "ng", onset::none } } };
        static constexpr std::array<Name, 24> middles { {
            { "a", 0 }, { "ae", 1 }, { "ya", 2 }, { "yae", 3 }, { "eo", 4 }, { "e", 5 }, { "yeo", 6 }, { "ye", 7 },
            { "o", 8 }, { "wa", 9 }, { "wae", 10 }, { "oe", 11 }, { "yo", 12 }, { "u", 13 }, { "weo", 14 }, { "wo", 14 },
            { "we", 15 }, { "wi", 16 }, { "yu", 17 }, { "eu", 18 }, { "eui", 19 }, { "ui", 19 }, { "i", 20 }, { "yi", 20 } } };
        static constexpr std::array<Name, 11> ends { {
            { "", coda::none }, { "k", coda::G }, { "g", coda::G }, { "n", coda::N }, { "t", coda::D }, { "d", coda::D },
            { "l", coda::L }, { "m", coda::M }, { "p", coda::B }, { "b", coda::B }, { "ng", coda::NG } } };

        const auto start = (size_t) longestStart (lyric, starts);
        const auto afterStart = lyric.substring (juce::String (starts[start].first).length());
        const auto middle = longestStart (afterStart, middles);

        if (middle < 0)
            return {};

        const auto rest = afterStart.substring (juce::String (middles[(size_t) middle].first).length());

        for (const auto& [name, index] : ends)
            if (rest == name)
                return Syllable { starts[start].second, middles[(size_t) middle].second, index };

        return {};
    }
}

std::vector<Syllable> syllablesOf (const juce::String& lyricIn)
{
    const auto lyric = lyricIn.trim();

    // A note left blank sings a plain vowel, the one a Japanese bank would.
    if (lyric.isEmpty() || lyric == lyrics::getDefaultLyric())
        return { Syllable {} };

    if (lyric.containsOnly ("abcdefghijklmnopqrstuvwxyz"))
    {
        if (const auto one = romanised (lyric))
            return { *one };

        return {};
    }

    std::vector<Syllable> out;

    for (int i = 0; i < lyric.length();)
    {
        const auto c = lyric[i++];

        if (c >= firstSyllable && c <= lastSyllable)
        {
            const auto index = (int) (c - firstSyllable);
            out.push_back ({ index / (numVowels * numCodas), index / numCodas % numVowels, index % numCodas });
        }
        else if (c >= 0x1100 && c < 0x1100 + numOnsets && i < lyric.length() && lyric[i] >= 0x1161
                 && lyric[i] < 0x1161 + numVowels)
        {
            out.push_back ({ (int) (c - 0x1100), (int) (lyric[i++] - 0x1161), 0 });
        }
        else if (juce::CharacterFunctions::isWhitespace (c))
        {
            continue;
        }
        else
        {
            return {};
        }

        // A conjoining coda after either: 가 + U+11A8 is one syllable too.
        if (i < lyric.length() && out.back().coda == 0 && lyric[i] > 0x11a7 && lyric[i] < 0x11a7 + numCodas)
            out.back().coda = (int) (lyric[i++] - 0x11a7);
    }

    return out;
}

juce::String toHangul (const std::vector<Syllable>& syllables)
{
    juce::String out;

    for (const auto& s : syllables)
        out += juce::String::charToString (
            (juce::juce_wchar) ((int) firstSyllable + (s.onset * numVowels + s.vowel) * numCodas + s.coda));

    return out;
}

//==============================================================================
// Pronunciation

namespace
{
    // A coda before a vowel moves over to it; of two letters, the second.
    struct Moved { int stays, moves; };

    constexpr std::array<Moved, numCodas> liaison { {
        { coda::none, onset::none }, { coda::none, onset::G }, { coda::none, onset::GG }, { coda::G, onset::SS },
        { coda::none, onset::N }, { coda::N, onset::J }, { coda::none, onset::N }, { coda::none, onset::D },
        { coda::none, onset::R }, { coda::L, onset::G }, { coda::L, onset::M }, { coda::L, onset::B },
        { coda::L, onset::SS }, { coda::L, onset::T }, { coda::L, onset::P }, { coda::none, onset::R },
        { coda::none, onset::M }, { coda::none, onset::B }, { coda::B, onset::SS }, { coda::none, onset::S },
        { coda::none, onset::SS }, { coda::NG, onset::none }, { coda::none, onset::J }, { coda::none, onset::Ch },
        { coda::none, onset::K }, { coda::none, onset::T }, { coda::none, onset::P }, { coda::none, onset::none } } };

    // A coda with a consonant or silence after it is one of seven.
    int neutralised (int c)
    {
        switch (c)
        {
            case coda::GG: case coda::K: case coda::GS: case coda::LG:                              return coda::G;
            case coda::S: case coda::SS: case coda::J: case coda::Ch: case coda::T: case coda::H:   return coda::D;
            case coda::P: case coda::BS: case coda::LP:                                             return coda::B;
            case coda::NJ: case coda::NH:                                                           return coda::N;
            case coda::LB: case coda::LS: case coda::LT: case coda::LH:                             return coda::L;
            case coda::LM:                                                                          return coda::M;
            default:                                                                                return c;
        }
    }

    bool isStop (int c)  { return c == coda::G || c == coda::D || c == coda::B; }

    int tensed (int o)
    {
        switch (o)
        {
            case onset::G: return onset::GG;
            case onset::D: return onset::DD;
            case onset::B: return onset::BB;
            case onset::S: return onset::SS;
            case onset::J: return onset::JJ;
            default:       return o;
        }
    }

    // An h after the coda and the coda become one aspirated consonant: 축하
    // -> 추카. False when they do not (전화 keeps both).
    bool aspirate (int& c, int& o, int vowel)
    {
        const auto toPalatal = vowel == vowelI || vowel == vowelYeo;   // 닫히다 -> 다치다, 닫혀 -> 다쳐

        auto become = [&] (int stays, int moves)
        {
            c = stays;
            o = moves;
            return true;
        };

        switch (c)
        {
            case coda::G: case coda::GG: case coda::K: case coda::GS:  return become (coda::none, onset::K);
            case coda::LG:                                             return become (coda::L, onset::K);
            case coda::D: case coda::T:                                return become (coda::none, toPalatal ? onset::Ch : onset::T);
            case coda::S: case coda::SS: case coda::Ch:                return become (coda::none, onset::T);
            case coda::J:                                              return become (coda::none, onset::Ch);
            case coda::NJ:                                             return become (coda::N, onset::Ch);
            case coda::B: case coda::P: case coda::BS:                 return become (coda::none, onset::P);
            case coda::LB:                                             return become (coda::L, onset::P);
            default:                                                   return false;
        }
    }

    // A coda and the onset after it, as they change each other.
    void meet (int& c, int& o, int vowel)
    {
        if (c == coda::none)
            return;

        if (o == onset::none)
        {
            auto [stays, moves] = liaison[(size_t) c];

            if (vowel == vowelI && moves == onset::D)
                moves = onset::J;                        // 굳이 -> 구지
            else if (vowel == vowelI && moves == onset::T)
                moves = onset::Ch;                       // 같이 -> 가치

            c = stays;
            o = moves;
            return;
        }

        if (o == onset::H && aspirate (c, o, vowel))
            return;

        // The h of a coda goes into what follows, or is lost.
        if (c == coda::H || c == coda::NH || c == coda::LH)
        {
            const auto rest = c == coda::NH ? coda::N : c == coda::LH ? coda::L : coda::none;
            const auto into = o == onset::G ? onset::K : o == onset::D ? onset::T : o == onset::J ? onset::Ch
                            : o == onset::S ? onset::SS : -1;

            if (into >= 0)
            {
                c = rest;                                // 좋다 -> 조타, 많소 -> 만쏘
                o = into;
                return;
            }

            if (c == coda::H && o == onset::H)
            {
                c = coda::none;
                return;
            }
        }

        const auto tensesNext = c == coda::NJ || c == coda::LB || c == coda::LT || c == coda::LS;   // 앉다, 넓다
        c = neutralised (c);

        if (tensesNext || isStop (c))
            o = tensed (o);                              // 학교 -> 학꾜

        if (isStop (c) && (o == onset::N || o == onset::M || o == onset::R))
        {
            c = c == coda::G ? coda::NG : c == coda::D ? coda::N : coda::M;   // 국물 -> 궁물

            if (o == onset::R)
                o = onset::N;                            // 독립 -> 동닙
        }
        else if ((c == coda::M || c == coda::NG) && o == onset::R)
        {
            o = onset::N;                                // 정류 -> 정뉴
        }
        else if ((c == coda::N && o == onset::R) || (c == coda::L && o == onset::N))
        {
            c = coda::L;                                 // 신라 -> 실라, 칼날 -> 칼랄
            o = onset::R;
        }
    }
}

std::vector<Syllable> pronounce (std::vector<Syllable> syllables)
{
    for (size_t i = 0; i + 1 < syllables.size(); ++i)
        meet (syllables[i].coda, syllables[i + 1].onset, syllables[i + 1].vowel);

    if (! syllables.empty())
        syllables.back().coda = neutralised (syllables.back().coda);

    return syllables;
}

//==============================================================================
// Recordings

bool isExtender (const juce::String& lyricIn)
{
    const auto lyric = lyricIn.trim();

    if (lyric == "+~" || lyric == "+*")
        return true;

    if (lyric.length() != 1)
        return false;

    const auto c = lyric[0];
    return c == '-' || c == '+' || c == '~' || c == 0x30fc || c == 0x301c || c == 0xff5e;
}

namespace
{
    using Names = juce::StringArray;

    // The first of these the bank has, or nothing.
    juce::String firstOf (const Voicebank& bank, const Names& aliases, int midi)
    {
        for (const auto& alias : aliases)
            if (bank.lookupAt (alias, midi) != nullptr)
                return alias;

        return {};
    }

    // What the recordings into an onset are named for, best first. A bank
    // records the closure before a tense or aspirated stop once, for both;
    // the one before ch and jj is a t's.
    Names consonantNames (int o)
    {
        switch (o)
        {
            case onset::GG: case onset::K:  return { onsetNames[(size_t) o], "k" };
            case onset::DD: case onset::T:  return { onsetNames[(size_t) o], "t" };
            case onset::BB: case onset::P:  return { onsetNames[(size_t) o], "p" };
            case onset::JJ: case onset::Ch: return { onsetNames[(size_t) o], "t", "j" };
            default:                        return { onsetNames[(size_t) o] };
        }
    }

    // The coda's own name: capital for the one sung out (a N), small for the
    // way into the same consonant (a n), which some banks have alone.
    Names codaNames (int c)
    {
        switch (c)
        {
            case coda::G:  return { "K", "k" };
            case coda::D:  return { "T", "t" };
            case coda::B:  return { "P", "p" };
            case coda::N:  return { "N", "n" };
            case coda::L:  return { "L", "l" };
            case coda::M:  return { "M", "m" };
            case coda::NG: return { "NG", "ng" };
            default:       return {};
        }
    }

    // "<from> <into>" for every pair, the first name of `into` with each
    // `from` before the next.
    Names steps (const Names& from, const Names& into)
    {
        Names out;

        for (const auto& b : into)
            for (const auto& a : from)
                out.add (a + " " + b);

        return out;
    }

    // With the glide the consonant is recorded rounded or palatal for ("a
    // gw"), then without.
    Names intoConsonant (const Names& from, const Syllable& next, bool lateral)
    {
        Names consonants = lateral ? Names { "l", "r" } : consonantNames (next.onset), withGlide;
        const juce::String glide (vowels[(size_t) next.vowel].glide);

        if (glide.isNotEmpty())
            for (const auto& c : consonants)
                withGlide.add (c + glide);

        withGlide.addArray (consonants);
        return steps (from, withGlide);
    }

    // The recording that starts a syllable, given the one it follows.
    juce::String startOf (const Voicebank& bank, const Syllable& s, const std::optional<Syllable>& before, int midi)
    {
        const auto& v = vowels[(size_t) s.vowel];

        // A consonant before ui leaves it an i (희 -> 히); alone it starts on
        // eu and steps into the i (phonesFor).
        const auto tail = juce::String (s.vowel == vowelUi && s.onset == onset::none ? "eu" : v.tail);
        const auto vowel = v.glide + tail;
        Names aliases;

        if (s.onset == onset::none)
        {
            if (! before)
                aliases = { "- " + vowel, "-" + vowel, vowel };
            else if (before->coda == coda::NG)
                aliases = { "ng" + vowel, "ng " + vowel, vowel };
            else if (before->coda == coda::none)
                aliases = { vowels[(size_t) before->vowel].tail + (" " + vowel), vowel };

            aliases.addArray ({ vowel, "- " + vowel, tail, "- " + tail });
        }
        else
        {
            Names consonants { onsetNames[(size_t) s.onset] };

            if (s.onset == onset::R && before && before->coda == coda::L)
                consonants.insert (0, "l");              // 빨래: one long l

            for (const auto& full : { vowel, tail })     // without its glide rather than not at all
                for (const auto& c : consonants)
                {
                    if (! before)
                        aliases.addArray ({ "- " + c + full, "-" + c + full });

                    aliases.add (c + full);
                }
        }

        return firstOf (bank, aliases, midi);
    }

    // A TABI bank starts a phrase on the consonant alone ("- n", then "na"),
    // where others have the whole syllable ("- na"). Only for a start that
    // is not from silence already, so a bank of the others sings as it did.
    juce::String leadInOf (const Voicebank& bank, const Syllable& s, const juce::String& start, int midi)
    {
        if (start.startsWithChar ('-'))
            return {};

        const juce::String consonant (onsetNames[(size_t) s.onset]), glide (vowels[(size_t) s.vowel].glide);
        Names aliases;

        if (glide.isNotEmpty() && start.startsWith (consonant + glide))
            aliases.add ("- " + consonant + glide);

        if (consonant.isNotEmpty())
            aliases.add ("- " + consonant);

        return firstOf (bank, aliases, midi);
    }

    // How the ms before a syllable's start are shared out, when there is
    // room. The way into the next consonant is given as long as that one's
    // own recording needs to keep all of its lead-in: UTAU lets a lead-in
    // take half of the sound before it (utau::layoutNote).
    constexpr double leastLeadMs = 60.0, mostLeadMs = 160.0, codaMs = 110.0, stopMs = 70.0, uiGlideMs = 90.0;

    double leadFor (const Voicebank& bank, const juce::String& start, int midi)
    {
        const auto* entry = bank.lookupAt (start, midi);
        return entry == nullptr ? leastLeadMs
                                : juce::jlimit (leastLeadMs, mostLeadMs, 2.0 * (entry->preutterMs - entry->overlapMs));
    }

    // A syllable in its phrase: where it starts, and the last note that
    // sings it, which has the way out of it.
    struct Sung
    {
        Syllable syllable;
        size_t note = 0;
        double startMs = 0.0;
        std::vector<size_t> heldBy;
    };
}

bool sings (const Voicebank& bank, const juce::String& lyric, int midiNote)
{
    if (isExtender (lyric))
        return true;

    if (const auto syllables = syllablesOf (lyric); ! syllables.empty())
        return startOf (bank, pronounce (syllables).front(), {}, midiNote).isNotEmpty();

    return bank.resolve (lyric, {}, midiNote) != nullptr;
}

std::vector<arpasing::NotePhones> phonesFor (const Voicebank& bank, const std::vector<arpasing::SungNote>& notes)
{
    std::vector<arpasing::NotePhones> result (notes.size());
    std::vector<Sung> phrase;

    // `symbol` is "-" for a step into silence, which ends with its own
    // recording; anything else last in a phrase is held to the note's end.
    auto phoneOf = [] (const juce::String& alias, bool holds = false, const char* symbol = "")
    {
        arpasing::Phone phone;
        phone.alias = alias;
        phone.holds = holds;
        phone.symbol = symbol;
        return phone;
    };

    auto singPhrase = [&]
    {
        if (phrase.empty())
            return;

        std::vector<Syllable> said;

        for (const auto& s : phrase)
            said.push_back (s.syllable);

        said = pronounce (std::move (said));
        std::vector<arpasing::PlacedPhone> placed;

        for (size_t i = 0; i < phrase.size(); ++i)
        {
            const auto& sung = phrase[i];
            const auto& s = said[i];
            const auto midi = notes[sung.note].midiNote;
            const auto start = startOf (bank, s, i > 0 ? std::optional (said[i - 1]) : std::nullopt, midi);

            // Nothing recorded for it: a hole the length of its notes.
            if (start.isEmpty())
                continue;

            // Ahead of the note, as an English word's first consonants are.
            if (i == 0)
                if (const auto leadIn = leadInOf (bank, s, start, midi); leadIn.isNotEmpty())
                    placed.push_back ({ phoneOf (leadIn), sung.note, sung.startMs - leadFor (bank, start, midi) });

            placed.push_back ({ phoneOf (start), sung.note, sung.startMs });

            const auto lastNote = sung.heldBy.empty() ? sung.note : sung.heldBy.back();
            const auto hasNext = i + 1 < phrase.size();
            const auto endMs = hasNext ? phrase[i + 1].startMs : notes[lastNote].startMs + notes[lastNote].lengthMs;
            auto held = start;

            if (s.vowel == vowelUi && s.onset == onset::none)
            {
                const auto firstEndMs = sung.heldBy.empty() ? endMs : notes[sung.heldBy.front()].startMs;

                if (const auto glide = firstOf (bank, { "eu i", "i" }, midi); glide.isNotEmpty())
                {
                    placed.push_back ({ phoneOf (glide), sung.note,
                                        sung.startMs + std::min (uiGlideMs, (firstEndMs - sung.startMs) / 3.0) });
                    held = glide;
                }
            }

            for (const auto note : sung.heldBy)
                placed.push_back ({ phoneOf (held, true), note, notes[note].startMs });

            // The way out of the syllable: its coda, the step from that (or
            // from the vowel) into the next consonant, or into silence.
            const auto outMidi = notes[lastNote].midiNote;
            const Names tail { vowels[(size_t) s.vowel].tail };
            const auto codas = codaNames (s.coda);
            juce::String codaAlias, step;
            auto leadMs = 0.0;

            if (s.coda != coda::none)
            {
                // Before a vowel ng runs on into it: the small one is the
                // recording of that.
                const auto runsOn = hasNext && said[i + 1].onset == onset::none;
                codaAlias = firstOf (bank, steps (tail, runsOn ? Names { "ng", "NG" } : codas), outMidi);
            }

            if (hasNext)
            {
                const auto& next = said[i + 1];
                const auto nextStart = startOf (bank, next, s, notes[phrase[i + 1].note].midiNote);
                leadMs = leadFor (bank, nextStart, notes[phrase[i + 1].note].midiNote);

                if (next.onset != onset::none)
                    step = firstOf (bank, intoConsonant (s.coda == coda::none ? tail : codas, next,
                                                         s.coda == coda::L && next.onset == onset::R), outMidi);
                else if (const juce::String glide (vowels[(size_t) next.vowel].glide);
                         s.coda == coda::none && glide.isNotEmpty() && ! nextStart.containsChar (' '))
                    step = firstOf (bank, steps (tail, { glide }), outMidi);
            }

            const auto ownCodaMs = isStop (s.coda) ? stopMs : codaMs;

            if (codaAlias.isEmpty())
            {
                if (step.isNotEmpty())
                    placed.push_back ({ phoneOf (step), lastNote,
                                        endMs - std::min (leadMs, (endMs - placed.back().timeMs) * 0.5) });
            }
            else
            {
                // The whole way out takes at most half of what is left, and
                // a step after the coda its share of that.
                const auto afterMs = step.isNotEmpty() ? leadMs : 0.0;
                const auto wantedMs = step.isNotEmpty() ? leadMs + ownCodaMs : std::max (leadMs, ownCodaMs);
                const auto fit = std::min (1.0, (endMs - placed.back().timeMs) * 0.5 / wantedMs);
                placed.push_back ({ phoneOf (codaAlias), lastNote, endMs - wantedMs * fit });

                if (step.isNotEmpty())
                    placed.push_back ({ phoneOf (step), lastNote, endMs - afterMs * fit });
            }

            // A stop is its own end; the rest fade through a recording of it.
            if (! hasNext && ! isStop (s.coda))
                if (const auto out = firstOf (bank, steps (s.coda == coda::none ? tail : codas, { "R", "-" }), outMidi);
                    out.isNotEmpty())
                    placed.push_back ({ phoneOf (out, false, "-"), lastNote, endMs });
        }

        arpasing::giveToNotes (placed, notes, result);
        phrase.clear();
    };

    for (size_t i = 0; i < notes.size(); ++i)
    {
        const auto& note = notes[i];

        if (! note.followsOn)
            singPhrase();

        if (isExtender (note.lyric))
        {
            // One with nothing before it to hold is silent.
            if (! phrase.empty())
                phrase.back().heldBy.push_back (i);

            continue;
        }

        const auto syllables = syllablesOf (note.lyric);

        // A breath, or an alias typed out: sung as typed, by itself.
        if (syllables.empty())
        {
            singPhrase();

            if (const auto* entry = bank.resolve (note.lyric, {}, note.midiNote))
                result[i].phones.push_back (phoneOf (entry->alias));

            continue;
        }

        for (size_t k = 0; k < syllables.size(); ++k)
            phrase.push_back ({ syllables[k], i, note.startMs + note.lengthMs * (double) k / (double) syllables.size(), {} });
    }

    singPhrase();
    return result;
}

} // namespace carve::voice::korean

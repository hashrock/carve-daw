#include "VocalScore.h"

#include "EnglishLyric.h"

#include <carve_vocal.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>

namespace carve::voice::vocal
{

namespace
{
    //==========================================================================
    // Kana -> moras

    std::u32string decodeUtf8 (const std::string& s)
    {
        std::u32string out;
        size_t i = 0;

        while (i < s.size())
        {
            const auto c = (unsigned char) s[i];
            char32_t cp = 0;
            int extra = 0;

            if (c < 0x80)                { cp = c; extra = 0; }
            else if ((c & 0xe0) == 0xc0) { cp = c & 0x1fu; extra = 1; }
            else if ((c & 0xf0) == 0xe0) { cp = c & 0x0fu; extra = 2; }
            else if ((c & 0xf8) == 0xf0) { cp = c & 0x07u; extra = 3; }
            else                         { ++i; continue; }

            if (i + (size_t) extra >= s.size() + (extra > 0 ? 0 : 1))
                break;

            bool ok = true;

            for (int k = 1; k <= extra; ++k)
            {
                const auto cc = (unsigned char) s[i + (size_t) k];

                if ((cc & 0xc0) != 0x80)
                {
                    ok = false;
                    break;
                }

                cp = (cp << 6) | (cc & 0x3fu);
            }

            i += ok ? (size_t) extra + 1 : 1;

            if (ok)
                out.push_back (cp);
        }

        return out;
    }

    const std::map<char32_t, std::string>& kanaTable()
    {
        static const auto table = []
        {
            std::map<char32_t, std::string> t;

            auto add = [&t] (const char* kana, const char* romaji)
            {
                const auto chars = decodeUtf8 (kana);
                std::vector<std::string> words;
                std::string word;

                for (const char* p = romaji; ; ++p)
                {
                    if (*p == ' ' || *p == 0)
                    {
                        words.push_back (word);
                        word.clear();

                        if (*p == 0)
                            break;
                    }
                    else
                    {
                        word += *p;
                    }
                }

                for (size_t i = 0; i < chars.size() && i < words.size(); ++i)
                    t[chars[i]] = words[i];
            };

            add ("\xe3\x81\x82\xe3\x81\x84\xe3\x81\x86\xe3\x81\x88\xe3\x81\x8a", "a i u e o");
            add ("\xe3\x81\x8b\xe3\x81\x8d\xe3\x81\x8f\xe3\x81\x91\xe3\x81\x93", "ka ki ku ke ko");
            add ("\xe3\x81\x8c\xe3\x81\x8e\xe3\x81\x90\xe3\x81\x92\xe3\x81\x94", "ga gi gu ge go");
            add ("\xe3\x81\x95\xe3\x81\x97\xe3\x81\x99\xe3\x81\x9b\xe3\x81\x9d", "sa shi su se so");
            add ("\xe3\x81\x96\xe3\x81\x98\xe3\x81\x9a\xe3\x81\x9c\xe3\x81\x9e", "za ji zu ze zo");
            add ("\xe3\x81\x9f\xe3\x81\xa1\xe3\x81\xa4\xe3\x81\xa6\xe3\x81\xa8", "ta chi tsu te to");
            add ("\xe3\x81\xa0\xe3\x81\xa2\xe3\x81\xa5\xe3\x81\xa7\xe3\x81\xa9", "da ji zu de do");
            add ("\xe3\x81\xaa\xe3\x81\xab\xe3\x81\xac\xe3\x81\xad\xe3\x81\xae", "na ni nu ne no");
            add ("\xe3\x81\xaf\xe3\x81\xb2\xe3\x81\xb5\xe3\x81\xb8\xe3\x81\xbb", "ha hi fu he ho");
            add ("\xe3\x81\xb0\xe3\x81\xb3\xe3\x81\xb6\xe3\x81\xb9\xe3\x81\xbc", "ba bi bu be bo");
            add ("\xe3\x81\xb1\xe3\x81\xb4\xe3\x81\xb7\xe3\x81\xba\xe3\x81\xbd", "pa pi pu pe po");
            add ("\xe3\x81\xbe\xe3\x81\xbf\xe3\x82\x80\xe3\x82\x81\xe3\x82\x82", "ma mi mu me mo");
            add ("\xe3\x82\x84\xe3\x82\x86\xe3\x82\x88", "ya yu yo");
            add ("\xe3\x82\x89\xe3\x82\x8a\xe3\x82\x8b\xe3\x82\x8c\xe3\x82\x8d", "ra ri ru re ro");
            add ("\xe3\x82\x8f\xe3\x82\x92\xe3\x82\x93\xe3\x81\xa3\xe3\x83\xbc\xe3\x82\x94", "wa o N Q - bu");
            return t;
        }();

        return table;
    }

    char smallY (char32_t c)
    {
        switch (c)
        {
            case 0x3083: return 'a';   // ゃ
            case 0x3085: return 'u';   // ゅ
            case 0x3087: return 'o';   // ょ
            default:     return 0;
        }
    }

    char smallV (char32_t c)
    {
        switch (c)
        {
            case 0x3041: return 'a';   // ぁ
            case 0x3043: return 'i';   // ぃ
            case 0x3045: return 'u';   // ぅ
            case 0x3047: return 'e';   // ぇ
            case 0x3049: return 'o';   // ぉ
            default:     return 0;
        }
    }

    std::optional<Cons> consFromString (const std::string& c)
    {
        static const std::map<std::string, Cons> table {
            { "", Cons::none }, { "k", Cons::k }, { "g", Cons::g }, { "t", Cons::t }, { "d", Cons::d },
            { "p", Cons::p }, { "b", Cons::b }, { "s", Cons::s }, { "z", Cons::z }, { "sh", Cons::sh },
            { "hy", Cons::hy }, { "f", Cons::f }, { "h", Cons::h }, { "ch", Cons::ch }, { "ts", Cons::ts },
            { "j", Cons::j }, { "m", Cons::m }, { "n", Cons::n }, { "ny", Cons::ny }, { "r", Cons::r },
            { "y", Cons::y }, { "w", Cons::w }
        };

        if (const auto it = table.find (c); it != table.end())
            return it->second;

        return std::nullopt;
    }

    // One mora of romaji -> consonant, contracted or not, vowel.
    std::optional<Mora> fromRomaji (const std::string& r)
    {
        if (r == "N" || r == "n")  return Mora { Cons::none, false, 'N' };
        if (r == "Q" || r == "q")  return Mora { Cons::none, false, 'Q' };
        if (r == "-")              return Mora { Cons::none, false, '-' };

        if (r.empty())
            return std::nullopt;

        const char v = r.back();

        if (std::string ("aiueo").find (v) == std::string::npos)
            return std::nullopt;

        auto c = r.substr (0, r.size() - 1);
        bool pal = false;

        static const char* const consonants[] = { "ky", "gy", "sh", "ch", "ts", "ny", "hy", "my", "ry", "by", "py",
                                                  "j", "k", "g", "s", "z", "t", "d", "n", "h", "f", "b", "p", "m", "y", "r", "w" };

        if (! c.empty() && std::find_if (std::begin (consonants), std::end (consonants),
                                         [&c] (const char* k) { return c == k; }) == std::end (consonants))
            return std::nullopt;

        if (c.size() == 2 && c[1] == 'y' && c != "ny" && c != "hy")
        {
            c = c.substr (0, 1);
            pal = true;
        }

        if (c == "s" && v == 'i') c = "sh";
        if (c == "t" && v == 'i') c = "ch";
        if (c == "t" && v == 'u') c = "ts";
        if (c == "z" && v == 'i') c = "j";
        if (c == "h" && v == 'u') c = "f";
        if (c == "h" && v == 'i') c = "hy";   // ひ is a palatal fricative

        const auto cons = consFromString (c);

        if (! cons)
            return std::nullopt;

        return Mora { *cons, pal, v };
    }

    bool isAsciiLetter (char32_t c)  { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
}

//==============================================================================
std::vector<Mora> parseLyrics (const std::string& utf8)
{
    std::vector<Mora> out;
    auto s = decodeUtf8 (utf8);

    for (auto& c : s)
    {
        if (c >= 0xff01 && c <= 0xff5e)       // full-width ASCII (NFKC)
            c -= 0xfee0;
        else if (c >= 0x30a1 && c <= 0x30f6)  // katakana -> hiragana
            c -= 0x60;
    }

    const auto& kana = kanaTable();

    for (size_t i = 0; i < s.size(); i++)
    {
        const auto ch = s[i];

        if (isAsciiLetter (ch))   // a run of letters is one mora
        {
            size_t j = i;
            std::string word;

            while (j < s.size() && isAsciiLetter (s[j]))
                word += (char) s[j++];

            std::string lower = word;

            for (auto& l : lower)
                if (l >= 'A' && l <= 'Z')
                    l = (char) (l - 'A' + 'a');

            if (auto m = fromRomaji (word == "N" ? std::string ("N") : lower))
                out.push_back (*m);

            i = j - 1;
            continue;
        }

        if (ch == '-')
        {
            out.push_back ({ Cons::none, false, '-' });
            continue;
        }

        const auto it = kana.find (ch);

        if (it == kana.end())
            continue;

        const auto& base = it->second;
        const char32_t next = i + 1 < s.size() ? s[i + 1] : 0;
        std::optional<Mora> m;

        if (smallY (next) != 0 && ! base.empty() && base.back() == 'i')
        {
            // A contracted sound: きゃ しゅ ちょ ...
            const auto c = base.substr (0, base.size() - 1);
            m = fromRomaji ((c == "sh" || c == "ch" || c == "j" ? c : c + "y") + smallY (next));
            i++;
        }
        else if (smallV (next) != 0)
        {
            // ふぁ てぃ うぃ しぇ ...: the consonant as it is, the vowel replaced.
            m = fromRomaji (base);

            if (m)
            {
                m->v = smallV (next);

                if (ch == 0x3066 || ch == 0x3067 || ch == 0x3068 || ch == 0x3069)   // て で と ど
                    if (auto c = consFromString (base.substr (0, 1)))
                        m->c = *c;

                if (ch == 0x3046)   // う
                    m->c = Cons::w;
            }

            i++;
        }
        else
        {
            m = fromRomaji (base);
        }

        if (m)
            out.push_back (*m);
    }

    return out;
}

//==============================================================================
// English (ARPAbet, and words through the pronouncing dictionary)

namespace
{
    struct EnPhone
    {
        bool vowel = false;
        Cons c = Cons::none;
        Vowel v = vAA, v2 = vx;
        std::uint8_t stress = 1;
    };

    // One ARPAbet symbol as the body sings it: a vowel shape (a diphthong two)
    // or a consonant. The syllabic el, em, en are the reduced vowel and the
    // consonant; q, the glottal stop, has nothing of its own (the vowel after
    // it starts afresh anyway) and is left out. Nothing for a symbol it
    // cannot sing.
    bool enPhones (const english::Symbol& symbol, std::vector<EnPhone>& out)
    {
        const auto& tok = symbol.name;
        const int stress = symbol.stress;

        struct V { const char* k; Vowel a, b; };
        static const V vowels[] = {
            { "aa", vAA, vx }, { "ae", vAE, vx }, { "ah", vAH, vx }, { "ao", vAO, vx }, { "aw", vAA, vUH }, { "ay", vAA, vIH },
            { "eh", vEH, vx }, { "er", vER, vx }, { "ey", vEYs, vIY }, { "ih", vIH, vx }, { "iy", vIY, vx }, { "ow", vOWs, vUH },
            { "oy", vAO, vIY }, { "uh", vUH, vx }, { "uw", vUW, vx }, { "ax", vAX, vx },
            { "axr", vER, vx }, { "ix", vIH, vx }, { "ux", vUW, vx },
        };

        for (const auto& e : vowels)
            if (tok == e.k)
            {
                EnPhone p;
                p.vowel = true;
                p.v = e.a == vAH && stress == 0 ? vAX : e.a;   // a weak AH is the reduced vowel
                p.v2 = e.b;
                p.stress = (std::uint8_t) (stress < 0 ? (tok == "ax" || tok == "ix" || tok == "axr" ? 0 : 1) : stress);
                out.push_back (p);
                return true;
            }

        struct K { const char* k; Cons c; };
        static const K cons[] = {
            { "p", Cons::p }, { "b", Cons::b }, { "t", Cons::t }, { "d", Cons::d }, { "k", Cons::ek }, { "g", Cons::eg },
            { "ch", Cons::ch }, { "jh", Cons::j }, { "f", Cons::f }, { "v", Cons::v }, { "th", Cons::th }, { "dh", Cons::dh },
            { "s", Cons::s }, { "z", Cons::z }, { "sh", Cons::sh }, { "zh", Cons::zh }, { "hh", Cons::h }, { "m", Cons::m },
            { "n", Cons::n }, { "ng", Cons::ng }, { "l", Cons::l }, { "r", Cons::rr }, { "w", Cons::w }, { "y", Cons::y },
            { "dx", Cons::fl },
        };

        for (const auto& e : cons)
            if (tok == e.k)
            {
                EnPhone p;
                p.c = e.c;
                out.push_back (p);
                return true;
            }

        if (tok == "el" || tok == "em" || tok == "en")
        {
            EnPhone schwa;
            schwa.vowel = true;
            schwa.v = vAX;
            schwa.stress = 0;
            out.push_back (schwa);

            EnPhone c;
            c.c = tok == "el" ? Cons::l : tok == "em" ? Cons::m : Cons::n;
            out.push_back (c);
            return true;
        }

        return tok == "q";
    }

    // A word's sounds -> syllables: each vowel one; a single consonant
    // between two vowels starts the second, of two or more the first ends
    // the first. Nothing for a word with a sound the body cannot sing; a
    // word with no vowel has no syllables.
    std::optional<std::vector<Mora>> syllablesOf (const english::Word& word)
    {
        std::vector<EnPhone> ph;

        for (const auto& symbol : word)
            if (! enPhones (symbol, ph))
                return std::nullopt;

        std::vector<size_t> vi;

        for (size_t i = 0; i < ph.size(); ++i)
            if (ph[i].vowel)
                vi.push_back (i);

        std::vector<Mora> out;

        for (size_t k = 0; k < vi.size(); ++k)
        {
            const size_t i = vi[k];
            const size_t prevV = k > 0 ? vi[k - 1] + 1 : 0, nextV = k + 1 < vi.size() ? vi[k + 1] : ph.size();
            std::vector<Cons> before, after;

            for (size_t j = prevV; j < i; ++j)
                before.push_back (ph[j].c);

            for (size_t j = i + 1; j < nextV; ++j)
                after.push_back (ph[j].c);

            if (k > 0 && before.size() > 1)
                before.erase (before.begin());   // went to the syllable before

            if (k + 1 < vi.size())
                after.resize (std::min<size_t> (after.size() > 1 ? 1 : 0, after.size()));

            Mora m;
            m.en = true;
            m.v = enVowelChar (ph[i].v);
            m.v2 = ph[i].v2 != vx ? enVowelChar (ph[i].v2) : 0;
            m.stress = ph[i].stress;

            if (! before.empty())
            {
                m.c = before.back();
                before.pop_back();
            }

            for (auto c : before)
                if (m.nPre < m.pre.size())
                    m.pre[m.nPre++] = c;

            for (auto c : after)
                if (m.nCoda < m.coda.size())
                    m.coda[m.nCoda++] = c;

            out.push_back (m);
        }

        return out;
    }
}

std::vector<Mora> parseEnglish (const std::string& utf8)
{
    if (english::isExtender (utf8))
    {
        Mora m;
        m.v = '-';
        m.cont = true;
        return { m };
    }

    // A word at a time: no consonant moves across a word's edge.
    std::vector<Mora> out;

    for (const auto& word : english::pronounce (utf8))
    {
        const auto syllables = syllablesOf (word);

        if (! syllables)
            return {};

        out.insert (out.end(), syllables->begin(), syllables->end());
    }

    return out;
}

//==============================================================================
// A part's planning

namespace
{
    // The moras each note of a part is sung as.
    std::vector<std::vector<Mora>> readPart (const std::vector<PartNote>& notes, bool en)
    {
        std::vector<std::vector<Mora>> per (notes.size());

        for (size_t k = 0; k < notes.size(); ++k)
            per[k] = en ? parseEnglish (notes[k].lyric.empty() ? std::string ("aa1") : notes[k].lyric)
                        : parseLyrics (notes[k].lyric.empty() ? std::string ("\xe3\x81\x82") : notes[k].lyric);

        // English: a word shared out over the "+" notes after it, a syllable
        // each (english::shareOut, as the UTAU singer does); a note that
        // holds -- "+~", or a "+" past the word's syllables -- sings on the
        // vowel before. An extender with no word before it sings nothing.
        if (en)
        {
            std::vector<std::string> lyrics;

            for (const auto& n : notes)
                lyrics.push_back (n.lyric);

            const auto shares = english::shareOut (lyrics, [&per] (size_t i) { return per[i].size(); });
            const auto words = per;
            Mora dash;
            dash.v = '-';

            for (size_t i = 0; i < per.size(); ++i)
            {
                const auto& share = shares[i];

                if (! share.sung)
                    per[i].clear();
                else if (share.count == 0)
                    per[i] = { dash };
                else
                    per[i].assign (words[share.word].begin() + (long) share.first,
                                   words[share.word].begin() + (long) (share.first + share.count));
            }

            // A word that ends on held notes ends there: the last syllable's
            // glide (a diphthong's second vowel) and final consonants move
            // from the note that sang its vowel to the last held one (are +~:
            // aa held, then the r).
            for (size_t e = 0; e < per.size(); ++e)
            {
                if (! shares[e].endsWord || ! shares[e].holds || per[e].empty())
                    continue;

                size_t taker = e;

                while (taker > shares[e].word && shares[taker].count == 0)
                    --taker;

                if (shares[taker].count == 0 || per[taker].empty())
                    continue;

                auto& last = per[taker].back();
                auto& tail = per[e].front();
                tail.en = true;
                tail.v2 = last.v2;
                tail.nCoda = last.nCoda;
                tail.coda = last.coda;
                last.v2 = 0;
                last.nCoda = 0;
            }
        }

        return per;
    }

    // The part planned by carve-core (instruments/vocal_model/part.rs), kept
    // while its events or sounds are read out.
    struct Planned
    {
        Planned (const std::vector<PartNote>& notes, double center, double strength, double speed, bool en, bool describe)
        {
            const auto moras = readPart (notes, en);
            std::vector<CarveVocalPartNote> in;

            for (size_t i = 0; i < notes.size(); ++i)
                in.push_back ({ notes[i].start, notes[i].length, notes[i].midi, notes[i].velocity,
                                reinterpret_cast<const CarveMora*> (moras[i].data()), (int) moras[i].size() });

            part.reset (carve_vocal_plan_part (in.data(), (int) in.size(), center, strength, speed, describe, nullptr, 0));
        }

        // Each note's, as the app's type, which is laid out the same.
        template <typename T, typename C>
        std::vector<std::vector<T>> lists (size_t count, int (*get) (const CarveVocalPart*, int, const C**)) const
        {
            static_assert (sizeof (T) == sizeof (C) && alignof (T) == alignof (C));
            std::vector<std::vector<T>> out (count);

            for (size_t i = 0; i < count; ++i)
            {
                const C* first = nullptr;

                if (const auto size = get (part.get(), (int) i, &first); size > 0)
                {
                    const auto* from = reinterpret_cast<const T*> (first);
                    out[i].assign (from, from + size);
                }
            }

            return out;
        }

        struct Free { void operator() (CarveVocalPart* p) const { carve_vocal_part_free (p); } };
        std::unique_ptr<CarveVocalPart, Free> part;
    };

}

std::vector<std::vector<Event>> planPart (const std::vector<PartNote>& notes, double center, double strength, double speed,
                                          bool english)
{
    return Planned (notes, center, strength, speed, english, false)
        .lists<Event, CarveVocalEvent> (notes.size(), carve_vocal_part_events);
}

std::vector<std::vector<PhoneSpan>> describePart (const std::vector<PartNote>& notes, double center, double strength,
                                                  double speed, bool english)
{
    return Planned (notes, center, strength, speed, english, true)
        .lists<PhoneSpan, CarveVocalSound> (notes.size(), carve_vocal_part_sounds);
}

std::string phoneName (const PhoneSpan& span, bool english)
{
    static const char* const consonants[] = { "", "k", "g", "t", "d", "p", "b", "s", "z", "sh", "hy", "f", "h", "ch", "ts", "j",
                                              "m", "n", "ny", "r", "y", "w",
                                              "v", "th", "dh", "zh", "ng", "l", "r", "dx", "k", "g" };
    static_assert (std::size (consonants) == (size_t) Cons::eg + 1);

    // English vowels, by their shape; a diphthong by both.
    static const char* const enVowels[] = { "iy", "ih", "ey", "eh", "ae", "aa", "ao", "ow", "uh", "uw", "ah", "ax", "er" };
    static_assert (std::size (enVowels) == (size_t) (vER - vIY) + 1);

    auto vowelName = [] (char v, char v2) -> std::string
    {
        if (v >= 1 && v <= enVowelChar (vER))
        {
            const auto a = (Vowel) ((int) vIY + v - 1);
            const auto b = v2 != 0 ? (Vowel) ((int) vIY + v2 - 1) : vx;

            if (b == vUH)  return a == vAA ? "aw" : "ow";
            if (b == vIH)  return "ay";
            if (b == vIY)  return a == vAO ? "oy" : "ey";

            return enVowels[(int) a - (int) vIY];
        }

        if (v == 'N')
            return "n";

        return std::string (1, v);
    };

    switch (span.kind)
    {
        case PhoneSpan::Kind::consonant:
            if (span.c == Cons::none)
                return span.v == 'Q' ? "q" : "";

            if (english && span.c == Cons::h)
                return "hh";

            if (english && span.c == Cons::j)
                return "jh";

            return consonants[(size_t) span.c];

        case PhoneSpan::Kind::vowel:
        case PhoneSpan::Kind::held:
            break;
    }

    return vowelName (span.v, span.v2);
}

} // namespace carve::voice::vocal

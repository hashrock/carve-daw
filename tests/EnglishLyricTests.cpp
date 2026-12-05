#include <catch2/catch_test_macros.hpp>

#include "TestDictionary.h"
#include "voice/EnglishLyric.h"

using namespace carve::voice;

namespace
{
using carve::tests::useTestDictionary;

// A pronunciation as "hh ah0 l ow1 | ...", a word apart.
std::string describe (const std::vector<english::Word>& words)
{
    std::string out;

    for (const auto& word : words)
    {
        if (! out.empty())
            out += " |";

        for (const auto& s : word)
            out += " " + s.name + (s.stress >= 0 ? std::to_string (s.stress) : "");
    }

    return out;
}

// Each note's share, as "w3:0+1 hold end": its word's first note, the
// syllables it takes, whether it holds, whether it ends its word.
std::vector<std::string> describe (const std::vector<english::Share>& shares)
{
    std::vector<std::string> out;

    for (const auto& s : shares)
    {
        if (! s.sung)
        {
            out.push_back ("-");
            continue;
        }

        auto text = "w" + std::to_string (s.word) + ":" + std::to_string (s.first) + "+" + std::to_string (s.count);

        if (s.holds)
            text += " hold";

        if (s.endsWord)
            text += " end";

        out.push_back (text);
    }

    return out;
}
} // namespace

TEST_CASE ("English: a lyric read as words, or as ARPAbet written out", "[english]")
{
    useTestDictionary();

    CHECK (describe (english::pronounce ("hello")) == " hh ah0 l ow1");
    CHECK (describe (english::pronounce ("Hello, my friends!")) == " hh ah0 l ow1 | m ay1 | f r eh1 n d z");
    CHECK (describe (english::pronounce ("[hello]")) == " hh ah0 l ow1");
    CHECK (describe (english::pronounce ("hh.ah0.l.ow1")) == " hh ah0 l ow1");
    CHECK (describe (english::pronounce ("[r iy1 d]")) == " r iy1 d");
    CHECK (describe (english::pronounce ("[R IY D]")) == " r iy d");
    CHECK (describe (english::pronounce ("hh ah l ow")) == " hh ah l ow");     // not words: symbols
    CHECK (describe (english::pronounce ("l.el.dx.axr")) == " l el dx axr");   // beyond the dictionary's symbols

    CHECK (english::pronounce ("xyzzy").empty());
    CHECK (english::pronounce ("hello xyzzy").empty());   // one word unread, the lyric is
    CHECK (english::pronounce ("").empty());
    CHECK (english::pronounce ("+").empty());
    CHECK (english::pronounce ("hh.zz1").empty());
}

TEST_CASE ("English: extenders carry a word on or hold its vowel", "[english]")
{
    CHECK (english::isExtender ("+"));
    CHECK (english::isExtender (" +~ "));
    CHECK (english::isExtender ("+*"));
    CHECK (! english::isExtender ("++"));
    CHECK (! english::isExtender ("a+"));
    CHECK (english::holdsVowel ("+~"));
    CHECK (! english::holdsVowel ("+"));
}

TEST_CASE ("English: a word shared out over its notes, a syllable each", "[english]")
{
    // Syllables per word, as a singer's reading counts them.
    auto syllables = [] (const std::vector<std::string>& lyrics)
    {
        return [lyrics] (size_t i) -> size_t
        {
            const auto& l = lyrics[i];
            return l == "hello" ? 2 : l == "beautiful" ? 3 : l == "xyzzy" ? 0 : 1;
        };
    };

    using Lyrics = std::vector<std::string>;
    using Described = std::vector<std::string>;

    Lyrics lyrics { "hello", "+", "+~" };
    CHECK (describe (english::shareOut (lyrics, syllables (lyrics))) == Described { "w0:0+1", "w0:1+1", "w0:0+0 hold end" });

    // Fewer notes than syllables: the last takes the rest.
    lyrics = { "beautiful", "+", "star" };
    CHECK (describe (english::shareOut (lyrics, syllables (lyrics))) == Described { "w0:0+1", "w0:1+2 end", "w2:0+1 end" });

    // More: the "+" notes past them hold; "+~" holds and takes none.
    lyrics = { "star", "+~", "+", "+" };
    CHECK (describe (english::shareOut (lyrics, syllables (lyrics)))
           == Described { "w0:0+1", "w0:0+0 hold", "w0:0+0 hold", "w0:0+0 hold end" });

    // An extender after a word nothing reads, or with nothing before it, sings nothing.
    lyrics = { "+", "xyzzy", "+", "my" };
    CHECK (describe (english::shareOut (lyrics, syllables (lyrics))) == Described { "-", "-", "-", "w3:0+1 end" });
}

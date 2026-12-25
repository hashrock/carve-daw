#include "EnglishLyric.h"

#include <carve_singing.h>

namespace carve::voice::english
{

namespace
{
    CarveText text (const std::string& s)  { return { s.data(), s.size() }; }
}

void setDictionary (const char* dictionary, std::size_t size)  { carve_english_set_dictionary ({ dictionary, size }); }
bool hasDictionary()                                           { return carve_english_has_dictionary(); }

bool isVowel (const std::string& symbol)     { return carve_english_is_vowel (text (symbol)); }
bool isSymbol (const std::string& symbol)    { return carve_english_is_symbol (text (symbol)); }
bool isExtender (const std::string& lyric)   { return carve_english_is_extender (text (lyric)); }

std::vector<Word> pronounce (const std::string& lyric)
{
    std::vector<CarveSymbol> symbols (32);

    // Again, with the room it needs, for a lyric longer than that.
    for (;;)
    {
        const auto count = (std::size_t) carve_english_pronounce (text (lyric), symbols.data(), (int) symbols.size());
        const auto fits = count <= symbols.size();
        symbols.resize (count);

        if (fits)
            break;
    }

    std::vector<Word> words;

    for (const auto& s : symbols)
    {
        if (s.starts_word)
            words.emplace_back();

        words.back().push_back ({ s.name, s.stress });
    }

    return words;
}

std::vector<Share> shareOut (const std::vector<std::string>& lyrics,
                             const std::function<std::size_t (std::size_t)>& syllablesIn)
{
    std::vector<CarveText> texts;
    std::vector<std::uint32_t> syllables;

    for (std::size_t i = 0; i < lyrics.size(); ++i)
    {
        texts.push_back (text (lyrics[i]));
        syllables.push_back (isExtender (lyrics[i]) ? 0 : (std::uint32_t) syllablesIn (i));
    }

    std::vector<CarveLyricShare> shared (lyrics.size());
    carve_english_share_out (texts.data(), syllables.data(), (int) texts.size(), shared.data());
    std::vector<Share> shares;

    for (const auto& s : shared)
        shares.push_back ({ s.sung, s.holds, s.ends_word, s.word, s.first, s.count });

    return shares;
}

} // namespace carve::voice::english

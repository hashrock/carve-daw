#include "EnglishLyric.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace carve::voice::english
{

namespace
{
    struct Dictionary
    {
        const char* text = nullptr;
        std::size_t size = 0;
        std::once_flag built;
        std::unordered_map<std::string, std::string> words;
    };

    Dictionary& dictionary()
    {
        static Dictionary d;
        return d;
    }

    std::string lowerCase (std::string s)
    {
        for (auto& ch : s)
            if (ch >= 'A' && ch <= 'Z')
                ch = (char) (ch - 'A' + 'a');

        return s;
    }

    std::string trimmed (const std::string& s)
    {
        const auto* space = " \t\r\n";
        const auto b = s.find_first_not_of (space);

        if (b == std::string::npos)
            return {};

        return s.substr (b, s.find_last_not_of (space) - b + 1);
    }

    std::vector<std::string> splitOn (const std::string& s, const char* separators)
    {
        std::vector<std::string> out;
        std::string current;

        for (char ch : s)
        {
            if (std::strchr (separators, ch) != nullptr)
            {
                if (! current.empty())
                    out.push_back (current);

                current.clear();
            }
            else
            {
                current += ch;
            }
        }

        if (! current.empty())
            out.push_back (current);

        return out;
    }

    // "ah0" -> ah, stress 0; "AH" -> ah, none.
    Symbol symbolOf (const std::string& token)
    {
        Symbol s { lowerCase (token), -1 };

        if (! s.name.empty() && s.name.back() >= '0' && s.name.back() <= '2')
        {
            s.stress = s.name.back() - '0';
            s.name.pop_back();
        }

        return s;
    }

    std::optional<Word> symbolsIn (const std::vector<std::string>& tokens)
    {
        Word word;

        for (const auto& token : tokens)
        {
            auto s = symbolOf (token);

            if (! isSymbol (s.name))
                return std::nullopt;

            word.push_back (std::move (s));
        }

        if (word.empty())
            return std::nullopt;

        return word;
    }

    bool isLetter (char c)  { return (c >= 'a' && c <= 'z') || c == '\''; }
}

void setDictionary (const char* text, std::size_t size)
{
    auto& d = dictionary();

    if (d.text == nullptr)
    {
        d.text = text;
        d.size = size;
    }
}

bool hasDictionary()  { return dictionary().text != nullptr; }

std::optional<std::string> lookUp (const std::string& word)
{
    auto& d = dictionary();

    if (d.text == nullptr)
        return std::nullopt;

    std::call_once (d.built, [&d]
    {
        d.words.reserve (130000);
        std::size_t i = 0;

        while (i < d.size)
        {
            std::size_t e = i;

            while (e < d.size && d.text[e] != '\n')
                ++e;

            const std::string line (d.text + i, e - i);

            if (const auto sp = line.find (' '); sp != std::string::npos)
                d.words.emplace (line.substr (0, sp), line.substr (sp + 1));

            i = e + 1;
        }
    });

    const auto it = d.words.find (word);

    if (it == d.words.end())
        return std::nullopt;

    return it->second;
}

bool isVowel (const std::string& symbol)
{
    static const char* const vowels[] = { "aa", "ae", "ah", "ao", "aw", "ax", "axr", "ay", "eh", "er",
                                          "ey", "ih", "ix", "iy", "ow", "oy", "uh", "uw", "ux" };
    return std::any_of (std::begin (vowels), std::end (vowels), [&symbol] (const char* v) { return symbol == v; });
}

bool isSymbol (const std::string& symbol)
{
    static const char* const consonants[] = { "b", "ch", "d", "dh", "dx", "el", "em", "en", "f", "g", "hh", "jh", "k", "l",
                                              "m", "n", "ng", "p", "q", "r", "s", "sh", "t", "th", "v", "w", "y", "z", "zh" };
    return isVowel (symbol)
            || std::any_of (std::begin (consonants), std::end (consonants), [&symbol] (const char* c) { return symbol == c; });
}

bool isExtender (const std::string& lyric)
{
    const auto t = trimmed (lyric);
    return t == "+" || t == "+~" || t == "+*";
}

bool holdsVowel (const std::string& lyric)
{
    const auto t = trimmed (lyric);
    return t == "+~" || t == "+*";
}

std::vector<Word> pronounce (const std::string& lyricIn)
{
    const auto lyric = trimmed (lyricIn);

    if (lyric.empty() || isExtender (lyric))
        return {};

    const auto bracketed = lyric.find_first_of ("[]") != std::string::npos;
    std::string body;

    for (char ch : lyric)
        if (ch != '[' && ch != ']')
            body += ch;

    const auto tokens = splitOn (body, " .\t\r\n");

    // Symbols written out as such: stress digits or dots, or brackets round
    // nothing but symbols.
    if (body.find_first_of (".012") != std::string::npos || bracketed)
        if (auto symbols = symbolsIn (tokens))
            return { std::move (*symbols) };

    if (body.find_first_of (".012") == std::string::npos)
    {
        std::vector<Word> words;
        bool all = true;

        for (auto word : splitOn (body, " \t\r\n"))
        {
            word = lowerCase (word);

            while (! word.empty() && ! isLetter (word.front()))
                word.erase (word.begin());

            while (! word.empty() && ! isLetter (word.back()))
                word.pop_back();

            if (word.empty())
                continue;

            const auto line = lookUp (word);

            if (! line)
            {
                all = false;
                break;
            }

            Word w;

            for (const auto& token : splitOn (*line, " "))
                w.push_back (symbolOf (token));

            if (! w.empty())
                words.push_back (std::move (w));
        }

        if (all && ! words.empty())
            return words;

        // Not words: symbols typed plainly ("hh ah l ow").
        if (auto symbols = symbolsIn (tokens))
            return { std::move (*symbols) };
    }

    return {};
}

std::vector<Share> shareOut (const std::vector<std::string>& lyrics,
                             const std::function<std::size_t (std::size_t)>& syllablesIn)
{
    const auto count = lyrics.size();
    std::vector<Share> shares (count);

    for (std::size_t i = 0; i < count;)
    {
        const auto syllables = isExtender (lyrics[i]) ? 0 : syllablesIn (i);

        if (syllables == 0)
        {
            ++i;
            continue;
        }

        auto end = i + 1;

        while (end < count && isExtender (lyrics[end]))
            ++end;

        std::vector<std::size_t> takers;

        for (auto n = i; n < end; ++n)
        {
            shares[n].sung = true;
            shares[n].word = i;

            if (n == i || ! holdsVowel (lyrics[n]))
                takers.push_back (n);
            else
                shares[n].holds = true;
        }

        for (std::size_t s = 0; s < syllables; ++s)
        {
            auto& share = shares[takers[std::min (s, takers.size() - 1)]];

            if (share.count == 0)
                share.first = s;

            ++share.count;
        }

        for (auto t = syllables; t < takers.size(); ++t)
            shares[takers[t]].holds = true;

        shares[end - 1].endsWord = true;
        i = end;
    }

    return shares;
}

} // namespace carve::voice::english

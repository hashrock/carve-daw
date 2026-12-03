#include "Arpasing.h"

#include <algorithm>

#include "VocalScore.h"

namespace carve::voice::arpasing
{

namespace
{
    juce::String withoutStress (const juce::String& symbol)
    {
        return symbol.toLowerCase().removeCharacters ("012");
    }

    bool holdsVowel (const juce::String& lyric)
    {
        const auto t = lyric.trim();
        return t == "+~" || t == "+*";
    }

    // One recording, while the notes are being gone through: owned by a
    // note, placed on the timeline (from the first note's time origin) once
    // `anchored`.
    struct Item
    {
        Phone phone;
        int owner = 0;
        bool anchored = false;
        double timeMs = 0.0;
    };
}

bool isVowel (const juce::String& symbol)
{
    static const juce::StringArray vowels { "aa", "ae", "ah", "ao", "aw", "ax", "axr", "ay", "eh", "er",
                                            "ey", "ih", "ix", "iy", "ow", "oy", "uh", "uw", "ux" };
    return vowels.contains (symbol);
}

bool isSymbol (const juce::String& symbol)
{
    static const juce::StringArray consonants { "b", "ch", "d", "dh", "dx", "el", "em", "en", "f", "g", "hh", "jh", "k", "l",
                                                "m", "n", "ng", "p", "q", "r", "s", "sh", "t", "th", "v", "w", "y", "z", "zh" };
    return isVowel (symbol) || consonants.contains (symbol);
}

bool isExtender (const juce::String& lyric)
{
    return lyric.trim().startsWithChar ('+');
}

juce::StringArray symbolsOf (const juce::String& lyricIn)
{
    const auto lyric = lyricIn.trim();
    juce::StringArray symbols;

    // A note left blank sings a plain vowel, as a Japanese bank's sings あ.
    if (lyric.isEmpty())
        return { "aa" };

    if (isExtender (lyric))
        return {};

    // Symbols written out: in brackets ("[r iy d]"), or with stress digits
    // or dots as the modelled singer reads them ("hh.ah0.l.ow1").
    const auto bracketed = lyric.startsWithChar ('[') && lyric.endsWithChar (']');
    const auto body = bracketed ? lyric.substring (1, lyric.length() - 1).trim() : lyric;
    const auto tokens = juce::StringArray::fromTokens (body, " .\t", {});
    auto allSymbols = ! tokens.isEmpty();

    for (const auto& token : tokens)
        allSymbols = allSymbols && isSymbol (withoutStress (token));

    if (allSymbols && (bracketed || body.containsAnyOf (".012")))
    {
        for (const auto& token : tokens)
            symbols.add (withoutStress (token));

        return symbols;
    }

    for (auto word : juce::StringArray::fromTokens (body, " \t", {}))
    {
        word = word.toLowerCase();

        auto isLetter = [] (juce::juce_wchar c) { return (c >= 'a' && c <= 'z') || c == '\''; };

        while (word.isNotEmpty() && ! isLetter (word[0]))
            word = word.substring (1);

        while (word.isNotEmpty() && ! isLetter (word.getLastCharacter()))
            word = word.dropLastCharacters (1);

        if (word.isEmpty())
            continue;

        const auto pronunciation = vocal::lookUpPronunciation (word.toStdString());

        if (! pronunciation)
            return {};

        for (const auto& token : juce::StringArray::fromTokens (juce::String (*pronunciation), " ", {}))
            if (const auto symbol = withoutStress (token); symbol.isNotEmpty())
                symbols.add (symbol);
    }

    return symbols;
}

std::vector<NotePhones> phonesFor (const std::vector<SungNote>& notes)
{
    const auto count = notes.size();
    std::vector<NotePhones> result (count);

    // Each note as a word sees it: the syllables it starts (indices into
    // its word's), whether it holds the vowel before it, and whether it ends
    // its word -- and takes the consonants after the last vowel.
    struct Syllable
    {
        juce::StringArray onset;
        juce::String vowel;
    };

    struct Role
    {
        bool sung = false, holds = false, endsWord = false;
        std::vector<Syllable> syllables;
        juce::StringArray coda;
    };

    std::vector<Role> roles (count);

    for (size_t i = 0; i < count;)
    {
        const auto symbols = isExtender (notes[i].lyric) ? juce::StringArray() : symbolsOf (notes[i].lyric);

        if (symbols.isEmpty())
        {
            ++i;
            continue;
        }

        // The word's notes: it, and the "+" notes straight after it.
        size_t end = i + 1;

        while (end < count && isExtender (notes[end].lyric))
            ++end;

        std::vector<Syllable> syllables;
        juce::StringArray pending;

        for (const auto& symbol : symbols)
        {
            if (isVowel (symbol))
            {
                syllables.push_back ({ pending, symbol });
                pending.clear();
            }
            else
            {
                pending.add (symbol);
            }
        }

        // A word with no vowel ("hmm", "[m]") is sung on its first sound.
        if (syllables.empty())
        {
            syllables.push_back ({ {}, pending[0] });
            pending.remove (0);
        }

        // A syllable a note, "+~" notes holding instead; the last note that
        // takes any takes the rest, and "+" notes past the word's syllables
        // hold its last vowel.
        std::vector<size_t> takers;

        for (auto n = i; n < end; ++n)
        {
            roles[n].sung = true;

            if (n == i || ! holdsVowel (notes[n].lyric))
                takers.push_back (n);
            else
                roles[n].holds = true;
        }

        for (size_t s = 0; s < syllables.size(); ++s)
            roles[takers[std::min (s, takers.size() - 1)]].syllables.push_back (syllables[s]);

        for (size_t t = syllables.size(); t < takers.size(); ++t)
            roles[takers[t]].holds = true;

        roles[end - 1].endsWord = true;
        roles[end - 1].coda = pending;
        i = end;
    }

    // The recordings, phrase by phrase: a phrase is notes that follow on
    // from each other, and ends -- at a rest, or a note that sings nothing --
    // on the last sound into silence.
    std::vector<std::vector<Item>> phrases;
    juce::String heldVowel, heldPrevious;
    int lastSung = -1;

    auto closePhrase = [&]
    {
        if (phrases.empty() || phrases.back().empty() || lastSung < 0)
            return;

        auto& items = phrases.back();
        const auto& last = notes[(size_t) lastSung];
        items.push_back ({ { items.back().phone.symbol, "-", 0.0, false }, lastSung, true, last.startMs + last.lengthMs });
    };

    for (size_t i = 0; i < count; ++i)
    {
        const auto& role = roles[i];

        if (! role.sung)
        {
            closePhrase();
            lastSung = -1;
            continue;
        }

        if (lastSung < 0 || lastSung != (int) i - 1 || ! notes[i].followsOn)
        {
            closePhrase();
            phrases.emplace_back();
        }

        auto& items = phrases.back();
        const auto owner = (int) i;
        auto previous = [&items] { return items.empty() ? juce::String ("-") : items.back().phone.symbol; };
        const auto& note = notes[i];

        if (role.holds && role.syllables.empty())
        {
            if (heldVowel.isNotEmpty())
                items.push_back ({ { heldPrevious, heldVowel, 0.0, true }, owner, true, note.startMs });
        }
        else
        {
            const auto shares = (double) role.syllables.size();

            for (size_t s = 0; s < role.syllables.size(); ++s)
            {
                const auto& syllable = role.syllables[s];

                for (const auto& consonant : syllable.onset)
                    items.push_back ({ { previous(), consonant, 0.0, false }, owner, false, 0.0 });

                heldPrevious = previous();
                heldVowel = syllable.vowel;
                items.push_back ({ { heldPrevious, heldVowel, 0.0, false }, owner, true,
                                   note.startMs + note.lengthMs * (double) s / shares });
            }
        }

        if (role.endsWord)
            for (const auto& consonant : role.coda)
                items.push_back ({ { previous(), consonant, 0.0, false }, owner, false, 0.0 });

        lastSung = owner;
    }

    closePhrase();

    for (auto& items : phrases)
    {
        // The consonants between two placed sounds, a step each before the
        // second, the lot taking at most half the time between them; ahead
        // of the first sound of a phrase, a full step each.
        for (size_t r = 0; r < items.size();)
        {
            if (items[r].anchored)
            {
                ++r;
                continue;
            }

            auto b = r;

            while (b < items.size() && ! items[b].anchored)
                ++b;

            jassert (b < items.size());   // a phrase ends on its "-", placed
            const auto run = (double) (b - r);
            auto step = consonantMs;

            if (r > 0)
                step = std::min (step, (items[b].timeMs - items[r - 1].timeMs) * 0.5 / run);

            for (auto k = r; k < b; ++k)
            {
                items[k].timeMs = items[b].timeMs - step * (double) (b - k);
                items[k].anchored = true;
            }

            r = b;
        }

        for (size_t k = 0; k < items.size(); ++k)
        {
            const auto owner = (size_t) items[k].owner;
            auto relative = [&] (const Item& item)
            {
                auto phone = item.phone;
                phone.anchorMs = item.timeMs - notes[owner].startMs;
                return phone;
            };

            auto& out = result[owner];

            if (out.phones.empty() && k > 0)
                out.before = relative (items[k - 1]);

            out.phones.push_back (relative (items[k]));

            if (k + 1 < items.size() && (size_t) items[k + 1].owner != owner)
                out.after = relative (items[k + 1]);
        }
    }

    return result;
}

} // namespace carve::voice::arpasing

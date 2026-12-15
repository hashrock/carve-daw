#include "Arpasing.h"

#include <algorithm>

#include "EnglishLyric.h"

namespace carve::voice::arpasing
{

namespace
{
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

bool isVowel (const juce::String& symbol)    { return english::isVowel (symbol.toStdString()); }
bool isSymbol (const juce::String& symbol)   { return english::isSymbol (symbol.toStdString()); }
bool isExtender (const juce::String& lyric)  { return english::isExtender (lyric.toStdString()); }

juce::StringArray symbolsOf (const juce::String& lyricIn)
{
    const auto lyric = lyricIn.trim();

    // A note left blank sings a plain vowel, as a Japanese bank's sings あ.
    if (lyric.isEmpty())
        return { "aa" };

    juce::StringArray symbols;

    for (const auto& word : english::pronounce (lyric.toStdString()))
        for (const auto& symbol : word)
            symbols.add (juce::String (symbol.name));

    return symbols;
}

void giveToNotes (const std::vector<PlacedPhone>& placed, const std::vector<SungNote>& notes, std::vector<NotePhones>& result)
{
    for (size_t k = 0; k < placed.size(); ++k)
    {
        const auto owner = placed[k].owner;
        auto relative = [&] (const PlacedPhone& item)
        {
            auto phone = item.phone;
            phone.anchorMs = item.timeMs - notes[owner].startMs;
            return phone;
        };

        auto& out = result[owner];

        if (out.phones.empty() && k > 0)
            out.before = relative (placed[k - 1]);

        out.phones.push_back (relative (placed[k]));

        if (k + 1 < placed.size() && placed[k + 1].owner != owner)
            out.after = relative (placed[k + 1]);
    }
}

std::vector<NotePhones> phonesFor (const std::vector<SungNote>& notes)
{
    const auto count = notes.size();
    std::vector<NotePhones> result (count);

    // Each note as a word sees it (english::shareOut): the syllables it
    // takes, whether it holds the vowel before it, and whether it ends its
    // word -- and takes the consonants after the last vowel.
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

    // Every word's syllables, each consonant before a vowel in the vowel's
    // (the step into it is recorded from the sound before); the word's last
    // consonants after its last vowel.
    std::vector<std::vector<Syllable>> syllablesOf (count);
    std::vector<juce::StringArray> codaOf (count);
    std::vector<std::string> lyrics;

    for (size_t i = 0; i < count; ++i)
    {
        lyrics.push_back (notes[i].lyric.toStdString());

        if (isExtender (notes[i].lyric))
            continue;

        juce::StringArray pending;

        for (const auto& symbol : symbolsOf (notes[i].lyric))
        {
            if (isVowel (symbol))
            {
                syllablesOf[i].push_back ({ pending, symbol });
                pending.clear();
            }
            else
            {
                pending.add (symbol);
            }
        }

        // A word with no vowel ("hmm", "[m]") is sung on its first sound.
        if (syllablesOf[i].empty() && ! pending.isEmpty())
        {
            syllablesOf[i].push_back ({ {}, pending[0] });
            pending.remove (0);
        }

        codaOf[i] = pending;
    }

    const auto shares = english::shareOut (lyrics, [&] (size_t i) { return syllablesOf[i].size(); });
    std::vector<Role> roles (count);

    for (size_t n = 0; n < count; ++n)
    {
        const auto& share = shares[n];
        auto& role = roles[n];
        role.sung = share.sung;
        role.holds = share.holds;
        role.endsWord = share.endsWord;

        if (! share.sung)
            continue;

        const auto& syllables = syllablesOf[share.word];
        role.syllables.assign (syllables.begin() + (long) share.first, syllables.begin() + (long) (share.first + share.count));

        if (share.endsWord)
            role.coda = codaOf[share.word];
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
            const auto syllableCount = (double) role.syllables.size();

            for (size_t s = 0; s < role.syllables.size(); ++s)
            {
                const auto& syllable = role.syllables[s];

                for (const auto& consonant : syllable.onset)
                    items.push_back ({ { previous(), consonant, 0.0, false }, owner, false, 0.0 });

                heldPrevious = previous();
                heldVowel = syllable.vowel;
                const auto vowelStartMs = note.startMs + note.lengthMs * (double) s / syllableCount;
                items.push_back ({ { heldPrevious, heldVowel, 0.0, false }, owner, true, vowelStartMs });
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

        std::vector<PlacedPhone> placed;

        for (const auto& item : items)
            placed.push_back ({ item.phone, (size_t) item.owner, item.timeMs });

        giveToNotes (placed, notes, result);
    }

    return result;
}

} // namespace carve::voice::arpasing

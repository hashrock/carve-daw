#include "SingerSwap.h"

#include "Singing.h"
#include "voice/VocalScore.h"
#include "voice/Voicebank.h"

namespace carve::model::singing
{

using voice::lyrics::Reading;

namespace
{
    // ー, the wave dashes typed for it, and romaji's "-".
    bool isLongMark (juce::juce_wchar c)  { return c == 0x30fc || c == 0x301c || c == 0xff5e || c == '-'; }

    bool singsSomething (const juce::String& lyric)  { return ! voice::vocal::parseLyrics (lyric.toStdString()).empty(); }

    // What one new note sings, and how many of the old one's shares it lasts.
    struct Part
    {
        juce::String lyric;
        int shares = 1;
    };

    std::vector<Part> partsOf (const juce::String& lyric)
    {
        std::vector<Part> parts;
        juce::String run;

        auto flush = [&]
        {
            for (const auto& unit : voice::lyrics::split (run, Reading::voicebank))
                if (singsSomething (unit))   // the modelled singer passed over the rest
                    parts.push_back ({ unit });

            run.clear();
        };

        for (auto c : lyric)
        {
            if (! isLongMark (c))
            {
                run += juce::String::charToString (c);
                continue;
            }

            flush();

            if (! parts.empty())
                ++parts.back().shares;
        }

        flush();
        return parts;
    }

    void giveEachMoraANote (Pattern pattern, juce::UndoManager* um)
    {
        const auto notes = inSingingOrder (pattern.getNotes());
        const auto links = linksOf (notes);
        std::vector<juce::String> endsOn (notes.size());   // the last thing each note sings, for a ー after it

        for (size_t i = 0; i < notes.size(); ++i)
        {
            auto note = notes[i];
            const auto lyric = note.getLyric();
            endsOn[i] = lyric.isEmpty() ? Note::getDefaultLyric() : lyric;

            if (lyric.isEmpty())
                continue;

            const auto parts = partsOf (lyric);

            if (parts.empty())
            {
                const bool holds = std::all_of (lyric.begin(), lyric.end(), isLongMark);

                if (holds && links[i].previous)
                {
                    // split writes a ー after a syllable as that one's vowel.
                    const auto held = voice::lyrics::split (endsOn[*links[i].previous] + juce::String::charToString (0x30fc),
                                                            Reading::voicebank);
                    endsOn[i] = held.back();
                    note.setLyric (held.back(), um);
                }

                continue;
            }

            endsOn[i] = parts.back().lyric;

            // One mora, however it is spelled: a voicebank reads it too.
            if (parts.size() == 1 && parts[0].shares == 1)
                continue;

            int shares = 0;

            for (const auto& part : parts)
                shares += part.shares;

            const auto start = note.getStart(), share = note.getLength() / shares;
            int at = parts[0].shares;

            for (size_t k = 1; k < parts.size(); ++k)
            {
                auto added = pattern.addNote (start + at * share, parts[k].shares * share, note.getPitch(), note.getVelocity(), um);
                added.copyExtrasFrom (note.state, um);
                added.setLyric (parts[k].lyric, um);
                at += parts[k].shares;
            }

            note.setLength (parts[0].shares * share, um);
            note.setLyric (parts[0].lyric, um);
        }
    }

    void dropConnectedAliases (const Pattern& pattern, juce::UndoManager* um)
    {
        for (auto note : pattern.getNotes())
            if (const auto lyric = note.getLyric(); lyric.containsChar (' '))
                if (const auto sung = lyric.fromLastOccurrenceOf (" ", false, false); singsSomething (sung))
                    note.setLyric (sung, um);
    }
}

void refitLyrics (Pattern pattern, Reading from, Reading to, juce::UndoManager* um)
{
    if (from == Reading::modelled && to == Reading::voicebank)
        giveEachMoraANote (std::move (pattern), um);
    else if (from == Reading::voicebank && to == Reading::modelled)
        dropConnectedAliases (pattern, um);
}

std::optional<juce::File> findVoicebankFor (const std::vector<juce::File>& folders, std::optional<Reading> from)
{
    for (const auto& folder : folders)
    {
        juce::String error;
        const auto bank = voice::Voicebank::loadShared (folder, error);

        if (bank == nullptr)
            continue;

        if (! from || (*from == Reading::english ? bank->isArpasing() : ! bank->singsPhones()))
            return folder;
    }

    return std::nullopt;
}

} // namespace carve::model::singing

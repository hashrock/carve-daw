#include "UtauLayout.h"

#include <limits>

#include "CoreText.h"
#include "LyricText.h"

namespace carve::voice::utau
{

namespace
{
    using core::text;

    CarveOto timesOf (const OtoEntry& e)  { return { e.offsetMs, e.consonantMs, e.cutoffMs, e.preutterMs, e.overlapMs }; }

    CarveTiming toCore (const Timing& t)  { return { t.consonant, t.preutterMs, t.overlapMs }; }

    Part partOf (const OtoEntry& entry, const CarvePart& p)
    {
        return { entry, p.stretch, p.asked_preutter_ms, p.anchor_ms, p.preutter_ms, p.overlap_ms, p.end_ms, p.fade_in_ms, p.fade_out_ms };
    }

    CarvePart toCore (const Part& p)
    {
        return { p.stretch, p.askedPreutterMs, p.anchorMs, p.preutterMs, p.overlapMs, p.endMs, p.fadeInMs, p.fadeOutMs };
    }
}

AskedEdges askedEdges (const OtoEntry& entry, double anchorMs, const Timing& timing)
{
    constexpr auto nothingBefore = std::numeric_limits<double>::quiet_NaN();   // to shorten it
    const auto part = partOf (entry, carve_utau_place (timesOf (entry), toCore (timing), anchorMs, nothingBefore));
    return { part.startMs(), part.startMs() + juce::jmax (0.0, part.overlapMs),
             part.startMs() + entry.consonantMs * part.stretch };
}

juce::String lyricOrDefault (const juce::String& lyric)
{
    return lyric.trim().isNotEmpty() ? lyric.trim() : lyrics::getDefaultLyric();
}

double Part::consonantEndMs() const  { return carve_utau_consonant_end_ms (toCore (*this), entry.consonantMs); }

namespace
{
    CarvePhone toCore (const arpasing::Phone& p)
    {
        return { text (p.previous), text (p.symbol), text (p.alias), p.anchorMs, p.holds };
    }

    Layout layoutPhones (const Voicebank& bank, const NoteInput& note)
    {
        const auto& [phones, before, after] = *note.phones;
        std::vector<CarvePhone> asked;

        for (const auto& phone : phones)
            asked.push_back (toCore (phone));

        const auto beforeIt = before ? toCore (*before) : CarvePhone {}, afterIt = after ? toCore (*after) : CarvePhone {};
        const CarvePhonesNote toLayOut { asked.data(), (int) asked.size(), before ? &beforeIt : nullptr, after ? &afterIt : nullptr,
                                         note.pitch, note.colour, note.lengthMs, toCore (note.timing),
                                         note.nextPitch, note.nextColour, toCore (note.nextTiming) };
        std::vector<CarveSungPart> sung (asked.size());
        sung.resize ((size_t) carve_voicebank_lay_out_phones (bank.getCore(), &toLayOut, sung.data()));

        Layout layout;

        for (const auto& s : sung)
        {
            // Its times are its entry's, but for one that holds a vowel on.
            auto part = partOf (*bank.entryAt (s.entry), s.part);
            part.entry.offsetMs = s.times.offset_ms;
            part.entry.consonantMs = s.times.consonant_ms;
            part.entry.cutoffMs = s.times.cutoff_ms;
            part.entry.preutterMs = s.times.preutter_ms;
            part.entry.overlapMs = s.times.overlap_ms;

            if (! layout.main)
                layout.main = part;
            else
                layout.more.push_back (part);
        }

        return layout;
    }
}

std::vector<arpasing::NotePhones> phonesFor (const Voicebank& bank, const std::vector<arpasing::SungNote>& notes)
{
    return arpasing::phonesFor (notes, bank.getCore());
}

Layout layoutNote (const Voicebank& bank, const NoteInput& note)
{
    if (note.phones)
        return layoutPhones (bank, note);

    const auto lyric = lyricOrDefault (note.lyric), previous = lyricOrDefault (note.previousLyric), next = lyricOrDefault (note.nextLyric);
    const CarveUtauNote asked { text (lyric), note.pitch, note.colour, note.lengthMs, toCore (note.timing),
                                note.hasPrevious, text (previous), note.previousLengthMs,
                                note.hasNext, text (next), note.nextPitch, note.nextColour, note.nextStartMs, toCore (note.nextTiming) };
    int entries[2] = {};
    CarvePart parts[2] = {};
    const auto count = carve_voicebank_lay_out (bank.getCore(), &asked, entries, parts);

    Layout layout;

    if (count > 0)
        layout.main = partOf (*bank.entryAt (entries[0]), parts[0]);

    if (count > 1)
        layout.vc = partOf (*bank.entryAt (entries[1]), parts[1]);

    return layout;
}

} // namespace carve::voice::utau

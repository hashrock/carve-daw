#include "UtauLayout.h"

#include <limits>

#include <carve_singing.h>

#include "Korean.h"
#include "LyricText.h"

namespace carve::voice::utau
{

namespace
{
    // A note of an English or a Korean bank left to fade does so over this
    // long, as a Japanese one's does.
    constexpr double releaseMs = 30.0;

    CarveText text (const juce::String& s)  { return { s.toRawUTF8(), s.getNumBytesAsUTF8() }; }

    CarveTiming toCore (const Timing& t)  { return { t.consonant, t.preutterMs, t.overlapMs }; }

    Part partOf (const OtoEntry& entry, const CarvePart& p)
    {
        return { entry, p.stretch, p.asked_preutter_ms, p.anchor_ms, p.preutter_ms, p.overlap_ms, p.end_ms, p.fade_in_ms, p.fade_out_ms };
    }

    // A recording with the note's own adjustments, its preutterance point at
    // anchorMs; shortened by UTAU's rule against the sound before it, when
    // there is one, previousMs earlier.
    Part placed (const OtoEntry& entry, const Timing& timing, double anchorMs, std::optional<double> previousMs)
    {
        return partOf (entry, carve_utau_place ({ entry.offsetMs, entry.consonantMs, entry.cutoffMs, entry.preutterMs, entry.overlapMs },
                                                toCore (timing), anchorMs,
                                                previousMs.value_or (std::numeric_limits<double>::quiet_NaN())));
    }
}

AskedEdges askedEdges (const OtoEntry& entry, double anchorMs, const Timing& timing)
{
    const auto part = placed (entry, timing, anchorMs, {});   // nothing before it to shorten it
    return { part.startMs(), part.startMs() + juce::jmax (0.0, part.overlapMs),
             part.startMs() + entry.consonantMs * part.stretch };
}

juce::String lyricOrDefault (const juce::String& lyric)
{
    return lyric.trim().isNotEmpty() ? lyric.trim() : lyrics::getDefaultLyric();
}

double Part::consonantEndMs() const
{
    // As the synthesis reads it (VoiceSynth): a shortened preutterance
    // enters the recording later, taking that much off the fixed part.
    const auto shift = juce::jmax (0.0, (askedPreutterMs - preutterMs) / stretch);
    return startMs() + juce::jmax (0.0, entry.consonantMs - shift) * stretch;
}

namespace
{
    // A "+~" note's recording: the vowel's own, entered past its consonant,
    // so the vowel goes on rather than starting again -- in under a short
    // crossfade with the sound before.
    OtoEntry heldPartOf (const OtoEntry& vowel)
    {
        constexpr double crossfadeMs = 30.0;
        const auto shift = juce::jmax (vowel.consonantMs, vowel.preutterMs);

        // A cutoff measured from the offset (negative) moves with it; one
        // too short to hold anything leaves the recording as it is.
        if (vowel.cutoffMs < 0.0 && -vowel.cutoffMs - shift < crossfadeMs * 3.0)
            return vowel;

        auto held = vowel;
        held.offsetMs += shift;
        held.cutoffMs = vowel.cutoffMs < 0.0 ? vowel.cutoffMs + shift : vowel.cutoffMs;
        held.consonantMs = held.preutterMs = held.overlapMs = crossfadeMs;

        if (held.endLimitMs > 0.0 && held.endLimitMs - held.offsetMs < crossfadeMs * 3.0)
            return vowel;
        return held;
    }

    const OtoEntry* entryFor (const Voicebank& bank, const arpasing::Phone& phone, int midi, OtoEntry& held)
    {
        const auto* entry = phone.alias.isNotEmpty() ? bank.lookupAt (phone.alias, midi)
                                                     : bank.resolveDiphone (phone.previous, phone.symbol, midi);

        if (entry == nullptr || ! phone.holds)
            return entry;

        held = heldPartOf (*entry);
        return &held;
    }

    // An ARPAsing or Korean bank's note: each recording placed with its preutterance
    // point on its phone's anchor, shortened by UTAU's rule against the one
    // before, and ending under the head of the one after.
    Layout layoutPhones (const Voicebank& bank, const NoteInput& note)
    {
        Layout layout;
        const auto& phones = *note.phones;
        std::vector<Part> parts;
        std::optional<double> previousAnchor;

        if (phones.before)
            previousAnchor = phones.before->anchorMs;

        for (const auto& phone : phones.phones)
        {
            OtoEntry held;
            const auto* entry = entryFor (bank, phone, note.pitch, held);

            // A step the bank cannot sing is left out; its neighbours close up.
            if (entry == nullptr)
                continue;

            parts.push_back (placed (*entry, parts.empty() ? note.timing : Timing { note.timing.consonant, 0, 0 }, phone.anchorMs,
                                     previousAnchor ? std::optional (phone.anchorMs - *previousAnchor) : std::nullopt));
            previousAnchor = phone.anchorMs;
        }

        if (parts.empty())
            return layout;

        for (size_t k = 0; k + 1 < parts.size(); ++k)
        {
            parts[k].endMs = parts[k + 1].startMs() + parts[k + 1].overlapMs;
            parts[k].fadeOutMs = juce::jmax (0.0, parts[k + 1].overlapMs);
        }

        auto& last = parts.back();
        OtoEntry held;
        const auto* afterEntry = phones.after ? entryFor (bank, *phones.after, note.nextPitch, held) : nullptr;

        if (afterEntry != nullptr)
        {
            const auto after = placed (*afterEntry, note.nextTiming, phones.after->anchorMs, phones.after->anchorMs - last.anchorMs);
            last.endMs = after.startMs() + after.overlapMs;
            last.fadeOutMs = juce::jmax (0.0, after.overlapMs);
        }
        else
        {
            // The last sound into silence ("ow -"): its recording's fixed
            // part, the fade out of the vowel, at least a step.
            last.endMs = juce::jmax (last.anchorMs + arpasing::consonantMs, last.consonantEndMs());
            last.fadeOutMs = juce::jmin (releaseMs, (last.endMs - last.startMs()) * 0.5);

            // A vowel with its step out missing from the bank: held to the
            // note's end, as a note of a Japanese bank is.
            if (phones.phones.back().symbol != "-")
                last.endMs = juce::jmax (last.endMs, note.lengthMs);
        }

        for (auto& part : parts)
            part.endMs = juce::jmax (part.endMs, part.startMs() + 10.0);

        layout.main = parts.front();
        layout.more.assign (parts.begin() + 1, parts.end());
        return layout;
    }
}

std::vector<arpasing::NotePhones> phonesFor (const Voicebank& bank, const std::vector<arpasing::SungNote>& notes)
{
    return bank.isKoreanCvvc() ? korean::phonesFor (bank, notes) : arpasing::phonesFor (notes);
}

Layout layoutNote (const Voicebank& bank, const NoteInput& note)
{
    if (note.phones)
        return layoutPhones (bank, note);

    const auto lyric = lyricOrDefault (note.lyric), previous = lyricOrDefault (note.previousLyric), next = lyricOrDefault (note.nextLyric);
    const CarveUtauNote asked { text (lyric), note.pitch, note.lengthMs, toCore (note.timing),
                                note.hasPrevious, text (previous), note.previousLengthMs,
                                note.hasNext, text (next), note.nextPitch, note.nextStartMs, toCore (note.nextTiming) };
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

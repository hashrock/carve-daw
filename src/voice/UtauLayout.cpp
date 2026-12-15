#include "UtauLayout.h"

#include <cmath>

#include "Korean.h"
#include "LyricText.h"

namespace carve::voice::utau
{

namespace
{
    // UTAU's own rule for a part that follows a short one: the preutterance
    // and overlap together may take at most half the part before, and are
    // shrunk in proportion to fit.
    void scaleToPrevious (double& preutterMs, double& overlapMs, double previousLengthMs)
    {
        const auto taken = preutterMs - overlapMs;
        const auto allowed = previousLengthMs * 0.5;

        if (taken > allowed && taken > 0.0)
        {
            const auto factor = juce::jmax (0.0, allowed / taken);
            preutterMs *= factor;
            overlapMs *= factor;
        }
    }

    // A recording with the note's own adjustments: the preutterance and
    // overlap as the note is sung (the consonant's stretch included), before
    // scaleToPrevious.
    Part placed (const OtoEntry& entry, const Timing& timing)
    {
        Part part;
        part.entry = entry;
        part.stretch = consonantStretchFor (timing.consonant);
        part.preutterMs = juce::jmax (0.0, entry.preutterMs * part.stretch + timing.preutterMs);
        part.askedPreutterMs = part.preutterMs;
        part.overlapMs = entry.overlapMs * part.stretch + timing.overlapMs;
        return part;
    }
}

double consonantStretchFor (int consonant)
{
    return std::pow (2.0, juce::jlimit (-100, 100, consonant) / 100.0);
}

AskedEdges askedEdges (const OtoEntry& entry, double anchorMs, const Timing& timing)
{
    // As placed() asks for them, before scaleToPrevious.
    const auto stretch = consonantStretchFor (timing.consonant);
    const auto preutterMs = juce::jmax (0.0, entry.preutterMs * stretch + timing.preutterMs);

    AskedEdges edges;
    edges.startMs = anchorMs - preutterMs;
    edges.overlapEndMs = edges.startMs + juce::jmax (0.0, entry.overlapMs * stretch + timing.overlapMs);
    edges.consonantEndMs = edges.startMs + entry.consonantMs * stretch;
    return edges;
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

            auto part = placed (*entry, parts.empty() ? note.timing : Timing { note.timing.consonant, 0, 0 });
            part.anchorMs = phone.anchorMs;

            if (previousAnchor)
                scaleToPrevious (part.preutterMs, part.overlapMs, phone.anchorMs - *previousAnchor);

            part.fadeInMs = previousAnchor ? juce::jmax (attackMs, part.overlapMs) : attackMs;
            previousAnchor = phone.anchorMs;
            parts.push_back (part);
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
            auto after = placed (*afterEntry, note.nextTiming);
            after.anchorMs = phones.after->anchorMs;
            scaleToPrevious (after.preutterMs, after.overlapMs, after.anchorMs - last.anchorMs);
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

    Layout layout;
    const auto lyric = lyricOrDefault (note.lyric);
    const auto previousLyric = note.hasPrevious ? lyricOrDefault (note.previousLyric) : juce::String();
    const auto* entry = bank.resolve (lyric, previousLyric, note.pitch);

    if (entry == nullptr)
        return layout;

    auto main = placed (*entry, note.timing);

    if (note.hasPrevious)
        scaleToPrevious (main.preutterMs, main.overlapMs, note.previousLengthMs);

    // Where this note's sound ends: under the next note's head when one
    // follows straight on -- that note's own sound starts its preutterance
    // before it, and the two overlap by its overlap -- or at its own end,
    // fading.
    main.endMs = note.lengthMs;
    auto fadeOutMs = juce::jmin (releaseMs, note.lengthMs * 0.5);

    if (note.hasNext)
    {
        const auto nextLyric = lyricOrDefault (note.nextLyric);

        if (const auto* nextEntry = bank.resolve (nextLyric, lyric, note.nextPitch))
        {
            auto next = placed (*nextEntry, note.nextTiming);
            scaleToPrevious (next.preutterMs, next.overlapMs, note.lengthMs);

            const auto nextSoundStartMs = note.nextStartMs - next.preutterMs;
            main.endMs = nextSoundStartMs + next.overlapMs;
            fadeOutMs = juce::jmax (0.0, next.overlapMs);

            // A CVVC bank's VC part, between this note's vowel and the next
            // one's consonant: its own consonant starts where the next
            // note's sound does, so the two run on, never in the first half
            // of the note, which is its vowel's. UTAU's rule shortens it
            // against the note's own CV, what comes before it.
            if (const auto* vcEntry = bank.resolveVC (lyric, nextLyric, note.pitch))
            {
                auto vc = placed (*vcEntry, {});
                vc.anchorMs = juce::jmax (nextSoundStartMs, note.lengthMs * 0.5);
                scaleToPrevious (vc.preutterMs, vc.overlapMs, vc.anchorMs);
                vc.endMs = juce::jmax (vc.anchorMs, nextSoundStartMs + next.overlapMs);
                vc.fadeInMs = juce::jmax (attackMs, vc.overlapMs);
                vc.fadeOutMs = juce::jmax (attackMs, next.overlapMs);

                main.endMs = vc.startMs() + vc.overlapMs;
                fadeOutMs = juce::jmax (0.0, vc.overlapMs);
                layout.vc = vc;
            }
        }
    }

    main.endMs = juce::jmax (main.endMs, 10.0);
    main.fadeInMs = note.hasPrevious ? juce::jmax (attackMs, main.overlapMs) : attackMs;
    main.fadeOutMs = fadeOutMs;
    layout.main = main;
    return layout;
}

} // namespace carve::voice::utau

#include "UtauLayout.h"

#include <cmath>

#include "model/SongModel.h"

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
        part.stretch = std::pow (2.0, juce::jlimit (-100, 100, timing.consonant) / 100.0);
        part.preutterMs = juce::jmax (0.0, entry.preutterMs * part.stretch + timing.preutterMs);
        part.askedPreutterMs = part.preutterMs;
        part.overlapMs = entry.overlapMs * part.stretch + timing.overlapMs;
        return part;
    }
}

juce::String lyricOrDefault (const juce::String& lyric)
{
    return lyric.trim().isNotEmpty() ? lyric.trim() : model::Note::getDefaultLyric();
}

double Part::consonantEndMs() const
{
    // As the synthesis reads it (VoiceSynth): a shortened preutterance
    // enters the recording later, taking that much off the fixed part.
    const auto shift = juce::jmax (0.0, (askedPreutterMs - preutterMs) / stretch);
    return startMs() + juce::jmax (0.0, entry.consonantMs - shift) * stretch;
}

Layout layoutNote (const Voicebank& bank, const NoteInput& note)
{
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

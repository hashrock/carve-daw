#include "VisualNotes.h"

#include "PatternSplit.h"

#include <algorithm>
#include <cmath>

namespace carve::model
{

namespace
{
    // As ClipContent.cpp: a pattern shortened to almost nothing can't spin here.
    constexpr int maxRepeats = 512;
    constexpr double epsilon = 1.0e-9;

    // "a か" is how a VCV bank is told which recording joins on; what is sung,
    // and what a viewer should read, is the か.
    juce::String shownLyric (const juce::String& lyric)
    {
        const auto last = lyric.trim().fromLastOccurrenceOf (" ", false, false);
        return last.isNotEmpty() && last[0] > 0x7f ? last : lyric.trim();
    }

    // The pattern's notes from its first beat to `length`, moved by the
    // placement's transpose: copies, for the singing order and the line to be
    // worked out as they are placed.
    std::vector<Note> placedNotes (const Pattern& pattern, double length, int transpose)
    {
        std::vector<Note> placed;

        for (const auto& note : pattern.getNotes())
        {
            const auto start = note.getStart();

            if (start >= length - epsilon)
                continue;

            auto state = note.state.createCopy();
            state.setProperty (ids::pitch, Note::clampPitch (note.getPitch() + transpose), nullptr);
            state.setProperty (ids::length, juce::jmin (note.getLength(), length - start), nullptr);
            placed.emplace_back (state);
        }

        return singing::inSingingOrder (std::move (placed));
    }

    void addPlacement (VisualPart& part, const Song& song, const Pattern& pattern, const singing::LineVoice* voice,
                       double clipStart, double clipLength, double patternLength, int transpose)
    {
        const auto drawn = voice != nullptr ? pattern.getControllerPoints (Pattern::Controller::singPitch)
                                            : std::vector<Pattern::ControllerPoint>();

        double extent = 0.0;

        for (const auto& note : pattern.getNotes())
            extent = juce::jmax (extent, note.getStart() + note.getLength());

        // The same notes every time round, but where the clip's end cuts them.
        std::vector<Note> notes;

        for (int repeat = 0; repeat < maxRepeats; ++repeat)
        {
            const auto offset = repeat * patternLength;
            const auto left = clipLength - offset;

            if (left <= epsilon)
                break;

            if (repeat == 0 || left < extent)
                notes = placedNotes (pattern, left, transpose);

            const auto origin = clipStart + offset;

            for (const auto& note : notes)
                part.notes.push_back ({ origin + note.getStart(), origin + note.getStart() + note.getLength(), note.getPitch(),
                                        juce::jlimit (0.0f, 1.0f, (float) note.getVelocity() / 127.0f), shownLyric (note.getLyric()) });

            if (voice == nullptr || notes.empty())
                continue;

            // One tempo a repeat: a change inside it moves the vibrato and
            // the glides, which are in ms, by less than is seen.
            VisualSungLine line;
            line.origin = origin;
            line.length = juce::jmin (left, patternLength);
            line.msPerBeat = 60000.0 / juce::jmax (1.0, song.getTempoAt (origin));
            line.segments = singing::lineSegments (notes, *voice, line.msPerBeat);
            line.gaps = singing::polyphonicSpans (notes);
            line.drawn = drawn;
            part.lines.push_back (std::move (line));
        }
    }
}

double VisualSungLine::pitchAt (const singing::LineSegment& segment, double beat) const
{
    return voice::sung::snapped (voice::sung::pitchAt (segment.shape, (beat - segment.start) * msPerBeat)
                                     + Pattern::valueOn (drawn, beat),
                                 segment.shape.snap);
}

std::vector<VisualPart> getVisualParts (const Song& song)
{
    // Heard as the mix has it (CoreSong.cpp): a group's switches are its members'.
    const auto isMuted = [&song] (const Generator& g)
    {
        const auto group = song.findGroup (g.getGroupId());
        return g.isMuted() || (group && group->isMuted());
    };
    const auto isSoloed = [&song] (const Generator& g)
    {
        const auto group = song.findGroup (g.getGroupId());
        return g.isSoloed() || (group && group->isSoloed());
    };

    const auto generators = song.getGenerators();
    const auto clips = song.getPlaylist().getClips();
    const bool anySolo = std::any_of (generators.begin(), generators.end(),
                                      [&] (const Generator& g) { return g.makesSound() && g.heardInMix() && isSoloed (g); });
    std::vector<VisualPart> parts;

    for (const auto& generator : generators)
    {
        if (! generator.playsPatterns())
            continue;

        VisualPart part;
        part.generatorId = generator.getId();
        part.index = (int) parts.size();
        part.heard = ! isMuted (generator) && ! (anySolo && ! isSoloed (generator));

        // The types whose drawn pitch and voice settings make a line.
        std::optional<singing::LineVoice> voice;

        if (generator.getTypeInfo().readsSingParams)
        {
            const auto style = generator.getVoiceStyle();
            voice = singing::LineVoice { style.vibrato, style.vibratoRate, style.portamento, style.snap, style.overshoot, style.scoop };
        }

        for (const auto& clip : clips)
        {
            if (clip.getGeneratorId() != generator.getId())
                continue;

            const auto pattern = generator.findPattern (clip.getPatternId());

            if (! pattern)
                continue;

            const auto clipLength = clip.getLength (pattern->getLengthBeats());
            const auto patternLength = clip.getPlayedLength (pattern->getLengthBeats());

            if (patternLength <= 0.0 || clipLength <= 0.0)
                continue;

            addPlacement (part, song, clip.getOffset() > 0.0 ? patternsplit::withoutHead (*pattern, clip.getOffset()) : *pattern,
                          voice ? &*voice : nullptr, clip.getStart(), clipLength, patternLength, clip.getTranspose());
        }

        std::stable_sort (part.notes.begin(), part.notes.end(), [] (const VisualNote& a, const VisualNote& b) { return a.start < b.start; });
        std::stable_sort (part.lines.begin(), part.lines.end(),
                          [] (const VisualSungLine& a, const VisualSungLine& b) { return a.origin < b.origin; });
        parts.push_back (std::move (part));
    }

    return parts;
}

} // namespace carve::model

#include "PatternSplit.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace carve::model::patternsplit
{

namespace
{
    // Beats are doubles, and a cut placed by hand or by bar arithmetic lands
    // a hair either side of where it was meant.
    constexpr double beatEpsilon = 1.0e-6;

    // The part of a note after a cut that is shorter than this is dropped
    // rather than played again as a click. The same floor a MIDI import puts
    // under every note it writes.
    constexpr double minFragmentBeats = 1.0 / 64.0;

    constexpr Pattern::Controller allControllers[] = { Pattern::Controller::pitchBend,
                                                       Pattern::Controller::modWheel,
                                                       Pattern::Controller::singPitch,
                                                       Pattern::Controller::singDynamics };

    bool near (double a, double b)  { return std::abs (a - b) <= beatEpsilon; }

    // What a beat is compared and keyed by, so two values that differ only by
    // the noise of being reached by different sums are the same.
    long long beatKey (double beat)  { return std::llround (beat / beatEpsilon); }

    // A source's curves, read once, in allControllers' order.
    using Curves = std::vector<std::vector<Pattern::ControllerPoint>>;

    Curves curvesOf (const Pattern& source)
    {
        Curves curves;

        for (auto controller : allControllers)
            curves.push_back (source.getControllerPoints (controller));

        return curves;
    }

    void copyCurves (const Curves& curves, double sourceLength, double from, double to,
                     Pattern& target, juce::UndoManager* um)
    {
        const auto length = to - from;
        const auto atSourceEnd = to >= sourceLength - beatEpsilon;

        for (size_t c = 0; c < curves.size(); ++c)
        {
            const auto controller = allControllers[c];
            const auto& points = curves[c];

            if (points.empty())
                continue;

            const auto hasPointAt = [&points] (double beat)
            {
                return std::any_of (points.begin(), points.end(),
                                    [beat] (const Pattern::ControllerPoint& p) { return near (p.beat, beat); });
            };

            std::vector<Pattern::ControllerPoint> out;

            // Pinned at both ends with the value the curve had there, so a
            // bend held across a cut is still bent on the far side of it.
            // Not at the start of a stretch before the curve's first point:
            // the curve rests there anyway, and a point would join the rest
            // to the first point with a line -- a bend that jumped would
            // ramp (spec/midiimport.qnt, curveSplit).
            if (! hasPointAt (from) && from >= points.front().beat - beatEpsilon)
                out.push_back ({ 0.0, Pattern::valueOn (points, from) });

            for (const auto& point : points)
                if (point.beat >= from - beatEpsilon && point.beat <= to + beatEpsilon)
                    out.push_back ({ juce::jlimit (0.0, length, point.beat - from), point.value });

            if (! atSourceEnd && ! hasPointAt (to))
                out.push_back ({ length, Pattern::valueOn (points, to) });

            // At rest from end to end is what no curve at all means, and
            // writing one would make this piece differ from an identical piece
            // cut from where the curve had no points.
            if (std::all_of (out.begin(), out.end(),
                             [] (const Pattern::ControllerPoint& p) { return std::abs (p.value) < 1.0e-4f; }))
                continue;

            target.replaceControllerPoints (controller, 0.0, length, out, um);
        }
    }

    // Everything a pattern plays, as one string: equal strings, same content.
    // Beats are keyed so float noise does not count -- the pieces of a split
    // reach the same beat by different sums -- and everything else a note
    // carries goes in as it is, its lyric and play mode included. Made once
    // per pattern, so folding a few hundred pieces is a sort, not every pair.
    juce::String contentKey (const Pattern& pattern)
    {
        juce::StringArray notes;

        for (const auto& note : pattern.getNotes())
        {
            juce::String line;
            line << beatKey (note.getStart()) << ' ' << beatKey (note.getLength());

            juce::StringArray rest;

            for (int i = 0; i < note.state.getNumProperties(); ++i)
                if (const auto name = note.state.getPropertyName (i); name != ids::start && name != ids::length)
                    rest.add (name.toString() + "=" + note.state[name].toString());

            rest.sort (false);
            line << ' ' << rest.joinIntoString (" ");

            for (const auto& child : note.state)
                line << ' ' << child.toXmlString (juce::XmlElement::TextFormat().singleLine());

            notes.add (line);
        }

        notes.sort (false);

        juce::String key;
        key << beatKey (pattern.getLengthBeats()) << '\n' << notes.joinIntoString ("\n");

        for (auto controller : allControllers)
        {
            key << "\n#";

            for (const auto& point : pattern.getControllerPoints (controller))
                key << ' ' << beatKey (point.beat) << ':' << std::llround ((double) point.value / beatEpsilon);
        }

        return key;
    }

    bool isPlaced (const Playlist& playlist, const juce::String& patternId)
    {
        const auto clips = playlist.getClips();
        return std::any_of (clips.begin(), clips.end(),
                            [&patternId] (const PlaylistClip& c) { return c.getPatternId() == patternId; });
    }
} // namespace

namespace
{
    // A source's notes in start order, and its curves, read once for every
    // piece cut from it: a long part cut into hundreds of pieces would
    // otherwise walk all of its notes for each one -- and reading a curve
    // walks them too.
    struct SortedNotes
    {
        std::vector<Note> notes;
        std::vector<double> starts;
        double longest = 0.0;
        Curves curves;

        explicit SortedNotes (const Pattern& source) : notes (source.getNotes()), curves (curvesOf (source))
        {
            std::stable_sort (notes.begin(), notes.end(),
                              [] (const Note& a, const Note& b) { return a.getStart() < b.getStart(); });

            for (const auto& note : notes)
            {
                starts.push_back (note.getStart());
                longest = std::max (longest, note.getLength());
            }
        }
    };

    void copyNotes (const SortedNotes& source, double from, double to, bool atSourceEnd,
                    Pattern& target, juce::UndoManager* um)
    {
        // No note starting more than the longest note's length before the
        // stretch can reach into it.
        const auto first = std::lower_bound (source.starts.begin(), source.starts.end(),
                                             from - source.longest - beatEpsilon);

        for (auto i = (size_t) (first - source.starts.begin()); i < source.notes.size(); ++i)
        {
            const auto& note = source.notes[i];
            const auto start = note.getStart();
            const auto end = start + note.getLength();

            if (start >= to - beatEpsilon)
                break;

            if (end <= from + beatEpsilon)
                continue;

            const auto crossesFrom = start < from - beatEpsilon;
            const auto newStart = std::max (start, from) - from;
            const auto newEnd = (atSourceEnd ? end : std::min (end, to)) - from;

            if (crossesFrom && newEnd - newStart < minFragmentBeats)
                continue;

            // A copy of the whole node, so a note's lyric, play mode and the rest
            // come along without this having to know what they are.
            auto copy = note.state.createCopy();
            copy.setProperty (ids::start, Note::clampStart (newStart), nullptr);
            copy.setProperty (ids::length, Note::clampLength (newEnd - newStart), nullptr);
            target.state.appendChild (copy, um);
        }
    }

    void copySpan (const Pattern& source, const SortedNotes& notes, double from, double to,
                   Pattern& target, juce::UndoManager* um)
    {
        target.setLengthBeats (to - from, um);
        copyNotes (notes, from, to, to >= source.getLengthBeats() - beatEpsilon, target, um);
        copyCurves (notes.curves, source.getLengthBeats(), from, to, target, um);
    }

    // makeUniquePatternName's names, for many patterns in a row: the names
    // taken are gathered once instead of the whole list being searched for
    // every number tried for every piece.
    class PieceNamer
    {
    public:
        PieceNamer (const Generator& generator, const juce::String& nameStem) : stem (nameStem)
        {
            for (const auto& pattern : generator.getPatterns())
                taken.insert (pattern.getName());
        }

        juce::String next()
        {
            while (taken.count (stem + juce::String (number)) > 0)
                ++number;

            const auto name = stem + juce::String (number);
            taken.insert (name);
            return name;
        }

    private:
        juce::String stem;
        std::set<juce::String> taken;
        int number = 1;
    };
} // namespace

void copySpan (const Pattern& source, double from, double to, Pattern& target, juce::UndoManager* um)
{
    copySpan (source, SortedNotes (source), from, to, target, um);
}

Pattern withoutHead (const Pattern& source, double offset)
{
    Pattern rest { juce::ValueTree (ids::PATTERN) };
    const auto length = source.getLengthBeats();

    if (length - offset > beatEpsilon)
        copySpan (source, juce::jmax (0.0, offset), length, rest, nullptr);
    else
        rest.setLengthBeats (Pattern::minLengthBeats, nullptr);

    return rest;
}

namespace
{
    // One piece of a split, in time order. Either a run of the original
    // pattern -- whole repeats, and the shortened last one if the clip
    // already ended inside a repeat -- or a stretch of one cut repeat.
    struct Piece
    {
        double start = 0.0, length = 0.0;
        std::optional<std::pair<double, double>> span;   // in beats into the pattern
    };

    struct Plan
    {
        Generator generator;
        Pattern source;
        std::vector<Piece> pieces;
    };

    // The cuts a split can use, in order: each one far enough from the clip's
    // ends, from the cut kept before it and from the edges of its repeat that
    // no stretch it leaves is shorter than a pattern can be. A shorter one
    // would get a pattern of that minimum, and its placement would grow past
    // the next (spec/midiimport.qnt, splitPieces).
    std::vector<double> usableCuts (const std::vector<double>& cuts, double clipBegin, double clipEnd, double patternLength)
    {
        constexpr auto shortest = Pattern::minLengthBeats - beatEpsilon;
        std::vector<double> kept;
        double last = clipBegin;

        for (auto cut : cuts)
        {
            const auto phase = cut - std::floor ((cut + beatEpsilon) / patternLength) * patternLength;
            const auto onRepeatEdge = phase <= beatEpsilon || patternLength - phase <= beatEpsilon;

            if (cut - last >= shortest && clipEnd - cut >= shortest
                 && (onRepeatEdge || (phase >= shortest && patternLength - phase >= shortest)))
            {
                kept.push_back (cut);
                last = cut;
            }
        }

        return kept;
    }

    // What splitClip would make, without making it.
    std::optional<Plan> planSplit (const Song& song, const PlaylistClip& clip, std::vector<double> songBeats)
    {
        auto generator = song.findGenerator (clip.getGeneratorId());

        if (! generator)
            return std::nullopt;

        const auto source = generator->findPattern (clip.getPatternId());

        if (! source)
            return std::nullopt;

        const auto patternLength = source->getLengthBeats();
        const auto clipLength = clip.getLength (patternLength);
        const auto clipStart = clip.getStart();
        const auto offset = clip.getOffset();

        // One that leaves out its pattern's head repeats only the rest of it,
        // which no piece of the original can: such a clip is not cut. Played
        // once through, it is a stretch of its first repeat, begun late.
        if (offset > 0.0 && clipLength > clip.getPlayedLength (patternLength) + beatEpsilon)
            return std::nullopt;

        const auto clipEnd = offset + clipLength;

        // Cuts in beats from where the pattern starts -- the clip's own start
        // but for that offset -- inside the clip, in order, once each.
        std::vector<double> cuts;

        for (auto beat : songBeats)
            if (const auto local = beat - clipStart + offset; local > offset + beatEpsilon && local < clipEnd - beatEpsilon)
                cuts.push_back (local);

        std::sort (cuts.begin(), cuts.end());
        cuts.erase (std::unique (cuts.begin(), cuts.end(), near), cuts.end());
        cuts = usableCuts (cuts, offset, clipEnd, patternLength);

        if (cuts.empty() || cuts.size() >= (size_t) maxPieces)
            return std::nullopt;

        const auto repeatOf = [patternLength] (double beat)
        {
            return (long long) std::floor ((beat + beatEpsilon) / patternLength);
        };

        // The repeats a cut lands inside. Those are the ones that become new
        // patterns; a cut on a repeat's first beat splits nothing of the pattern.
        std::set<long long> cutRepeats;

        for (auto cut : cuts)
            if (const auto phase = cut - (double) repeatOf (cut) * patternLength;
                phase > beatEpsilon && phase < patternLength - beatEpsilon)
                cutRepeats.insert (repeatOf (cut));

        std::vector<Piece> pieces;
        std::vector<double> bounds { offset };
        bounds.insert (bounds.end(), cuts.begin(), cuts.end());
        bounds.push_back (clipEnd);

        for (size_t i = 0; i + 1 < bounds.size(); ++i)
        {
            const auto segmentEnd = bounds[i + 1];
            std::optional<Piece> run;

            for (auto at = bounds[i]; at < segmentEnd - beatEpsilon;)
            {
                const auto repeat = repeatOf (at);
                const auto repeatStart = (double) repeat * patternLength;
                const auto until = std::min (segmentEnd, repeatStart + patternLength);

                if (cutRepeats.count (repeat) > 0)
                {
                    if (run)
                        pieces.push_back (*std::exchange (run, std::nullopt));

                    pieces.push_back ({ at, until - at,
                                        std::make_pair (juce::jlimit (0.0, patternLength, at - repeatStart),
                                                        juce::jlimit (0.0, patternLength, until - repeatStart)) });
                }
                else if (run)
                {
                    run->length += until - at;
                }
                else
                {
                    run = Piece { at, until - at, std::nullopt };
                }

                at = until;
            }

            if (run)
                pieces.push_back (*run);
        }

        if (pieces.size() > (size_t) maxPieces)
            return std::nullopt;

        return Plan { *generator, *source, std::move (pieces) };
    }
} // namespace

bool wouldSplit (const Song& song, const PlaylistClip& clip, std::vector<double> songBeats)
{
    return planSplit (song, clip, std::move (songBeats)).has_value();
}

std::optional<SplitResult> splitClip (const Song& song, const PlaylistClip& clip, std::vector<double> songBeats,
                                      juce::UndoManager* um)
{
    auto plan = planSplit (song, clip, std::move (songBeats));

    if (! plan)
        return std::nullopt;

    auto generator = std::optional<Generator> (plan->generator);
    const auto source = std::optional<Pattern> (plan->source);
    const auto& pieces = plan->pieces;
    const auto patternLength = source->getLengthBeats();
    const auto clipStart = clip.getStart() - clip.getOffset();

    SplitResult result;
    auto playlist = song.getPlaylist();
    const auto transpose = clip.getTranspose();

    // Cut repeats at the same places are the same notes, so a repeating clip
    // cut in several of its repeats makes each piece once.
    std::map<std::pair<long long, long long>, Pattern> made;
    auto previous = *source;
    const SortedNotes sourceNotes (*source);
    PieceNamer namer (*generator, patternStemForCopy (source->getName()));

    std::vector<std::pair<double, std::pair<Pattern, ClipPlacement>>> placements;

    for (const auto& piece : pieces)
    {
        ClipPlacement placement;
        placement.transpose = transpose;

        if (piece.span)
        {
            const auto [from, to] = *piece.span;
            const auto key = std::make_pair (beatKey (from), beatKey (to));
            auto found = made.find (key);

            if (found == made.end())
            {
                auto pattern = generator->addPatternAfter (previous, namer.next(), to - from, um);
                copySpan (*source, sourceNotes, from, to, pattern, um);
                previous = pattern;
                result.createdPatterns.push_back (pattern);
                found = made.emplace (key, pattern).first;
            }

            placements.push_back ({ clipStart + piece.start, { found->second, placement } });
        }
        else
        {
            if (! near (piece.length, patternLength))
                placement.length = piece.length;

            placements.push_back ({ clipStart + piece.start, { *source, placement } });
        }
    }

    playlist.removeClip (clip, um);

    for (const auto& [start, what] : placements)
        result.clips.push_back (playlist.addClip (*generator, what.first, start, what.second, um));

    if (! isPlaced (playlist, source->getId()) && generator->getNumPatterns() > 1)
    {
        generator->removePattern (*source, um);
        result.removedSource = true;
    }

    return result;
}

bool haveSameContent (const Pattern& a, const Pattern& b)
{
    return contentKey (a) == contentKey (b);
}

int mergeIdenticalPatterns (const Song& song, const Generator& generator, const std::vector<Pattern>& candidates,
                            juce::UndoManager* um)
{
    auto owner = generator;
    std::set<juce::String> candidateIds;

    for (const auto& candidate : candidates)
        candidateIds.insert (candidate.getId());

    // Each candidate pattern's placements, found once rather than per fold.
    std::map<juce::String, std::vector<PlaylistClip>> placements;

    for (const auto& clip : song.getPlaylist().getClips())
        if (clip.getGeneratorId() == owner.getId() && candidateIds.count (clip.getPatternId()) > 0)
            placements[clip.getPatternId()].push_back (clip);

    std::map<juce::String, juce::String> keptByContent;   // content key -> pattern id
    int removed = 0;

    for (const auto& pattern : owner.getPatterns())
    {
        if (candidateIds.count (pattern.getId()) == 0)
            continue;

        const auto [kept, isFirst] = keptByContent.emplace (contentKey (pattern), pattern.getId());

        if (isFirst)
            continue;

        for (auto& clip : placements[pattern.getId()])
            clip.setPatternId (kept->second, um);

        owner.removePattern (pattern, um);
        ++removed;
    }

    return removed;
}

} // namespace carve::model::patternsplit

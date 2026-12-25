#include "VisualNotes.h"

#include "PatternSplit.h"
#include "voice/Voicebank.h"
#include "voice/VocalScore.h"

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

    using Mouth = visual::MouthShape;

    // A vowel as the lyrics' reader has it (voice::vocal::Mora::v) as a mouth
    // seen from outside.
    Mouth mouthOf (char v)
    {
        using namespace voice::vocal;

        switch (v)
        {
            case 'a':  return Mouth::a;
            case 'i':  return Mouth::i;
            case 'u':  return Mouth::u;
            case 'e':  return Mouth::e;
            case 'o':  return Mouth::o;

            case enVowelChar (vAA): case enVowelChar (vAE): case enVowelChar (vAH):                          return Mouth::a;
            case enVowelChar (vIY): case enVowelChar (vIH):                                                  return Mouth::i;
            case enVowelChar (vUW): case enVowelChar (vUH):                                                  return Mouth::u;
            case enVowelChar (vEH): case enVowelChar (vEYs): case enVowelChar (vAX): case enVowelChar (vER):  return Mouth::e;
            case enVowelChar (vAO): case enVowelChar (vOWs):                                                 return Mouth::o;

            default:   return Mouth::closed;   // ん, っ
        }
    }

    // Hangul, which that reader does not take: its vowel is worked out from
    // where the syllable is in Unicode.
    std::optional<Mouth> hangulMouth (const juce::String& lyric)
    {
        const auto c = lyric.getLastCharacter();

        if (c < 0xac00 || c > 0xd7a3)
            return {};

        // ㅏㅐㅑㅒㅓㅔㅕㅖㅗㅘㅙㅚㅛㅜㅝㅞㅟㅠㅡㅢㅣ
        return mouthOf ("aeaeoeoeoaeeouoeiuuii"[(c - 0xac00) / 28 % 21]);
    }

    bool isPlainText (const juce::String& lyric)
    {
        for (auto c = lyric.getCharPointer(); ! c.isEmpty(); ++c)
            if (*c > 0x7f)
                return false;

        return true;
    }

    // A voicebank may be an English one, which only its words tell here:
    // letters that are no romaji, and no kana beside them (R and br, for a
    // rest and a breath, are in Japanese parts too).
    bool isEnglish (const std::vector<Note>& notes, voice::lyrics::Reading reading)
    {
        if (reading != voice::lyrics::Reading::voicebank)
            return reading == voice::lyrics::Reading::english;

        bool found = false;

        for (const auto& note : notes)
        {
            const auto lyric = shownLyric (note.getLyric());

            if (! isPlainText (lyric))
                return false;

            found = found || (lyric.length() > 2 && voice::romajiToKana (lyric).isEmpty());
        }

        return found;
    }

    // What of a voicebank's alias is sung: "a か" and "か_C4" are か, and one
    // that is no syllable (R, br, 息) is a breath with the mouth shut.
    juce::String sungLyric (const juce::String& lyric)
    {
        const auto shut = juce::String (juce::CharPointer_UTF8 ("っ"));
        auto sung = shownLyric (lyric);

        if (isPlainText (sung))
            return sung.isEmpty() || voice::romajiToKana (sung).isNotEmpty() ? sung : shut;

        while (sung.getLastCharacter() <= 0x7f)
            sung = sung.dropLastCharacters (1);

        return sung;
    }

    // One repeat's notes as mouths, from the sounds the lyrics are read as:
    // the vowels, the lips shut for a moment before a ま, ば or ぱ, and any
    // other consonant sung through whatever the mouth was at.
    void addMouths (std::vector<VisualMouth>& mouths, const std::vector<Note>& notes, voice::lyrics::Reading reading,
                    double origin, double msPerBeat)
    {
        using Kind = voice::vocal::PhoneSpan::Kind;
        using voice::vocal::Cons;

        const auto beats = [&] (double seconds) { return origin + seconds * 1000.0 / msPerBeat; };
        const auto add = [&] (double from, double to, Mouth shape)
        {
            if (to > from)
                mouths.push_back ({ from, to, shape });
        };

        const auto english = isEnglish (notes, reading);
        std::vector<voice::vocal::PartNote> sung;

        for (const auto& note : notes)
            sung.push_back ({ note.getStart() * msPerBeat / 1000.0, note.getLength() * msPerBeat / 1000.0, note.getPitch(),
                              note.getVelocity(), (english ? note.getLyric() : sungLyric (note.getLyric())).toStdString() });

        // The pitch and the loudness move no lips: any centre and strength do.
        const auto spans = voice::vocal::describePart (sung, 60.0, 1.0, 1.0, english);

        for (size_t i = 0; i < notes.size() && i < spans.size(); ++i)
        {
            const auto end = origin + notes[i].getStart() + notes[i].getLength();

            if (spans[i].empty())
            {
                if (const auto shape = hangulMouth (notes[i].getLyric()))
                    add (origin + notes[i].getStart(), end, *shape);

                continue;
            }

            for (const auto& span : spans[i])
            {
                const auto from = beats (span.start), to = juce::jmin (beats (span.end), end);

                if (span.v == 'Q')
                {
                    add (from, to, Mouth::closed);
                }
                else if (span.kind == Kind::consonant)
                {
                    if (span.c == Cons::m || span.c == Cons::b || span.c == Cons::p)
                        add (from, to, Mouth::closed);
                    else if (! mouths.empty() && from <= mouths.back().end + epsilon)
                        mouths.back().end = juce::jmax (mouths.back().end, to);
                }
                else if (span.v2 != 0)
                {
                    // A diphthong gets where it goes past the middle.
                    const auto turn = from + (to - from) * 0.6;
                    add (from, turn, mouthOf (span.v));
                    add (turn, to, mouthOf (span.v2));
                }
                else
                {
                    add (from, to, mouthOf (span.v));
                }
            }
        }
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

    // In order, each until the next one: two clips can overlap, and a part
    // can sing chords, with the one mouth.
    void settleMouths (std::vector<VisualMouth>& mouths)
    {
        std::stable_sort (mouths.begin(), mouths.end(), [] (const VisualMouth& a, const VisualMouth& b) { return a.start < b.start; });

        for (size_t i = 0; i + 1 < mouths.size(); ++i)
            mouths[i].end = juce::jmin (mouths[i].end, mouths[i + 1].start);
    }

    void addPlacement (VisualPart& part, const Song& song, const Pattern& pattern, const singing::LineVoice* voice,
                       const GeneratorTypeInfo& type,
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

            if (type.singsLyrics)
                addMouths (part.mouths, notes, type.lyricReading, origin, 60000.0 / juce::jmax (1.0, song.getTempoAt (origin)));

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
                          voice ? &*voice : nullptr, generator.getTypeInfo(), clip.getStart(), clipLength, patternLength, clip.getTranspose());
        }

        std::stable_sort (part.notes.begin(), part.notes.end(), [] (const VisualNote& a, const VisualNote& b) { return a.start < b.start; });
        std::stable_sort (part.lines.begin(), part.lines.end(),
                          [] (const VisualSungLine& a, const VisualSungLine& b) { return a.origin < b.origin; });
        settleMouths (part.mouths);
        parts.push_back (std::move (part));
    }

    return parts;
}

visual::MouthShape VisualPart::getMouthAt (double beat) const
{
    const auto next = std::upper_bound (mouths.begin(), mouths.end(), beat, [] (double b, const VisualMouth& m) { return b < m.start; });
    return next != mouths.begin() && beat < std::prev (next)->end ? std::prev (next)->shape : visual::MouthShape::closed;
}

const VisualPart* findSinger (const std::vector<VisualPart>& parts)
{
    const auto found = std::find_if (parts.begin(), parts.end(), [] (const VisualPart& part) { return part.heard && ! part.mouths.empty(); });
    return found != parts.end() ? &*found : nullptr;
}

} // namespace carve::model

#include "ClipContent.h"

#include "model/Singing.h"

namespace carve::sync::detail
{

std::vector<WantedTrigger> wantedTriggersFor (plugins::UtauSinger& singer, const model::Pattern& pattern,
                                              double patternLength, double clipLength, int transpose,
                                              double clipStartBeat, const TempoSequence& tempo)
{
    std::vector<WantedTrigger> wanted;
    const auto notes = model::singing::inSingingOrder (pattern.getNotes());
    const auto bank = singer.getVoicebank();

    // The pitch drawn over the notes, read through for every note that
    // sounds near it (UtauPlugin::NoteContext::drawnPitch).
    const auto drawnPitch = pattern.getControllerPoints (model::Pattern::Controller::singPitch);

    auto secondsAt = [&] (double clipBeat)
    {
        return tempo.toSeconds (clipStartBeat + clipBeat);
    };

    struct Placed
    {
        double start, length;
        int pitch, colour, velocity;
        juce::String lyric;
        plugins::UtauSinger::Timing timing;
        int vibrato, portamentoMs;
    };

    using SingParam = model::Note::SingParam;

    // Which notes follow on from which: model::singing::linksOf, shared
    // with the phoneme band, the roll's sung line and its marking of
    // notes the voicebank cannot sing.
    constexpr int maxRepeats = 512;

    for (int repeat = 0; repeat < maxRepeats; ++repeat)
    {
        const auto offset = repeat * patternLength;

        if (offset >= clipLength - 1.0e-9)
            break;

        // Each repeat is sung on its own: its first note starts a phrase
        // whatever the last one of the repeat before did, so every repeat
        // is the same snippets and a loop costs one pattern's synthesis.
        std::vector<Placed> placed;

        for (const auto& note : notes)
        {
            const auto start = offset + note.getStart();

            if (start >= clipLength - 1.0e-9)
                continue;

            placed.push_back ({ start, std::min (note.getLength(), clipLength - start),
                                model::Note::clampPitch (note.getPitch() + transpose),
                                bank != nullptr ? model::singing::colourOf (*bank, note, singer.getVoiceColour()) : 0,
                                note.getVelocity(), note.getLyric(),
                                { note.getSingParam (SingParam::consonant), note.getSingParam (SingParam::preutter),
                                  note.getSingParam (SingParam::overlap) },
                                note.getSingParam (SingParam::vibrato), note.getSingParam (SingParam::portamento) });
        }

        // Which note each carries on from and into: a chord's top joins
        // the line, the rest of it is sung on its own (model::singing::linksOf).
        const auto links = model::singing::linksOf (placed.size(), [&] (size_t i) { return placed[i].start; },
                                                    [&] (size_t i) { return placed[i].length; });

        // An English or Korean bank sings a note from several recordings,
        // and where each goes depends on the notes around it: placed for
        // the whole repeat at once (voice::utau::phonesFor).
        std::vector<voice::arpasing::NotePhones> phones;

        if (bank != nullptr && bank->singsPhones())
        {
            std::vector<voice::arpasing::SungNote> sung;

            for (const auto& note : placed)
            {
                const auto startMs = secondsAt (note.start) * 1000.0;
                sung.push_back ({ note.lyric, startMs, secondsAt (note.start + note.length) * 1000.0 - startMs, false,
                                 note.pitch, note.colour });
            }

            phones = model::singing::phonesFor (*bank, sung, links);
        }

        for (size_t i = 0; i < placed.size(); ++i)
        {
            const auto& note = placed[i];
            const auto startSec = secondsAt (note.start);

            plugins::UtauSinger::NoteContext context;
            context.lyric = note.lyric;
            context.pitch = note.pitch;
            context.colour = note.colour;
            context.velocity = note.velocity;
            context.lengthSec = secondsAt (note.start + note.length) - startSec;
            context.timing = note.timing;
            context.vibrato = note.vibrato;
            context.portamentoMs = note.portamentoMs;

            if (! phones.empty())
            {
                if (phones[i].phones.empty())
                    continue;

                context.phones = phones[i];
            }

            const auto& link = links[i];

            if (link.before)
                context.pitchBefore = placed[*link.before].pitch;

            if (link.after)
                context.pitchAfter = placed[*link.after].pitch;

            if (link.previous)
            {
                const auto& previous = placed[*link.previous];
                context.hasPrevious = true;
                context.previousLyric = previous.lyric;
                context.previousPitch = previous.pitch;
                context.previousLengthSec = secondsAt (previous.start + previous.length) - secondsAt (previous.start);
            }

            if (link.next)
            {
                const auto& next = placed[*link.next];
                context.hasNext = true;
                context.nextLyric = next.lyric;
                context.nextPitch = next.pitch;
                context.nextColour = next.colour;
                context.nextStartSec = secondsAt (next.start) - startSec;
                context.nextTiming = next.timing;
                context.nextPortamentoMs = next.portamentoMs;
            }

            if (! drawnPitch.empty())
            {
                const auto patternBeatAt = [&tempo, clipStartBeat, offset] (double sec)
                {
                    return tempo.toBeats (sec) - clipStartBeat - offset;
                };

                context.drawnPitch = [&drawnPitch, patternBeatAt, startSec] (double secFromStart)
                {
                    return (double) model::Pattern::valueOn (drawnPitch, patternBeatAt (startSec + secFromStart));
                };

                // What the curve is within the note's window: its ends,
                // and every point between them.
                const auto from = patternBeatAt (startSec - plugins::UtauSinger::pitchLookBehindSec);
                const auto to = patternBeatAt (startSec + plugins::UtauSinger::pitchWindowEndSec (context));
                std::uint64_t h = 1469598103934665603ull;
                auto mix = [&h] (double v) { h = (h ^ (std::uint64_t) std::llround (v * 1.0e6)) * 1099511628211ull; };

                mix (model::Pattern::valueOn (drawnPitch, from));
                mix (model::Pattern::valueOn (drawnPitch, to));

                // In beat order, so only the window's own points are looked at.
                auto point = std::upper_bound (drawnPitch.begin(), drawnPitch.end(), from,
                                               [] (double b, const model::Pattern::ControllerPoint& p) { return b < p.beat; });

                for (; point != drawnPitch.end() && point->beat < to; ++point)
                {
                    mix (point->beat - from);   // where it is in the window, so a moved note is a new one
                    mix (point->value);
                }

                context.pitchFingerprint = h;
            }

            const auto prepared = singer.prepare (context);

            if (prepared.id < 0)
                continue;

            // Where a sound starts, in the clip's beats. A lead-in that
            // would start before the clip does starts with the clip
            // instead, that far into the note's sound.
            auto trigger = [&] (int id, double soundStartSec)
            {
                const auto clipStartSec = secondsAt (0.0);
                double triggerBeat = 0.0, skipSec = 0.0;

                if (soundStartSec < clipStartSec)
                    skipSec = clipStartSec - soundStartSec;
                else
                    triggerBeat = tempo.toBeats (soundStartSec) - clipStartBeat;

                const auto message = plugins::UtauSinger::createTrigger (id, skipSec);
                wanted.push_back ({ juce::jmax (0.0, triggerBeat),
                                    juce::MemoryBlock (message.getSysExData(), (size_t) message.getSysExDataSize()) });
            };

            trigger (prepared.id, startSec - prepared.leadSec);

            for (const auto& piece : prepared.more)
                trigger (piece.id, startSec + piece.atSec);
        }
    }

    std::stable_sort (wanted.begin(), wanted.end(), [] (const WantedTrigger& a, const WantedTrigger& b)
    {
        return a.startBeats < b.startBeats;
    });

    return wanted;
}

// The modelled singer's clips, likewise triggers in place of notes, but a
// part at a time: how a note is sung depends on its whole phrase, so the
// singer plans each repeat of a clip's notes together (see
// VocalModelSinger). The part is keyed by the clip and the repeat, so the
// same notes in the same place keep their ids, and an edit to them changes
// what the ids sing rather than the clip.
std::vector<WantedTrigger> wantedVocalTriggersFor (plugins::VocalModelSinger& singer, const model::Pattern& pattern,
                                                   double patternLength, double clipLength, int transpose,
                                                   double clipStartBeat, const TempoSequence& tempo,
                                                   const juce::String& clipKey)
{
    std::vector<WantedTrigger> wanted;
    const auto notes = model::singing::inSingingOrder (pattern.getNotes());

    auto secondsAt = [&] (double clipBeat)
    {
        return tempo.toSeconds (clipStartBeat + clipBeat);
    };

    // The pitch drawn over the notes, on each repeat's own clock. The curve is
    // straight in beats: read often enough that a tempo change between two of
    // its points leaves it where it is drawn.
    const auto drawnPitch = pattern.getControllerPoints (model::Pattern::Controller::singPitch);

    auto drawnFrom = [&] (double offset)
    {
        constexpr double step = 1.0 / 16.0;
        std::vector<voice::vocal::Bend> drawn;

        for (size_t i = 0; i < drawnPitch.size(); ++i)
        {
            const auto beat = drawnPitch[i].beat;
            drawn.push_back ({ secondsAt (offset + beat), (double) drawnPitch[i].value });

            if (i + 1 < drawnPitch.size())
                for (int k = 1; beat + k * step < drawnPitch[i + 1].beat; ++k)
                    drawn.push_back ({ secondsAt (offset + beat + k * step),
                                       (double) model::Pattern::valueOn (drawnPitch, beat + k * step) });
        }

        return drawn;
    };

    const auto clipStartSec = secondsAt (0.0);
    constexpr int maxRepeats = 512;

    for (int repeat = 0; repeat < maxRepeats; ++repeat)
    {
        const auto offset = repeat * patternLength;

        if (offset >= clipLength - 1.0e-9)
            break;

        std::vector<voice::vocal::PartNote> part;

        for (const auto& note : notes)
        {
            const auto start = offset + note.getStart();

            if (start >= clipLength - 1.0e-9)
                continue;

            voice::vocal::PartNote placed;
            placed.start = secondsAt (start);
            placed.length = secondsAt (std::min (start + note.getLength(), clipLength)) - placed.start;
            placed.midi = model::Note::clampPitch (note.getPitch() + transpose);
            placed.velocity = note.getVelocity();
            placed.lyric = note.getLyric().toStdString();
            part.push_back (placed);
        }

        const auto prepared = singer.preparePart (clipKey + "#" + juce::String (repeat), part, drawnFrom (offset));

        for (size_t i = 0; i < part.size() && i < prepared.size(); ++i)
        {
            if (prepared[i].id < 0)
                continue;

            // Where its first movement is, in the clip's beats; a lead-in
            // that would start before the clip does starts with the clip
            // instead, that far into it.
            const auto soundStartSec = part[i].start - prepared[i].leadSec;
            double triggerBeat = 0.0, skipSec = 0.0;

            if (soundStartSec < clipStartSec)
                skipSec = clipStartSec - soundStartSec;
            else
                triggerBeat = tempo.toBeats (soundStartSec) - clipStartBeat;

            const auto message = plugins::VocalModelKernel::createTrigger (prepared[i].id, skipSec);
            wanted.push_back ({ juce::jmax (0.0, triggerBeat),
                                juce::MemoryBlock (message.getSysExData(), (size_t) message.getSysExDataSize()) });
        }
    }

    std::stable_sort (wanted.begin(), wanted.end(), [] (const WantedTrigger& a, const WantedTrigger& b)
    {
        return a.startBeats < b.startBeats;
    });

    return wanted;
}

// A break slicer's clips: its notes, with every roll (Note::getRetrigger)
// written out as the notes it plays, louder or softer along a crescendo
// and higher or lower along a climb (Note::getRollStep) -- so a roll lands on the song's
// beats at any tempo, exactly as drawn ones would -- and a trigger in
// front of each note that plays its slice some way other than forwards,
// or tuned up or down.
// The trigger names the mode, the note it is for, and how long that note
// lasts in seconds, which a tape stop and a scratch need from the start
// and a note-on cannot say (see BreakPlugin::PlayTrigger).
void wantedBreakContentFor (const model::Pattern& pattern, double patternLength, double clipLength,
                            int transpose, double clipStartBeat, const TempoSequence& tempo,
                            std::vector<WantedNote>& notes, std::vector<WantedTrigger>& triggers)
{
    auto secondsAt = [&] (double clipBeat)
    {
        return tempo.toSeconds (clipStartBeat + clipBeat);
    };

    constexpr int maxRepeats = 512;

    // A roll at 1/64 over a long note in a long loop is a lot of notes;
    // past this the rest of the clip plays without them rather than the
    // sync grinding.
    constexpr size_t maxNotes = 20000;

    for (int repeat = 0; repeat < maxRepeats; ++repeat)
    {
        const auto offset = repeat * patternLength;

        if (offset >= clipLength - 1.0e-9)
            break;

        for (const auto& note : pattern.getNotes())
        {
            const auto noteStart = offset + note.getStart();

            if (noteStart >= clipLength - 1.0e-9)
                continue;

            const auto noteEnd = std::min (noteStart + note.getLength(), clipLength);
            const auto pitch = model::Note::clampPitch (note.getPitch() + transpose);
            const auto mode = note.getPlayMode();
            const auto division = note.getRetrigger();
            const auto step = division > 0 ? 1.0 / division : noteEnd - noteStart;
            const auto tune = note.getTune();
            const auto climb = division > 0 ? note.getRollStep() : 0;

            // How many restarts the roll makes, for its dynamics.
            const auto count = juce::jmax (1, (int) std::ceil ((noteEnd - noteStart) / step - 1.0e-9));
            int index = 0;

            for (auto start = noteStart; start < noteEnd - 1.0e-9 && notes.size() < maxNotes; start += step, ++index)
            {
                const auto length = std::min (step, noteEnd - start);
                notes.push_back ({ pitch, start, length,
                                   model::Note::rollVelocity (note.getVelocity(), note.getRollDynamics(), index, count) });

                const auto restartTune = model::Note::rollTune (tune, climb, index);

                if (mode != model::Note::PlayMode::forward || restartTune != 0)
                {
                    const auto ms = juce::jlimit (1, (1 << 21) - 1,
                                                  juce::roundToInt ((secondsAt (start + length) - secondsAt (start)) * 1000.0));
                    juce::MemoryBlock payload;

                    for (auto byte : { plugins::BreakPlugin::sysexId[0], plugins::BreakPlugin::sysexId[1],
                                       plugins::BreakPlugin::sysexId[2],
                                       (uint8_t) mode, (uint8_t) pitch,
                                       (uint8_t) ((ms >> 14) & 0x7f), (uint8_t) ((ms >> 7) & 0x7f),
                                       (uint8_t) (ms & 0x7f), (uint8_t) (64 + restartTune) })
                        payload.append (&byte, 1);

                    // A buzz says what it sounds and where it starts
                    // from: a ramp from a sixteenth-note roll at the
                    // tempo the note starts in, in tenths of a hertz.
                    if (mode == model::Note::PlayMode::buzz)
                    {
                        const auto target = juce::MidiMessage::getMidiNoteInHertz (note.getBuzzPitch());
                        const auto sixteenth = secondsAt (start + 0.25) - secondsAt (start);
                        const auto from = note.isBuzzRamped() && sixteenth > 0.0 ? 1.0 / sixteenth : target;
                        const auto tenths = juce::jlimit (1, (1 << 21) - 1, juce::roundToInt (from * 10.0));

                        for (auto byte : { (uint8_t) note.getBuzzPitch(),
                                           (uint8_t) ((tenths >> 14) & 0x7f), (uint8_t) ((tenths >> 7) & 0x7f),
                                           (uint8_t) (tenths & 0x7f) })
                            payload.append (&byte, 1);
                    }

                    triggers.push_back ({ start, std::move (payload) });
                }
            }
        }
    }
}

// An electric bass's clips. The notes as drawn, with three adjustments
// for how a note is reached (model::Note::getTechnique):
//
//   * a note slid to has its note-on brought forward by the slide's
//     length (Note::getSlideLength), so the slide leaves the note before
//     that early and lands on this note's own beat;
//   * the note a hammer-on or slide leaves from is held until the next
//     note starts -- the finger never leaves the string, and a note-off
//     in the gap would let it go quiet just before it carries on (gaps
//     over a beat are left alone: that far apart, it is a new phrase);
//   * in front of every note reached some way other than plucked as
//     usual, a trigger saying how, which note it is for and, for a slide,
//     how long it takes in milliseconds at the tempo it starts in
//     (see ElectricBassPlugin::sysexId).
void wantedBassContentFor (const model::Pattern& pattern, double patternLength, double clipLength,
                           int transpose, double clipStartBeat, const TempoSequence& tempo,
                           std::vector<WantedNote>& notes, std::vector<WantedTrigger>& triggers)
{
    using Technique = model::Note::Technique;

    auto secondsAt = [&] (double clipBeat)
    {
        return tempo.toSeconds (clipStartBeat + clipBeat);
    };

    struct Entry
    {
        WantedNote note;
        Technique technique;
        double slideLength;   // beats
        double slideOut;      // signed beats, 0 for none
        double drawnEnd;      // where the note ended as drawn
        bool carriedOn = false;   // a hammer or slide leaves from it
    };

    std::vector<Entry> entries;
    constexpr int maxRepeats = 512;

    for (int repeat = 0; repeat < maxRepeats; ++repeat)
    {
        const auto offset = repeat * patternLength;

        if (offset >= clipLength - 1.0e-9)
            break;

        for (const auto& note : pattern.getNotes())
        {
            const auto start = offset + note.getStart();

            if (start >= clipLength - 1.0e-9)
                continue;

            entries.push_back ({ { model::Note::clampPitch (note.getPitch() + transpose), start,
                                   std::min (note.getLength(), clipLength - start), note.getVelocity() },
                                 note.getTechnique(), note.getSlideLength(), note.getSlideOut(),
                                 start + std::min (note.getLength(), clipLength - start) });
        }
    }

    // Stable: which of two notes on one beat comes first is heard, and a
    // plain sort leaves that to each platform's standard library.
    std::stable_sort (entries.begin(), entries.end(),
                      [] (const Entry& a, const Entry& b) { return a.note.startBeats < b.note.startBeats; });

    constexpr double maxGapBeats = 1.0;

    // Slides first: they move their notes' note-ons, which decide which
    // note is the one before which. A slide never leaves before the note
    // it leaves from has started.
    for (size_t i = 0; i < entries.size(); ++i)
    {
        auto& e = entries[i];

        if (e.technique != Technique::slide)
            continue;

        const Entry* before = nullptr;

        for (const auto& other : entries)
            if (other.note.startBeats < e.note.startBeats - 1.0e-9
                 && (before == nullptr || other.note.startBeats > before->note.startBeats))
                before = &other;

        // Nothing to slide from, or too far back to still be ringing:
        // left where it is, so it is plucked on its beat rather than early.
        if (before == nullptr
             || e.note.startBeats - (before->note.startBeats + before->note.lengthBeats) > maxGapBeats)
        {
            e.slideLength = 0.0;
            continue;
        }

        const auto length = std::min (e.slideLength, e.note.startBeats - before->note.startBeats - 1.0e-3);

        if (length <= 0.0)
        {
            e.slideLength = 0.0;
            continue;
        }

        e.note.startBeats -= length;
        e.note.lengthBeats += length;
        e.slideLength = length;
    }

    for (size_t i = 0; i < entries.size(); ++i)
    {
        const auto& e = entries[i];

        if (e.technique == Technique::hammer || e.technique == Technique::slide)
        {
            // Hold the note before (the one that starts last before this
            // one does) up to this one.
            Entry* before = nullptr;

            for (auto& other : entries)
                if (other.note.startBeats < e.note.startBeats - 1.0e-9
                     && (before == nullptr || other.note.startBeats > before->note.startBeats))
                    before = &other;

            if (before != nullptr)
            {
                if (const auto gap = e.note.startBeats - (before->note.startBeats + before->note.lengthBeats);
                    gap > 0.0 && gap <= maxGapBeats)
                    before->note.lengthBeats = e.note.startBeats - before->note.startBeats;

                // The string carries on into this note, so it is not slid
                // off into nothing as well.
                if (e.note.startBeats - before->drawnEnd <= maxGapBeats)
                    before->carriedOn = true;
            }
        }
    }

    for (const auto& e : entries)
    {
        notes.push_back (e.note);

        // A slide out: a trigger part-way through the note, the slide's
        // length before it ends as drawn, saying which way and how long
        // (technique number 4, then the direction as 1 up / 0 down).
        if (std::abs (e.slideOut) > 0.0 && ! e.carriedOn)
        {
            const auto length = std::min (std::abs (e.slideOut), e.drawnEnd - e.note.startBeats);
            const auto at = e.drawnEnd - length;
            const auto ms = juce::jlimit (1, (1 << 21) - 1, juce::roundToInt ((secondsAt (e.drawnEnd) - secondsAt (at)) * 1000.0));
            juce::MemoryBlock payload;

            for (auto byte : { plugins::ElectricBassPlugin::sysexId[0], plugins::ElectricBassPlugin::sysexId[1],
                               plugins::ElectricBassPlugin::sysexId[2], (uint8_t) 4, (uint8_t) e.note.pitch,
                               (uint8_t) (e.slideOut > 0.0 ? 1 : 0),
                               (uint8_t) ((ms >> 14) & 0x7f), (uint8_t) ((ms >> 7) & 0x7f), (uint8_t) (ms & 0x7f) })
                payload.append (&byte, 1);

            if (length > 0.0)
                triggers.push_back ({ at, std::move (payload) });
        }

        if (e.technique == Technique::automatic)
            continue;

        const auto start = e.note.startBeats;
        const auto ms = e.technique == Technique::slide && e.slideLength > 0.0
                          ? juce::jlimit (1, (1 << 21) - 1,
                                          juce::roundToInt ((secondsAt (start + e.slideLength) - secondsAt (start)) * 1000.0))
                          : 0;
        juce::MemoryBlock payload;

        for (auto byte : { plugins::ElectricBassPlugin::sysexId[0], plugins::ElectricBassPlugin::sysexId[1],
                           plugins::ElectricBassPlugin::sysexId[2], (uint8_t) e.technique, (uint8_t) e.note.pitch,
                           (uint8_t) ((ms >> 14) & 0x7f), (uint8_t) ((ms >> 7) & 0x7f), (uint8_t) (ms & 0x7f) })
            payload.append (&byte, 1);

        triggers.push_back ({ start, std::move (payload) });
    }
}

} // namespace carve::sync::detail

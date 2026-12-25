#include "MidiPatternIO.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "voice/Voicebank.h"

namespace carve::model::midiio
{

namespace
{
    // Beats are doubles all the way through, so every comparison against a bar
    // or a note end needs a hair of slack.
    constexpr double beatEpsilon = 1.0e-6;

    // Nothing may be written with no duration at all: a zero-length note is
    // one the piano roll cannot grab and the engine never sounds. Comfortably
    // above Note::minLengthBeats, which is the floor the model itself keeps.
    constexpr double minNoteLengthBeats = 1.0 / 64.0;

    // A meta event's text. The format says nothing of its encoding: UTF-8 from
    // newer programs, Shift_JIS in Japanese files, anything at all in a
    // broken one. Not MidiMessage::getTextFromTextMetaEvent, which takes the
    // bytes for UTF-8 unchecked: String::trim, stepping back over bytes that
    // are not, passes the start of the text and copies a negative length.
    juce::String textOf (const juce::MidiMessage& message)
    {
        return voice::decodeVoicebankText ({ message.getMetaEventData(), (size_t) message.getMetaEventLength() });
    }

    // What a note-on with no note-off gets. A sixteenth is short enough to
    // read as the broken note it came from rather than to drone over the
    // pattern -- and files with hanging notes are broken, not unusual.
    constexpr double unmatchedNoteLengthBeats = 0.25;

    constexpr int trackNameMetaEventType = 3;

    // A time signature's denominator is stored as a power of two: 6 is 1/64.
    constexpr int maxDenominatorPower = 6;

    // Exports go out on channel 1. A pattern plays one generator, so there is
    // nothing for the other fifteen channels to mean.
    constexpr int exportChannel = 1;
} // namespace

bool writePattern (const Pattern& pattern, const juce::File& destination,
                   double tempoBpm, TimeSignature timeSig)
{
    juce::MidiMessageSequence track;
    const auto ticks = [] (double beats) { return beats * (double) ticksPerQuarterNote; };

    // The meta events, all at tick 0. Nothing in this model reads any of them
    // back -- a beat is a quarter note whatever the tempo is -- but without
    // them the file opens at 120bpm in 4/4 wherever it lands next.
    track.addEvent (juce::MidiMessage::textMetaEvent (trackNameMetaEventType, pattern.getName()));
    track.addEvent (juce::MidiMessage::tempoMetaEvent (
                        (int) std::llround (60.0e6 / juce::jmax (1.0, tempoBpm))));
    track.addEvent (juce::MidiMessage::timeSignatureMetaEvent (timeSig.numerator, timeSig.denominator));

    double lastNoteEnd = 0.0;

    for (const auto& note : pattern.getNotes())
    {
        const auto pitch = Note::clampPitch (note.getPitch());
        const auto velocity = (juce::uint8) Note::clampVelocity (note.getVelocity());
        const auto start = juce::jmax (0.0, note.getStart());
        const auto end = start + juce::jmax (minNoteLengthBeats, note.getLength());

        track.addEvent (juce::MidiMessage::noteOn (exportChannel, pitch, velocity), ticks (start));
        track.addEvent (juce::MidiMessage::noteOff (exportChannel, pitch), ticks (end));

        lastNoteEnd = juce::jmax (lastNoteEnd, end);
    }

    track.updateMatchedPairs();

    // The end of track is the pattern's length, not the last note's: a pattern
    // whose final bar is silent is still that long, and this is the only place
    // a MIDI file can say so. Never before the last note off, though -- writing
    // events past the end of track is what makes a file others refuse.
    track.addEvent (juce::MidiMessage::endOfTrack(),
                    ticks (juce::jmax (pattern.getLengthBeats(), lastNoteEnd)));

    juce::MidiFile file;
    file.setTicksPerQuarterNote (ticksPerQuarterNote);
    file.addTrack (track);

    destination.deleteFile();
    juce::FileOutputStream stream (destination);

    if (! stream.openedOk())
        return false;

    if (! file.writeTo (stream, 0))
        return false;

    // The stream reports a write failure (a full disk, a read-only folder) only
    // once it has been flushed, so the status is checked after rather than
    // taking writeTo's word for it.
    stream.flush();
    return stream.getStatus().wasOk();
}

std::optional<ImportedPattern> readFile (const juce::File& source)
{
    juce::FileInputStream stream (source);

    if (! stream.openedOk())
        return std::nullopt;

    return read (stream, source.getFileNameWithoutExtension());
}

namespace
{
    // A file read, with what turns its timestamps into beats. The timestamps
    // are left in ticks for a file counted in ticks and turned into seconds
    // for a SMPTE one, and toBeats takes either to beats.
    struct OpenedFile
    {
        juce::MidiFile file;
        double toBeats = 0.0;
        double smpteBpm = 0.0;   // the tempo a SMPTE file was read at; 0 for one in ticks
    };

    std::optional<OpenedFile> open (juce::InputStream& stream)
    {
        OpenedFile opened;
        auto& file = opened.file;

        if (! file.readFrom (stream) || file.getNumTracks() == 0)
            return std::nullopt;

        // A positive time format is ticks per quarter note, which is what almost
        // every file uses and what converts to beats exactly. A negative one is
        // SMPTE -- frames per second, with no musical grid in it at all -- so
        // those go the long way round, through seconds and the file's own tempo,
        // which is the closest to a beat such a file has.
        if (file.getTimeFormat() > 0)
        {
            opened.toBeats = 1.0 / (double) file.getTimeFormat();
        }
        else if ((file.getTimeFormat() & 0xff) == 0)
        {
            // SMPTE with no ticks in a frame (or a time format of 0, which is
            // neither kind): there is no time in such a file at all. JUCE divides
            // by the ticks per frame regardless, which put every event at
            // infinity and the pattern's length with them.
            return std::nullopt;
        }
        else
        {
            juce::MidiMessageSequence tempoEvents;
            file.findAllTempoEvents (tempoEvents);

            double bpm = 120.0;   // what a file that never states a tempo means by one

            if (auto* first = tempoEvents.getEventPointer (0))
                bpm = 60.0 / juce::jmax (1.0e-6, first->message.getTempoSecondsPerQuarterNote());

            file.convertTimestampTicksToSeconds();
            opened.toBeats = bpm / 60.0;
            opened.smpteBpm = bpm;
        }

        return opened;
    }

    // The notes of a sequence whose note offs have been matched, in this
    // model's terms. `channel` 0 takes every channel.
    std::vector<ImportedPattern::ImportedNote> notesOf (const juce::MidiMessageSequence& sequence,
                                                        double toBeats, int channel)
    {
        std::vector<ImportedPattern::ImportedNote> notes;

        for (int i = 0; i < sequence.getNumEvents(); ++i)
        {
            auto* event = sequence.getEventPointer (i);
            const auto& message = event->message;

            // isNoteOn() is false for velocity 0, which is how half the world
            // writes a note off, so those never arrive here as notes.
            if (! message.isNoteOn() || (channel != 0 && message.getChannel() != channel))
                continue;

            const auto start = juce::jmax (0.0, message.getTimeStamp() * toBeats);
            const auto end = event->noteOffObject != nullptr
                                 ? event->noteOffObject->message.getTimeStamp() * toBeats
                                 : start + unmatchedNoteLengthBeats;

            // Only the length floor is this file's: Pattern::addNote holds the
            // pitch and the velocity to the model's own ranges on the way in.
            notes.push_back ({ start, juce::jmax (minNoteLengthBeats, end - start),
                               message.getNoteNumber(), (int) message.getVelocity() });
        }

        return notes;
    }

    double endOf (const std::vector<ImportedPattern::ImportedNote>& notes)
    {
        double end = 0.0;

        for (const auto& note : notes)
            end = juce::jmax (end, note.start + note.length);

        return end;
    }
} // namespace

std::optional<ImportedPattern> read (juce::InputStream& stream, const juce::String& name)
{
    auto opened = open (stream);

    if (! opened)
        return std::nullopt;

    const auto& file = opened->file;
    const auto toBeats = opened->toBeats;

    ImportedPattern result;
    result.name = name;
    result.numTracks = file.getNumTracks();

    // Every track merged into one. A Carve pattern plays a single generator, so
    // the alternative would be to invent a generator per track and guess which
    // instrument each wanted -- and a file exported from here has one track
    // anyway. (readSong is that alternative, for when it is asked for.)
    juce::MidiMessageSequence merged;

    for (int i = 0; i < file.getNumTracks(); ++i)
    {
        const auto* track = file.getTrack (i);
        merged.addSequence (*track, 0.0);

        // getEndTime() counts the end-of-track meta event, which is where an
        // export of ours put the pattern length.
        result.lengthBeats = juce::jmax (result.lengthBeats, track->getEndTime() * toBeats);
    }

    merged.updateMatchedPairs();

    // Channel is dropped on purpose: a pattern plays one instrument, and a
    // drum kit maps pads by note number, so the note is all that carries.
    result.notes = notesOf (merged, toBeats, 0);
    result.lengthBeats = juce::jmax (result.lengthBeats, endOf (result.notes));

    return result;
}

std::optional<ImportedSong> readSongFile (const juce::File& source)
{
    juce::FileInputStream stream (source);

    if (! stream.openedOk())
        return std::nullopt;

    return readSong (stream, source.getFileNameWithoutExtension());
}

std::optional<ImportedSong> readSong (juce::InputStream& stream, const juce::String& name)
{
    auto opened = open (stream);

    if (! opened)
        return std::nullopt;

    const auto& file = opened->file;
    const auto toBeats = opened->toBeats;

    ImportedSong result;
    result.name = name;

    // The program each channel starts on: its first program change, in
    // whichever track it is. Most files put it on the channel's own track,
    // and some put them all in the first.
    std::array<std::pair<double, int>, 17> programs;
    programs.fill ({ std::numeric_limits<double>::infinity(), -1 });

    for (int t = 0; t < file.getNumTracks(); ++t)
        for (const auto* event : *file.getTrack (t))
            if (const auto& m = event->message; m.isProgramChange() && m.getTimeStamp() < programs[(size_t) m.getChannel()].first)
                programs[(size_t) m.getChannel()] = { m.getTimeStamp(), m.getProgramChangeNumber() };

    for (int t = 0; t < file.getNumTracks(); ++t)
    {
        auto track = *file.getTrack (t);
        track.updateMatchedPairs();
        result.lengthBeats = juce::jmax (result.lengthBeats, track.getEndTime() * toBeats);

        juce::String trackName;

        for (const auto* event : track)
            if (event->message.isTrackNameEvent())
            {
                trackName = textOf (event->message).trim();
                break;
            }

        std::vector<ImportedSong::Part> parts;

        for (int channel = 1; channel <= 16; ++channel)
        {
            ImportedSong::Part part;
            part.channel = channel;
            part.program = programs[(size_t) channel].second;
            part.notes = notesOf (track, toBeats, channel);

            if (! part.notes.empty())
                parts.push_back (std::move (part));
        }

        for (auto& part : parts)
        {
            // The track's own name says which part it is only when it holds
            // one; otherwise what the channel plays is the better name.
            if (parts.size() == 1 && trackName.isNotEmpty())
                part.name = trackName;
            else if (part.isDrums())
                part.name = "Drums";
            else if (part.program >= 0)
                part.name = juce::MidiMessage::getGMInstrumentName (part.program);

            result.lengthBeats = juce::jmax (result.lengthBeats, endOf (part.notes));
            result.parts.push_back (std::move (part));
        }
    }

    if (opened->smpteBpm > 0.0)
    {
        // A SMPTE file was read at one tempo throughout, so that is its tempo.
        result.tempos.push_back ({ 0.0, opened->smpteBpm });
    }
    else
    {
        juce::MidiMessageSequence tempoEvents;
        file.findAllTempoEvents (tempoEvents);

        for (const auto* event : tempoEvents)
            result.tempos.push_back ({ juce::jmax (0.0, event->message.getTimeStamp() * toBeats),
                                       60.0 / juce::jmax (1.0e-6, event->message.getTempoSecondsPerQuarterNote()) });
    }

    juce::MidiMessageSequence signatureEvents;
    file.findAllTimeSigEvents (signatureEvents);

    for (const auto* event : signatureEvents)
    {
        // Read here rather than through MidiMessage::getTimeSignatureInfo,
        // which shifts 1 left by whatever the denominator's byte says -- up to
        // 255 places in a damaged file -- and reads both bytes of an event
        // that may hold fewer. The file stores the denominator as a power of
        // two; past 1/64 is not a note value anyone writes a bar in.
        const auto& message = event->message;
        const auto* data = message.getMetaEventData();

        if (message.getMetaEventLength() < 2 || data[0] == 0 || data[1] > maxDenominatorPower)
            continue;

        result.signatures.push_back ({ juce::jmax (0.0, message.getTimeStamp() * toBeats),
                                       (int) data[0], 1 << data[1] });
    }

    const auto byBeat = [] (const auto& a, const auto& b) { return a.beat < b.beat; };
    std::stable_sort (result.tempos.begin(), result.tempos.end(), byBeat);
    std::stable_sort (result.signatures.begin(), result.signatures.end(), byBeat);

    return result;
}

void applyToPattern (const ImportedPattern& imported, Pattern& pattern,
                     double beatsPerBar, juce::UndoManager* um)
{
    pattern.clearNotes (um);

    const auto bar = juce::jmax (0.25, beatsPerBar);
    const auto barsNeeded = juce::jmax (1.0, std::ceil ((imported.lengthBeats - beatEpsilon) / bar));

    // Grows to hold the import, rounded up to a whole bar so the pattern still
    // lines up with the grid; never shrinks, because a slot the user sized for
    // a section should stay that size when a shorter phrase is dropped in.
    if (const auto length = barsNeeded * bar; length > pattern.getLengthBeats() + beatEpsilon)
        pattern.setLengthBeats (length, um);

    // Times stay absolute. Leading silence in the file is silence in the
    // pattern: shifting the first note to zero would move everything that came
    // in with it off the beat it was written on.
    for (const auto& note : imported.notes)
        pattern.addNote (note.start, note.length, note.pitch, note.velocity, um);
}

} // namespace carve::model::midiio

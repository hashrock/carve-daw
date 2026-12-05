#pragma once

#include <cmath>
#include <optional>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "NoteGestures.h"
#include "model/SongModel.h"

// The piano roll's clipboard: notes as XML on the system clipboard, so a copy
// made in one pattern's editor can be pasted into any other -- another
// pattern of the same generator, or a pattern of a different one. A note
// names a pitch and nothing about the instrument that sounds it (see
// Pattern::copyNotesFrom), so nothing is translated on the way.
//
// Pulled out of PianoRollComponent so that the round trip and the question of
// where a paste lands can be reached without a mouse or a window: the
// component reads the pointer or the playhead, says which beat it means, and calls
// these. See tests/NoteClipboardTests.cpp.

namespace carve::app::noteclipboard
{

// The payload's root. Anything else on the clipboard -- text, XML from
// another program, the playlist's clips -- reads as nothing.
inline constexpr const char* tag = "CARVENOTES";

// Start of the copied block, carried on the payload so that a paste can put
// the block down as a whole rather than moving every note to the same place.
inline constexpr const char* originAttribute = "origin";

// What a paste may write into the pattern: the roll's keyboard and its
// shortest note. Text off a clipboard anyone can write to is something to
// make sense of rather than to trust.
struct Limits
{
    int lowestPitch = 0;
    int highestPitch = 127;
    double minLengthBeats = 1.0 / 32.0;
    int defaultVelocity = 100;
};

struct Entry : gestures::NoteSpan
{
    int velocity = 0;
    juce::ValueTree extras;   // the NOTE as copied: lyric, play mode and the rest
};

struct Payload
{
    double origin = 0.0;
    std::vector<Entry> notes;
};

// The payload for these notes; empty when there are none.
inline juce::String encode (const std::vector<juce::ValueTree>& notes)
{
    if (notes.empty())
        return {};

    juce::XmlElement xml (tag);
    auto origin = model::Note (notes.front()).getStart();

    for (const auto& state : notes)
        origin = juce::jmin (origin, model::Note (state).getStart());

    xml.setAttribute (originAttribute, origin);

    // The NOTE trees as they stand: the payload is the model's own format, so
    // the notes survive the round trip without a second description of them.
    for (const auto& state : notes)
        xml.addChildElement (state.createXml().release());

    return xml.toString();
}

// Cheap enough to ask of every piece of text: no parse.
inline bool looksLikeNotes (const juce::String& text)
{
    return text.trimStart().startsWith ("<") && text.contains (juce::String ("<") + tag);
}

inline std::optional<Payload> decode (const juce::String& text, const Limits& limits)
{
    if (! looksLikeNotes (text))
        return std::nullopt;

    const auto xml = juce::parseXML (text);

    if (xml == nullptr || ! xml->hasTagName (tag))
        return std::nullopt;

    Payload payload;
    const auto noteTag = model::ids::NOTE.toString();

    for (auto* child : xml->getChildIterator())
    {
        if (! child->hasTagName (noteTag))
            continue;

        Entry entry;
        entry.start = juce::jmax (0.0, child->getDoubleAttribute (model::ids::start.toString()));
        entry.length = juce::jmax (limits.minLengthBeats, child->getDoubleAttribute (model::ids::length.toString()));
        entry.pitch = juce::jlimit (limits.lowestPitch, limits.highestPitch,
                                    child->getIntAttribute (model::ids::pitch.toString()));
        entry.velocity = model::Note::clampVelocity (child->getIntAttribute (model::ids::velocity.toString(),
                                                                             limits.defaultVelocity));
        entry.extras = juce::ValueTree::fromXml (*child);
        payload.notes.push_back (std::move (entry));
    }

    if (payload.notes.empty())
        return std::nullopt;

    payload.origin = xml->getDoubleAttribute (originAttribute, gestures::boundsOf (payload.notes).lowestStart);
    return payload;
}

// The beat a paste aimed at `beat` (the pointer, or the playhead) lands on: the grid line at or before
// it, as a note drawn there would start, or the beat itself with snap off
// (gridBeats of zero). Never before the pattern's start.
inline double targetBeatAt (double beat, double gridBeats)
{
    beat = juce::jmax (0.0, beat);

    if (gridBeats <= 0.0)
        return beat;

    return std::floor (beat / gridBeats + 1.0e-9) * gridBeats;
}

// How far the block moves from where it was copied. With no target -- the
// pointer was not over the grid -- the notes go back exactly where they came
// from. Clamped as a block rather than note by note, so it keeps its shape
// when it lands against an end of the pattern: the same call, and so the same
// rule, a move drag follows.
inline double offsetFor (const Payload& payload, std::optional<double> targetBeat, double patternLengthBeats)
{
    if (! targetBeat)
        return gestures::clampMoveBeats (gestures::boundsOf (payload.notes), patternLengthBeats, 0.0);

    return gestures::clampMoveBeats (gestures::boundsOf (payload.notes), patternLengthBeats,
                                     *targetBeat - payload.origin);
}

// Writes the notes into the pattern, as part of whatever transaction the
// caller has begun, and returns the new NOTE trees.
inline std::vector<juce::ValueTree> pasteInto (model::Pattern& pattern, const Payload& payload,
                                               std::optional<double> targetBeat, juce::UndoManager* um)
{
    const auto offset = offsetFor (payload, targetBeat, pattern.getLengthBeats());
    std::vector<juce::ValueTree> pasted;

    for (const auto& note : payload.notes)
    {
        auto added = pattern.addNote (note.start + offset, note.length, note.pitch, note.velocity, um);
        added.copyExtrasFrom (note.extras, um);
        pasted.push_back (added.state);
    }

    return pasted;
}

} // namespace carve::app::noteclipboard

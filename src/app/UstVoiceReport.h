#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "Localisation.h"
#include "model/UstSongImport.h"
#include "voice/Voicebank.h"

namespace carve::app
{

// What the user is told of the voicebanks a UST's parts were given: the ones
// it names that are here, then what the others got in their place. One line
// for all the parts it is the same for -- a song has a dozen harmonies, and
// one or two singers. `voices` are the parts' (model::ustsong::chooseVoices).
inline juce::StringArray describeUstVoices (const std::vector<voice::ust::ImportedUst>& parts,
                                            const std::vector<model::ustsong::Voice>& voices)
{
    struct Line
    {
        juce::String singer;
        juce::File folder;
        bool isSingers;
        juce::StringArray parts;
    };

    std::vector<Line> lines;

    for (size_t i = 0; i < parts.size() && i < voices.size(); ++i)
    {
        const auto& voice = voices[i];
        auto line = std::find_if (lines.begin(), lines.end(), [&] (const Line& l)
        {
            return l.singer == parts[i].singer && l.folder == voice.folder && l.isSingers == voice.isSingers;
        });

        if (line == lines.end())
            line = lines.insert (lines.end(), { parts[i].singer, voice.folder, voice.isSingers, {} });

        line->parts.add (parts[i].name.isNotEmpty() ? parts[i].name : "UTAU Singer " + juce::String ((int) i + 1));
    }

    std::stable_partition (lines.begin(), lines.end(), [] (const Line& l) { return l.isSingers; });
    juce::StringArray said;

    for (const auto& line : lines)
    {
        const auto text = line.isSingers             ? TRANS ("<parts>: found <voicebank>")
                        : line.folder == juce::File()
                            ? (line.singer.isEmpty() ? TRANS ("<parts>: no singer named. Choose a voicebank")
                                                     : TRANS ("<parts>: <singer> not found. Choose a voicebank"))
                            : (line.singer.isEmpty() ? TRANS ("<parts>: no singer named, so <voicebank> was loaded")
                                                     : TRANS ("<parts>: <singer> not found, so <voicebank> was loaded instead"));

        said.add (text.replace ("<voicebank>", line.folder == juce::File() ? juce::String() : voice::Voicebank::readName (line.folder))
                      .replace ("<singer>", line.singer.replace ("%VOICE%", {}, true))   // UTAU's own folder of them, not a name
                      .replace ("<parts>", line.parts.joinIntoString (", ")));
    }

    return said;
}

// What the UST says of its notes that Carve has no place for, a line for each
// kind of it, with how many notes: said the same whether it went into a pattern
// or began a song. Nothing for what no note says.
inline juce::StringArray describeUstLeftOut (const std::vector<voice::ust::ImportedUst>& parts)
{
    using Ust = voice::ust::ImportedUst;
    juce::StringArray said;

    const auto say = [&parts, &said] (int Ust::* count, const juce::String& text)
    {
        int notes = 0;

        for (const auto& part : parts)
            notes += part.*count;

        if (notes > 0)
            said.add (text.replace ("<n>", juce::String (notes)));
    };

    say (&Ust::numWithEnvelope, TRANS ("Attack and decay on <n> notes were not read."));
    say (&Ust::numWithStartPoint, TRANS ("The start point (STP) on <n> notes is too far in, and was not read."));
    say (&Ust::numWithModulation, TRANS ("Modulation on <n> notes was not read."));
    say (&Ust::numWithFlags, TRANS ("Flags on <n> notes were not read."));
    say (&Ust::numWithMode1Pitch, TRANS ("The old-style (Mode1) pitch on <n> notes was not read."));
    return said;
}

// What became of the audio that came along with a UST: `problems` to be read,
// or else the one line saying which file is the backing. Said to be in only
// when it is.
struct BackingReport
{
    juce::String loaded;
    juce::StringArray problems;
};

inline BackingReport describeUstBacking (const model::ustsong::Reading& reading, const model::ustsong::BackingChoice& choice,
                                         const model::ustsong::Result& result)
{
    BackingReport report;

    if (reading.backings.empty())
        return report;

    const auto name = choice.file.getFileName();

    if (result.backingKept)
    {
        report.problems.add (TRANS ("The song has audio already, so <file> was not loaded.").replace ("<file>", name));
        return report;
    }

    auto unreadable = choice.unreadable;

    if (choice.file != juce::File() && ! result.backingPlaced)
        unreadable.add (name);

    if (! unreadable.isEmpty())
        report.problems.add (TRANS ("Could not read <file>").replace ("<file>", unreadable.joinIntoString (", ")));

    if (result.backingPlaced)
        report.loaded = (reading.backings.size() > 1 ? TRANS ("Loaded the backing (<file>), one of <n> audio files")
                                                     : TRANS ("Loaded the backing (<file>)"))
                            .replace ("<n>", juce::String ((int) reading.backings.size()))
                            .replace ("<file>", name);
    else
        report.problems.add (TRANS ("There is no backing yet. Choose one with Load Backing... on the <track> row.")
                                 .replace ("<track>", result.backingTrack ? result.backingTrack->getName() : TRANS ("Backing")));

    return report;
}

// What the user is asked when a UST is opened with a song already begun.
inline juce::String describeAddingUst (const model::ustsong::Prepared& prepared, const model::Song& song)
{
    auto text = TRANS ("Add the UST to the song that is open, or start a new song with it?");

    if (model::ustsong::changesTempo (prepared, song))
    {
        const auto bpm = [] (double value) { return juce::String (std::round (value * 100.0) / 100.0); };
        text << "\n\n"
             << TRANS ("Adding it changes the song's tempo and time signature to the UST's (<from> BPM now, <to> BPM after). "
                      "Notes and pictures stay on their beats, audio stays at its time in seconds.")
                    .replace ("<from>", bpm (song.getTempo()))
                    .replace ("<to>", bpm (prepared.scratch.getTempo()));
    }

    return text;
}

} // namespace carve::app

#pragma once

#include <algorithm>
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
                      .replace ("<singer>", line.singer)
                      .replace ("<parts>", line.parts.joinIntoString (", ")));
    }

    return said;
}

} // namespace carve::app

#pragma once

#include <vector>

#include "SongModel.h"

namespace carve::model
{

// A song and every file it uses, packed into one zip to hand to someone
// else or to move to another machine:
//
//   <name>/<name>.carve
//   <name>/Media/kick.wav
//   <name>/Media/cut.gif
//   <name>/Media/Teto/...          a voicebank, folder and all
//
// The song inside names each file by its place in Media/ alone -- relPath,
// which is what a song's own folder is searched by first (see FileRef) --
// so unzipped anywhere it opens with everything found, and it carries no
// trace of where the files were on this machine. Two different files of
// one name are told apart by a number; one file used many times goes in
// once.
struct SongBundle
{
    struct Entry
    {
        juce::File source;           // a file; a folder is listed file by file
        juce::String pathInBundle;   // "Media/...", relative to the song's folder
    };

    juce::String songXml;
    std::vector<Entry> files;

    // Files the song names that are not on disk. Their nodes still point at
    // Media/<name>, so a copy dropped in there later is found.
    juce::StringArray missing;

    // The characters its clips show, which stay out of it: their terms seldom
    // let them be handed on. Whoever opens the song is asked for theirs.
    juce::StringArray portraits;
};

SongBundle planSongBundle (const Song&);

// The zip itself, `name` being the folder and song name inside it. False if
// the stream failed; a file that went away since the plan is skipped.
bool writeSongBundle (const SongBundle&, const juce::String& name, juce::OutputStream&,
                      double* progress = nullptr);

} // namespace carve::model

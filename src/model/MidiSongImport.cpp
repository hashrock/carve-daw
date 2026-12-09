#include "MidiSongImport.h"

#include "PatternSplit.h"

#include <cmath>

namespace carve::model::midiio
{

namespace
{
    constexpr double beatEpsilon = 1.0e-6;

    // What a MIDI file plays at until it says otherwise.
    constexpr double midiDefaultBpm = 120.0;

    // General MIDI programs (0-based) by family, and the built-in instrument
    // each family starts on. Anything not here starts on the synth, which
    // plays any line passably.
    struct ProgramRange
    {
        int first, last;
        const char* type;
    };

    constexpr ProgramRange programRanges[] = {
        { 0, 7, Generator::pianoType },             // pianos
        { 32, 39, Generator::electricBassType },    // basses
    };

    // Of several events on one beat, the last in the file is the one in
    // force: the list is in beat order and keeps the file's order within a
    // beat, so that is the last of each run. Beats within beatEpsilon are one.
    template <typename Event>
    std::vector<Event> lastOnEachBeat (const std::vector<Event>& events)
    {
        std::vector<Event> result;

        for (const auto& event : events)
        {
            if (! result.empty() && std::abs (result.back().beat - event.beat) <= beatEpsilon)
                result.back() = event;
            else
                result.push_back (event);
        }

        return result;
    }

    // The song's tempo map and signatures replaced by the file's -- not added
    // to: a change the song already had would otherwise play on in the middle
    // of the file. What the file does not say is what a MIDI file means by
    // silence: 120bpm until its first tempo, 4/4 until its first signature.
    // spec/midiimport.qnt (tempoImport) is this, checked.
    void takeTempoAndSignature (const ImportedSong& imported, Song& song, juce::UndoManager* um)
    {
        for (const auto& change : song.getTempoChanges())
            song.removeTempoChange (change, um);

        for (const auto& change : song.getTimeSigChanges())
            song.removeTimeSigChange (change, um);

        const auto tempos = lastOnEachBeat (imported.tempos);
        const auto startsAtZero = ! tempos.empty() && tempos.front().beat <= beatEpsilon;
        song.setTempo (startsAtZero ? tempos.front().bpm : midiDefaultBpm, um);

        for (size_t i = startsAtZero ? 1 : 0; i < tempos.size(); ++i)
            song.addTempoChange (tempos[i].beat, tempos[i].bpm, um).setBpm (tempos[i].bpm, um);

        // A change only where the signature actually changes: a file may
        // restate the one it is in, and that would be a marker nobody asked
        // for. With every change gone the song is in 4/4 until the first.
        TimeSignature current;

        for (const auto& signature : lastOnEachBeat (imported.signatures))
        {
            const TimeSignature sig { signature.numerator, signature.denominator };

            if (sig == current)
                continue;

            song.addTimeSigChange (signature.beat, sig, um).setSignature (sig, um);
            current = sig;
        }
    }

    // Renumbers a generator's patterns in list order, so a part cut into
    // pieces and folded reads 1, 2, 3 rather than the numbers the pieces
    // happened to be made under.
    void renumberPatterns (Generator& generator, juce::UndoManager* um)
    {
        const auto stem = patternStemForGenerator (generator.getName());
        int number = 1;

        for (auto pattern : generator.getPatterns())
            pattern.setName (stem + juce::String (number++), um);
    }

    // Takes the clips of silent pieces off the playlist, and the empty
    // pattern they played with them -- unless it is the generator's last.
    void dropSilentPieces (const Song& song, Generator& generator, juce::UndoManager* um)
    {
        auto playlist = song.getPlaylist();

        for (const auto& clip : playlist.getClips())
            if (clip.getGeneratorId() == generator.getId())
                if (const auto pattern = generator.findPattern (clip.getPatternId()); pattern && pattern->isEmpty())
                    playlist.removeClip (clip, um);

        for (const auto& pattern : generator.getPatterns())
            if (pattern.isEmpty() && generator.getNumPatterns() > 1)
                generator.removePattern (pattern, um);
    }
} // namespace

const char* instrumentFor (const ImportedSong::Part& part)
{
    if (part.isDrums())
        return Generator::acousticDrumsType;

    for (const auto& range : programRanges)
        if (part.program >= range.first && part.program <= range.last)
            return range.type;

    return Generator::synthType;
}

SongImportResult addToSong (const ImportedSong& imported, Song& song, const SongImportOptions& options,
                            juce::UndoManager* um)
{
    SongImportResult result;

    // The bars come from the song's signatures, so those go in first.
    if (options.takeTempoAndSignature)
        takeTempoAndSignature (imported, song, um);

    // Every part as long as the whole file, rounded up to a bar: the pieces of
    // all of them then fall on the same bar lines.
    const auto lastBar = song.toBarsAndBeats (juce::jmax (0.0, imported.lengthBeats - beatEpsilon)).bar;
    const auto length = song.beatOfBar (lastBar + 1);

    std::vector<double> cuts;

    // Past maxPieces the split would refuse anyway, so a part that long
    // comes in whole rather than the loop running on through a damaged
    // file's millions of bars.
    if (options.barsPerPiece > 0)
        for (int bar = options.barsPerPiece;
             song.beatOfBar (bar) < length - beatEpsilon && cuts.size() < (size_t) patternsplit::maxPieces;
             bar += options.barsPerPiece)
            cuts.push_back (song.beatOfBar (bar));

    int partNumber = 0;

    for (const auto& part : imported.parts)
    {
        ++partNumber;
        const auto name = part.name.isNotEmpty() ? part.name : "Track " + juce::String (partNumber);
        auto generator = song.addGenerator (name, instrumentFor (part), um);
        auto pattern = generator.createPattern (um, length);

        for (const auto& note : part.notes)
            pattern.addNote (note.start, note.length, note.pitch, note.velocity, um);

        const auto clip = song.getPlaylist().addClip (generator, pattern, 0.0, um);

        if (const auto split = patternsplit::splitClip (song, clip, cuts, um))
            patternsplit::mergeIdenticalPatterns (song, generator, split->createdPatterns, um);

        dropSilentPieces (song, generator, um);
        renumberPatterns (generator, um);

        result.numPatterns += generator.getNumPatterns();
        result.generators.push_back (generator);
    }

    return result;
}

} // namespace carve::model::midiio

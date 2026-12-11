#include "MidiSongImport.h"

#include "PatternSplit.h"

#include <algorithm>
#include <cmath>

namespace carve::model::midiio
{

namespace
{
    constexpr double beatEpsilon = 1.0e-6;

    // What a MIDI file plays at until it says otherwise.
    constexpr double midiDefaultBpm = 120.0;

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
    void takeTempoAndSignature (const std::vector<ImportedSong::Tempo>& fileTempos,
                                const std::vector<ImportedSong::Signature>& fileSignatures,
                                Song& song, juce::UndoManager* um)
    {
        for (const auto& change : song.getTempoChanges())
            song.removeTempoChange (change, um);

        for (const auto& change : song.getTimeSigChanges())
            song.removeTimeSigChange (change, um);

        const auto tempos = lastOnEachBeat (fileTempos);
        const auto startsAtZero = ! tempos.empty() && tempos.front().beat <= beatEpsilon;
        song.setTempo (startsAtZero ? tempos.front().bpm : midiDefaultBpm, um);

        for (size_t i = startsAtZero ? 1 : 0; i < tempos.size(); ++i)
            song.addTempoChange (tempos[i].beat, tempos[i].bpm, um).setBpm (tempos[i].bpm, um);

        // A change only where the signature actually changes: a file may
        // restate the one it is in, and that would be a marker nobody asked
        // for. With every change gone the song is in 4/4 until the first.
        TimeSignature current;

        for (const auto& signature : lastOnEachBeat (fileSignatures))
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

    // The bar lines a part is cut at: those of `barLines` no note of it is
    // held across. Cut there, the note would be struck again at the start of
    // the next piece, and a pad or an organ would pulse every few bars; the
    // piece runs on to the next line instead, so it stays on the others' grid.
    std::vector<double> cutsFor (const ImportedSong::Part& part, const std::vector<double>& barLines)
    {
        // +1 where a run of held lines starts, -1 past where it ends.
        std::vector<int> held (barLines.size() + 1, 0);

        for (const auto& note : part.notes)
        {
            const auto first = std::upper_bound (barLines.begin(), barLines.end(), note.start + beatEpsilon);
            const auto last = std::lower_bound (barLines.begin(), barLines.end(),
                                                note.start + note.length - beatEpsilon);

            if (first < last)
            {
                ++held[(size_t) (first - barLines.begin())];
                --held[(size_t) (last - barLines.begin())];
            }
        }

        std::vector<double> cuts;
        int holding = 0;

        for (size_t i = 0; i < barLines.size(); ++i)
            if ((holding += held[i]) == 0)
                cuts.push_back (barLines[i]);

        return cuts;
    }

    void copyTempoAndSignatures (const Song& from, Song& to)
    {
        to.setTempo (from.getTempo(), nullptr);

        for (const auto& change : from.getTempoChanges())
            to.addTempoChange (change.getStartBeat(), change.getBpm(), nullptr).setBpm (change.getBpm(), nullptr);

        for (const auto& change : from.getTimeSigChanges())
            to.addTimeSigChange (change.getStartBeat(), change.getSignature(), nullptr)
                .setSignature (change.getSignature(), nullptr);
    }
} // namespace

const char* instrumentFor (const ImportedSong::Part& part)
{
    // The choice is the generator type table's (GeneratorTypes.cpp), so a
    // new instrument says there which parts it should take.
    return generatorTypeForGeneralMidi (part.program, part.isDrums());
}

Song makeScratchFor (const Song& target)
{
    auto scratch = Song::create ("Import");
    copyTempoAndSignatures (target, scratch);
    return scratch;
}

PreparedImport prepare (const ImportedSong& imported, Song song, const SongImportOptions& options,
                        const std::function<bool()>& shouldStop,
                        const std::function<void (int, int)>& onProgress)
{
    // Nothing listens to the scratch song and commit adds it all as a few
    // steps, so nothing here goes through an undo manager.
    constexpr juce::UndoManager* um = nullptr;

    PreparedImport result { song, {}, imported.tempos, imported.signatures, options.takeTempoAndSignature };

    // The bars come from the signatures, so those go in first.
    if (options.takeTempoAndSignature)
        takeTempoAndSignature (imported.tempos, imported.signatures, song, um);

    // Every part as long as the whole file, rounded up to a bar: the pieces of
    // all of them then fall on the same bar lines.
    const auto lastBar = song.toBarsAndBeats (juce::jmax (0.0, imported.lengthBeats - beatEpsilon)).bar;
    // Never short of the file, though: past a billion bars toBarsAndBeats stops
    // counting, and a damaged file's notes out there would land past the end
    // of their pattern and never play.
    const auto length = juce::jmax (song.beatOfBar (lastBar + 1), imported.lengthBeats);

    std::vector<double> barLines;

    // Past maxPieces the split would refuse anyway, so a part that long
    // comes in whole rather than the loop running on through a damaged
    // file's millions of bars.
    if (options.barsPerPiece > 0)
        for (int bar = options.barsPerPiece;
             song.beatOfBar (bar) < length - beatEpsilon && barLines.size() < (size_t) patternsplit::maxPieces;
             bar += options.barsPerPiece)
            barLines.push_back (song.beatOfBar (bar));

    int partNumber = 0;

    for (const auto& part : imported.parts)
    {
        if (shouldStop && shouldStop())
            break;

        ++partNumber;
        const auto name = part.name.isNotEmpty() ? part.name : "Track " + juce::String (partNumber);
        auto generator = song.addGenerator (name, instrumentFor (part), um);
        auto pattern = generator.createPattern (um, length);

        for (const auto& note : part.notes)
            pattern.addNote (note.start, note.length, note.pitch, note.velocity, um);

        const auto clip = song.getPlaylist().addClip (generator, pattern, 0.0, um);

        if (const auto split = patternsplit::splitClip (song, clip, cutsFor (part, barLines), um))
            patternsplit::mergeIdenticalPatterns (song, generator, split->createdPatterns, um);

        dropSilentPieces (song, generator, um);
        renumberPatterns (generator, um);

        result.generators.push_back (generator);

        if (onProgress)
            onProgress (partNumber, (int) imported.parts.size());
    }

    return result;
}

SongImportResult commit (const PreparedImport& prepared, Song& target, juce::UndoManager* um)
{
    SongImportResult result;

    if (prepared.takeTempoAndSignature)
        takeTempoAndSignature (prepared.tempos, prepared.signatures, target, um);

    auto playlist = target.getPlaylist();

    for (const auto& made : prepared.generators)
    {
        const auto generator = target.adoptGenerator (made, um);

        for (const auto& clip : prepared.scratch.getPlaylist().getClips())
            if (clip.getGeneratorId() == made.getId())
                if (const auto pattern = generator.findPattern (clip.getPatternId()))
                    playlist.addClip (generator, *pattern, clip.getStart(), ClipPlacement::of (clip), um);

        result.numPatterns += generator.getNumPatterns();
        result.generators.push_back (generator);
    }

    return result;
}

SongImportResult addToSong (const ImportedSong& imported, Song& song, const SongImportOptions& options,
                            juce::UndoManager* um)
{
    return commit (prepare (imported, makeScratchFor (song), options), song, um);
}

} // namespace carve::model::midiio

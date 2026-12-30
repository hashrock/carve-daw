#include "UstSongImport.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

#include "MidiSongImport.h"
#include "base/FileNames.h"
#include "voice/SingerMatch.h"
#include "voice/Voicebank.h"

namespace carve::model::ustsong
{

namespace
{
    using voice::ust::ImportedUst;
    using Tempos = std::vector<std::pair<double, double>>;

    // A UST is text: one longer than this is something else with its name.
    constexpr juce::int64 maxTextBytes = 64 * 1024 * 1024;

    // One file's parts, before they are brought under one tempo.
    struct Source
    {
        std::vector<ImportedUst> parts;
        std::vector<midiio::ImportedSong::Signature> signatures;

        size_t numNotes() const
        {
            size_t count = 0;

            for (const auto& part : parts)
                count += part.notes.size();

            return count;
        }
    };

    std::optional<Source> parseSource (const juce::String& name, const juce::MemoryBlock& data)
    {
        const auto text = voice::decodeVoicebankText (data);
        const auto stem = name.upToLastOccurrenceOf (".", false, false);
        Source source;

        if (hasExtensionIn (name, voice::ust::projectWildcard))
        {
            auto project = voice::ust::parseProject (text);

            if (! project)
                return std::nullopt;

            source.parts = std::move (project->tracks);

            for (const auto& s : project->signatures)
                source.signatures.push_back ({ s.beat, s.numerator, s.denominator });

            for (auto& part : source.parts)
                if (part.name.isEmpty() && source.parts.size() == 1)
                    part.name = stem;

            return source;
        }

        auto ust = voice::ust::parse (text);

        if (! ust)
            return std::nullopt;

        // The file's name, not the project's: a song's main and harmony parts
        // are told apart by it, and share the other.
        ust->name = stem;
        source.parts.push_back (std::move (*ust));
        return source;
    }

    juce::String lastPart (const juce::String& path)  { return path.fromLastOccurrenceOf ("/", false, false); }

    // How likely a file is the backing, among several: by what it is called,
    // then the better copy of it, then the bigger. "off vocal" says vocal too,
    // so what says there is none is looked for first.
    auto likelihood (const Backing& backing)
    {
        const auto name = backing.name.toLowerCase();
        auto says = [&name] (std::initializer_list<const char*> words)
        {
            return std::any_of (words.begin(), words.end(),
                                [&name] (const char* word) { return name.contains (juce::String (juce::CharPointer_UTF8 (word))); });
        };

        const auto isBacking = says ({ "off", "inst", "karaoke", "backing", "minus",
                                       "\xe3\x82\xaa\xe3\x83\x95",                      // オフ
                                       "\xe3\x82\xaa\xe3\x82\xb1",                      // オケ (and カラオケ)
                                       "\xe4\xbc\xb4\xe5\xa5\x8f" });                   // 伴奏
        const auto isSung = ! isBacking && says ({ "vocal", "guide", "acapella", "\xe3\x83\x9c\xe3\x83\xbc\xe3\x82\xab\xe3\x83\xab",   // ボーカル
                                                   "\xe6\xad\x8c" });                   // 歌
        const auto isLossless = hasExtensionIn (backing.name, "*.wav;*.aiff;*.aif;*.flac");
        return std::tuple (isBacking, ! isSung, isLossless, backing.size);
    }

    void takeFile (const juce::String& name, const juce::MemoryBlock& data, std::vector<Source>& sources, Reading& reading)
    {
        if (auto source = parseSource (name, data))
            sources.push_back (std::move (*source));
        else
            reading.unreadable.add (name);
    }

    void takeZip (const juce::File& zip, std::vector<Source>& sources, Reading& reading)
    {
        for (const auto& entry : voice::archive::readEntries (zip))
        {
            if (entry.isDirectory || voice::archive::isMacMetadata (entry.path))
                continue;

            const auto name = lastPart (entry.path);

            if (hasExtensionIn (name, audioWildcard))
            {
                reading.backings.push_back ({ zip, entry, name, entry.size });
            }
            else if (hasExtensionIn (name, "*.ust;*.ustx"))
            {
                juce::MemoryBlock data;

                if (auto in = voice::archive::openEntry (zip, entry); in != nullptr && entry.size <= maxTextBytes)
                    in->readIntoMemoryBlock (data, (juce::pointer_sized_int) maxTextBytes);

                takeFile (name, data, sources, reading);
            }
        }
    }

    // A name the app gave an audio track, or the drop that made it did: not
    // one the user chose.
    bool isGivenName (const Generator& track, const std::vector<AudioClip>& clips)
    {
        const auto name = track.getName();
        return (name.startsWith ("Audio ") && name.substring (6).containsOnly ("0123456789"))
            || (! clips.empty() && name == clips.front().getName());
    }

    std::vector<AudioClip> clipsOn (const Song& song, const Generator& track)
    {
        std::vector<AudioClip> clips;

        for (const auto& clip : song.getPlaylist().getAudioClips())
            if (clip.getGeneratorId() == track.getId())
                clips.push_back (clip);

        return clips;
    }

    std::optional<Generator> firstAudioTrack (const Song& song)
    {
        for (const auto& generator : song.getGenerators())
            if (generator.isAudio() && generator.heardInMix())
                return generator;

        return std::nullopt;
    }
} // namespace

Reading read (const juce::Array<juce::File>& files)
{
    Reading reading;
    std::vector<Source> sources;

    for (const auto& file : files)
    {
        const auto name = file.getFileName();

        if (hasExtensionIn (name, "*.zip"))
        {
            takeZip (file, sources, reading);
        }
        else if (hasExtensionIn (name, audioWildcard))
        {
            reading.backings.push_back ({ file, std::nullopt, name, file.getSize() });
        }
        else if (hasExtensionIn (name, "*.ust;*.ustx"))
        {
            juce::MemoryBlock data;

            if (file.getSize() <= maxTextBytes)
                file.loadFileAsData (data);

            takeFile (name, data, sources, reading);
        }
    }

    std::stable_sort (reading.backings.begin(), reading.backings.end(),
                      [] (const Backing& a, const Backing& b) { return likelihood (a) > likelihood (b); });

    if (sources.empty())
        return reading;

    // The one with the most in it is the song; the others are what goes with
    // it, and a few bars of speech written at twice the tempo do not set it.
    std::stable_sort (sources.begin(), sources.end(), [] (const Source& a, const Source& b) { return a.numNotes() > b.numNotes(); });

    const Tempos tempos = sources.front().parts.front().tempos;

    for (const auto& [beat, bpm] : tempos)
        reading.tempos.push_back ({ beat, bpm });

    reading.signatures = sources.front().signatures;

    for (const auto& source : sources)
        for (const auto& part : source.parts)
            reading.parts.push_back (voice::ust::withTempos (part, tempos));

    return reading;
}

std::optional<juce::File> unpack (const Backing& backing, const juce::File& folder)
{
    if (! backing.entry)
        return backing.file;

    const auto in = voice::archive::openEntry (backing.file, *backing.entry);

    if (in == nullptr)
        return std::nullopt;

    const auto home = folder.getChildFile (nameInFolder (backing.file.getFileNameWithoutExtension(), "Song"));

    if (! home.createDirectory())
        return std::nullopt;

    const auto wanted = home.getChildFile (nameInFolder (backing.name, "Backing"));
    const juce::TemporaryFile partial (wanted);

    {
        juce::FileOutputStream out (partial.getFile());

        // No further than the zip says it goes: a small one can hold
        // far more than that.
        if (! out.openedOk() || out.writeFromInputStream (*in, backing.entry->size) != backing.entry->size)
            return std::nullopt;

        out.flush();

        if (out.getStatus().failed())
            return std::nullopt;
    }

    // The same zip opened before left the same file, which a saved song may
    // be playing: that one stays, and only a different one is put beside it.
    if (wanted.existsAsFile() && wanted.hasIdenticalContentTo (partial.getFile()))
        return wanted;

    const auto place = wanted.getNonexistentSibling();
    return partial.getFile().moveFileTo (place) ? std::optional (place) : std::nullopt;
}

BackingChoice chooseBacking (const Reading& reading, const juce::File& folder, const std::function<bool()>& shouldStop)
{
    BackingChoice choice;

    for (const auto& backing : reading.backings)
    {
        if (shouldStop && shouldStop())
            break;

        if (const auto file = unpack (backing, folder); file && readAudioFileLengthSeconds (*file) > 0.0)
        {
            choice.file = *file;
            break;
        }

        choice.unreadable.add (backing.name);
    }

    return choice;
}

std::vector<Voice> chooseVoices (const Reading& reading, const std::vector<juce::File>& voicebanks, const juce::File& otherwise)
{
    // Each singer looked for, and each voicebank read, once: a song's
    // harmonies share them.
    std::map<juce::String, std::optional<juce::File>> found;
    std::map<juce::String, voice::ust::OtoTiming> timings;

    const auto timingOf = [&timings] (const juce::File& folder)
    {
        const auto [at, isNew] = timings.try_emplace (folder.getFullPathName());

        if (isNew)
            at->second = voice::ust::otoTimingOf (folder);

        return at->second;
    };

    std::vector<Voice> voices;

    for (const auto& part : reading.parts)
    {
        const auto [at, isNew] = found.try_emplace (part.singer);

        if (isNew)
            at->second = voice::singers::match (part.singer, voicebanks);

        Voice voice;

        if (at->second)
            voice = { *at->second, timingOf (*at->second), true };

        if (! voice.otoTiming)
            voice = { otherwise, timingOf (otherwise), false };

        voices.push_back (voice.otoTiming ? voice : Voice());
    }

    return voices;
}

Prepared prepare (const Reading& reading, Song scratch, const std::vector<Voice>& voices)
{
    Prepared prepared { std::move (scratch), {}, reading.tempos, reading.signatures };
    auto& song = prepared.scratch;
    midiio::takeTempoAndSignature (reading.tempos, reading.signatures, song, nullptr);

    int number = 1;

    for (size_t i = 0; i < reading.parts.size(); ++i)
    {
        const auto& part = reading.parts[i];
        const auto voice = i < voices.size() ? voices[i] : Voice();
        const auto name = part.name.isNotEmpty() ? part.name : "UTAU Singer " + juce::String (number);
        ++number;

        auto singer = song.addGenerator (name, Generator::utauType, nullptr);

        if (voice.folder.isDirectory())
            singer.setVoicebankFolder (voice.folder, nullptr);

        const auto style = singer.getVoiceStyle();
        voice::ust::ApplyOptions options;
        options.voice = { style.vibrato, style.vibratoRate, style.portamento };
        options.songMsPerBeat = 60000.0 / song.getTempoAt (0.0);
        options.beatsPerBar = song.getTimeSigAt (0.0).getBeatsPerBar();
        options.otoTiming = voice.otoTiming;

        auto pattern = singer.addPattern (name, options.beatsPerBar, nullptr);
        voice::ust::applyToPattern (part, pattern, options, nullptr);
        song.getPlaylist().addClip (singer, pattern, 0.0, nullptr);
        prepared.singers.push_back (singer);
    }

    return prepared;
}

bool takesParts (const Song& song)
{
    if (song.getNumGenerators() != 1 || ! firstAudioTrack (song))
        return false;

    return song.getPlaylist().getItems().size() <= 1;
}

bool changesTempo (const Prepared& prepared, const Song& song)
{
    auto after = Song::create ({});
    midiio::takeTempoAndSignature (prepared.tempos, prepared.signatures, after, nullptr);

    const auto tempos = after.getTempoChanges(), temposNow = song.getTempoChanges();
    const auto signatures = after.getTimeSigChanges(), signaturesNow = song.getTimeSigChanges();

    return std::abs (after.getTempo() - song.getTempo()) > 1.0e-6
        || ! (after.getTimeSigAt (0.0) == song.getTimeSigAt (0.0))
        || ! std::equal (tempos.begin(), tempos.end(), temposNow.begin(), temposNow.end(), [] (const auto& a, const auto& b)
               { return std::abs (a.getStartBeat() - b.getStartBeat()) < 1.0e-6 && std::abs (a.getBpm() - b.getBpm()) < 1.0e-6; })
        || ! std::equal (signatures.begin(), signatures.end(), signaturesNow.begin(), signaturesNow.end(), [] (const auto& a, const auto& b)
               { return std::abs (a.getStartBeat() - b.getStartBeat()) < 1.0e-6 && a.getSignature() == b.getSignature(); });
}

std::optional<AudioClip> placeBacking (Song& song, const Generator& track, const juce::File& file, juce::UndoManager* um)
{
    const auto seconds = readAudioFileLengthSeconds (file);

    if (seconds <= 0.0 || ! track.isAudio())
        return std::nullopt;

    return song.getPlaylist().addAudioClip (track, file, 0.0, seconds, um);
}

Result commit (const Prepared& prepared, Song& target, const juce::File& backing, const juce::String& backingName,
               juce::UndoManager* um)
{
    const bool isOnlyBacking = takesParts (target);

    // Audio is where it is in seconds, whatever the tempo turns out to be.
    std::vector<std::pair<PlaylistItem, double>> heads;

    for (const auto& clip : target.getPlaylist().getAudioClips())
        heads.emplace_back (PlaylistItem (clip.state), PlaylistItem (clip.state).getHeadSeconds (target));

    midiio::takeTempoAndSignature (prepared.tempos, prepared.signatures, target, um);

    for (auto& [item, seconds] : heads)
        item.moveHeadTo (seconds, target, um);

    Result result;
    auto playlist = target.getPlaylist();

    for (const auto& made : prepared.singers)
    {
        const auto singer = target.adoptGenerator (made, um);
        target.moveGenerator (singer, (int) result.singers.size(), um);

        for (const auto& clip : prepared.scratch.getPlaylist().getClips())
            if (clip.getGeneratorId() == made.getId())
                if (const auto pattern = singer.findPattern (clip.getPatternId()))
                    playlist.addClip (singer, *pattern, clip.getStart(), ClipPlacement::of (clip), um);

        result.singers.push_back (singer);
    }

    // The one that holds something, if any does: that is the song's backing.
    auto track = firstAudioTrack (target);

    for (const auto& generator : target.getGenerators())
        if (generator.isAudio() && generator.heardInMix() && ! clipsOn (target, generator).empty())
        {
            track = generator;
            break;
        }

    if (! track)
        track = target.addGenerator (backingName, Generator::audioType, um);
    else if (isOnlyBacking && isGivenName (*track, clipsOn (target, *track)))
        track->setName (backingName, um);

    if (backing.existsAsFile())
    {
        result.backingKept = ! clipsOn (target, *track).empty();
        result.backingPlaced = ! result.backingKept && placeBacking (target, *track, backing, um).has_value();
    }

    result.backingTrack = track;
    return result;
}

} // namespace carve::model::ustsong

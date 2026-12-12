#include "ClipSync.h"

#include "ClipContent.h"
#include "EngineIds.h"
#include "InstrumentSync.h"
#include "SongTempo.h"

namespace carve::sync::detail
{

namespace
{
    // Stamped onto the wave clip built for a model AUDIOCLIP, the way an
    // effect plugin is stamped with its Effect's id: it is what lets a resync
    // recognise a placement it has already built and leave it -- and the audio
    // tracktion has read off disk for it -- alone.
    const juce::Identifier audioClipIdProperty ("carveAudioClipId");
    const juce::Identifier midiClipIdProperty ("carvePlaylistClipId");

    juce::String getPlaylistClipId (const te::Clip& clip)
    {
        return clip.state.getProperty (midiClipIdProperty).toString();
    }

    te::MidiClip* findMidiClip (te::AudioTrack& track, const juce::String& placementId)
    {
        if (placementId.isEmpty())
            return nullptr;

        for (auto clip : track.getClips())
            if (auto midi = dynamic_cast<te::MidiClip*> (clip))
                if (getPlaylistClipId (*midi) == placementId)
                    return midi;

        return nullptr;
    }

    // Where a placement sits on the timeline, in the Edit's own units. The
    // offset is measured from beat zero rather than from the clip's start:
    // both give the same duration at a constant tempo, and it can't come out
    // negative for a clip trimmed further than its own start position.
    te::ClipPosition toClipPosition (te::Edit& edit, const model::AudioClip& placement)
    {
        // The start is musical, so it moves with the tempo; the length and the
        // offset describe a span of the source file, which no tempo change can
        // stretch, so they are already the units the Edit wants.
        const auto start = edit.tempoSequence.toTime (te::BeatPosition::fromBeats (placement.getStart()));

        return { te::TimeRange (start, te::TimeDuration::fromSeconds (placement.getLengthSeconds())),
                 te::TimeDuration::fromSeconds (placement.getOffsetSeconds()) };
    }

    // Times round-trip through the tempo sequence, so compare with a tolerance
    // rather than re-setting (and re-notifying) the position on every sync.
    bool positionsMatch (const te::ClipPosition& a, const te::ClipPosition& b)
    {
        constexpr double tolerance = 1.0e-6;

        return std::abs ((a.getStart() - b.getStart()).inSeconds()) < tolerance
                && std::abs ((a.getLength() - b.getLength()).inSeconds()) < tolerance
                && std::abs ((a.getOffset() - b.getOffset()).inSeconds()) < tolerance;
    }

} // namespace

juce::String getAudioClipId (const te::Clip& clip)
{
    return clip.state.getProperty (audioClipIdProperty).toString();
}

// Reconciles an audio generator's track against its placements, in the
// spirit of the effect chain: only what changed is touched. Re-inserting a
// wave clip would throw away the file tracktion has already opened and cut
// whatever it is playing, and a placement is re-synced every time anything
// else in the song is edited.
void syncAudioClips (const model::Song& song, const model::Generator& generator,
                     te::Edit& edit, te::AudioTrack& track)
{
    std::vector<model::AudioClip> placements;

    for (const auto& clip : song.getPlaylist().getAudioClips())
        if (clip.getGeneratorId() == generator.getId() && clip.getFile().existsAsFile())
        {
            // Without an id there is nothing to match a live clip by, so
            // this one would be torn down and rebuilt on every resync --
            // worse than not playing. Song::ensureClipIds gives every
            // loaded placement one; this covers a song built in memory.
            jassert (clip.getId().isNotEmpty());

            if (clip.getId().isNotEmpty())
                placements.push_back (clip);
        }

    // Copy: removal mutates the list we would be walking. Anything without
    // a placement goes, which also clears the MIDI clips left behind by a
    // generator that was an instrument until a moment ago.
    for (auto clip : juce::Array<te::Clip*> (track.getClips()))
    {
        const auto id = getAudioClipId (*clip);
        const auto stillWanted = id.isNotEmpty()
                                  && std::any_of (placements.begin(), placements.end(),
                                                  [&] (const model::AudioClip& p) { return p.getId() == id; });

        if (! stillWanted)
            clip->removeFromParent();
    }

    for (const auto& placement : placements)
    {
        const auto position = toClipPosition (edit, placement);
        te::WaveAudioClip* existing = nullptr;

        for (auto clip : track.getClips())
            if (getAudioClipId (*clip) == placement.getId())
                if (auto wave = dynamic_cast<te::WaveAudioClip*> (clip))
                {
                    existing = wave;
                    break;
                }

        if (existing == nullptr)
        {
            // insertWaveClip reads the file to work out what it is looking
            // at, so this is the one part of a sync that touches the disk.
            auto wave = track.insertWaveClip (placement.getName(), placement.getFile(),
                                              position, false);
            if (wave == nullptr)
                continue;

            wave->state.setProperty (audioClipIdProperty, placement.getId(), nullptr);
            continue;
        }

        if (existing->getSourceFileReference().getFile() != placement.getFile())
            existing->getSourceFileReference().setToDirectFileReference (placement.getFile(), false);

        if (! positionsMatch (existing->getPosition(), position))
            existing->setPosition (position);

        if (existing->getName() != placement.getName())
            existing->setName (placement.getName());
    }
}

// Moves the generator's MIDI clips to where the playlist now puts them and
// changes nothing else: a tempo change moves every clip but rewrites none.
// Clips are found by placement id, the key rebuildClips stamps on them.
// False when a placement has no clip to move -- not yet built, or pattern
// mode, whose clips sit at beat zero regardless -- and the caller falls
// back to a full resync.
bool repositionPatternClips (const model::Song& song, const model::Generator& generator,
                             te::Edit& edit, te::AudioTrack& track)
{
    for (const auto& placement : song.getPlaylist().getClips())
    {
        if (placement.getGeneratorId() != generator.getId())
            continue;

        auto pattern = generator.findPattern (placement.getPatternId());
        if (! pattern)
            continue;

        const auto patternLength = pattern->getLengthBeats();
        const auto clipLength = placement.getLength (patternLength);

        if (patternLength <= 0.0 || clipLength <= 0.0)
            continue;

        auto clip = findMidiClip (track, placement.getId());
        if (clip == nullptr)
            return false;

        const auto startBeat = placement.getStart();
        const te::BeatRange beats (te::BeatPosition::fromBeats (startBeat),
                                   te::BeatPosition::fromBeats (startBeat + clipLength));
        const te::ClipPosition wanted { edit.tempoSequence.toTime (beats), te::TimeDuration() };

        if (! positionsMatch (clip->getPosition(), wanted))
            clip->setPosition (wanted);
    }

    return true;
}

// The perf probe's name for rebuilding a track's clips, by what they
// hold: the costly compilers get a line of their own.
const char* clipsScopeName (sync::NoteContent content)
{
    switch (content)
    {
        case sync::NoteContent::modelledTriggers:   return "sync.clips.vocal";
        case sync::NoteContent::voicebankTriggers:  return "sync.clips.utau";
        case sync::NoteContent::breakTriggers:      return "sync.clips.break";
        case sync::NoteContent::bassTriggers:
        case sync::NoteContent::notes:              return "sync.clips";
    }

    return "sync.clips";
}

// Reconciles the track's MIDI clips against the playlist instead of
// deleting and recreating them, so the common edit (notes changing inside
// a pattern) rewrites a clip's MidiList in place. tracktion still rebuilds
// the playback graph for that, but the clip's node survives the rebuild
// by id, sounding notes and all (see newClipAdded in EngineSetup.h).
//
// Clips are matched to placements by the placement's id, stamped on the
// clip when it is made, the way syncAudioClips does for wave clips. So a
// deleted placement's clip is the one that goes -- and its node with it,
// which is how the engine knows to turn off what it was sounding -- and a
// moved placement keeps its clip. Matched positionally, as this once was,
// a deletion rewrote every clip after it and removed the last, and a
// note sounding in the deleted clip rang on until its neighbour's new
// position was reached.
std::vector<CompiledClip> compileClips (const model::Song& song, const model::Generator& generator,
                                        const tracktion::tempo::Sequence& tempo,
                                        plugins::UtauSinger* singer, plugins::VocalModelSinger* vocalModel,
                                        const Audition* audition, double auditionLoopBeats)
{
    std::vector<CompiledClip> compiled;

    using Content = sync::NoteContent;
    const auto content = sync::findNoteContent (generator.getType());

    auto contentFor = [&] (CompiledClip& want, const model::Pattern& pattern, double patternLength,
                           double clipLength, int transpose, double clipStartBeat)
    {
        switch (content)
        {
            case Content::voicebankTriggers:
                if (singer != nullptr)
                    want.triggers = wantedTriggersFor (*singer, pattern, patternLength, clipLength, transpose,
                                                       clipStartBeat, tempo);
                break;

            case Content::modelledTriggers:
                if (vocalModel != nullptr)
                    want.triggers = wantedVocalTriggersFor (*vocalModel, pattern, patternLength, clipLength, transpose,
                                                            clipStartBeat, tempo, want.id);
                break;

            case Content::breakTriggers:
                wantedBreakContentFor (pattern, patternLength, clipLength, transpose, clipStartBeat,
                                       tempo, want.notes, want.triggers);
                break;

            case Content::bassTriggers:
                wantedBassContentFor (pattern, patternLength, clipLength, transpose, clipStartBeat,
                                      tempo, want.notes, want.triggers);
                break;

            case Content::notes:
                want.notes = wantedNotesFor (pattern, patternLength, clipLength, transpose);
                break;
        }

        want.controllers = wantedControllersFor (generator, pattern, patternLength, clipLength);
    };

    // Pattern mode: this generator's auditioned pattern from beat zero,
    // repeated out to the shared loop length so it keeps time with the
    // longest one -- and nothing on the track of a generator without an
    // entry. The clip id carries the generator as well as the pattern:
    // ids are matched per track, but a pattern copied to another
    // generator keeps its id, and two tracks sharing a key would be one
    // rename away from confusing each other.
    if (audition != nullptr)
    {
        if (const auto* entry = audition->findEntry (generator.getId()))
            if (auto pattern = generator.findPattern (entry->patternId))
                if (const auto length = pattern->getLengthBeats(); length > 0.0 && auditionLoopBeats > 0.0)
                {
                    CompiledClip want { "audition:" + generator.getId() + ":" + pattern->getId(),
                                        pattern->getName(), 0.0, auditionLoopBeats, {}, {}, {} };
                    contentFor (want, *pattern, length, auditionLoopBeats, 0, 0.0);
                    compiled.push_back (std::move (want));
                }
    }
    else for (const auto& placement : song.getPlaylist().getClips())
    {
        if (placement.getGeneratorId() != generator.getId())
            continue;

        auto pattern = generator.findPattern (placement.getPatternId());
        if (! pattern)
            continue;

        const auto patternLength = pattern->getLengthBeats();
        const auto clipLength = placement.getLength (patternLength);

        if (patternLength <= 0.0 || clipLength <= 0.0)
            continue;

        // Without an id there is nothing to match a live clip by: see the
        // same check in syncAudioClips.
        jassert (placement.getId().isNotEmpty());

        if (placement.getId().isEmpty())
            continue;

        const auto startBeat = placement.getStart();
        CompiledClip want { placement.getId(), pattern->getName(), startBeat, clipLength, {}, {}, {} };
        contentFor (want, *pattern, patternLength, clipLength, placement.getTranspose(), startBeat);
        compiled.push_back (std::move (want));
    }

    return compiled;
}

namespace
{
    // What a singer's pass reads, as text: equal text, equal pass. See
    // compileClipsPreparing.
    juce::String passInputsOf (const model::Song& song, const model::Generator& generator,
                               std::uint32_t epoch, const Audition* audition, double auditionLoopBeats)
    {
        juce::MemoryOutputStream out;
        out << (int) epoch << '\n';

        // The song's own properties, its tempo and its metre.
        for (int i = 0; i < song.state.getNumProperties(); ++i)
            out << song.state.getPropertyName (i).toString() << '=' << song.state[song.state.getPropertyName (i)].toString() << '\n';
        for (const auto& type : { model::ids::TEMPOS, model::ids::TIMESIGS })
            if (const auto child = song.state.getChildWithName (type); child.isValid())
                out << child.toXmlString() << '\n';

        // The generator, without its mixer and its effects. Its INSTRUMENT
        // stays: the singer's knobs (the modelled voice plans with some).
        auto own = generator.state.createCopy();
        for (const auto& property : { model::ids::volumeDb, model::ids::pan, model::ids::mute, model::ids::solo, model::ids::groupId })
            own.removeProperty (property, nullptr);
        for (const auto& type : { model::ids::AUTOMATION, model::ids::MODIFIERS, model::ids::SENDS, model::ids::EFFECTS })
            own.removeChild (own.getChildWithName (type), nullptr);
        out << own.toXmlString() << '\n';

        for (const auto& placement : song.getPlaylist().getClips())
            if (placement.getGeneratorId() == generator.getId())
                out << placement.state.toXmlString() << '\n';

        if (audition != nullptr)
        {
            out << "audition " << auditionLoopBeats << '\n';
            for (const auto& entry : audition->entries)
                out << entry.generatorId << ' ' << entry.patternId << '\n';
        }
        return out.toString();
    }
}

std::vector<CompiledClip> compileClipsPreparing (const model::Song& song, const model::Generator& generator,
                                                 const tracktion::tempo::Sequence& tempo,
                                                 plugins::UtauSinger* singer, plugins::VocalModelSinger* vocalModel,
                                                 const Audition* audition, double auditionLoopBeats)
{
    const void* preparer = singer != nullptr ? static_cast<const void*> (singer) : vocalModel;
    if (preparer == nullptr)
        return compileClips (song, generator, tempo, singer, vocalModel, audition, auditionLoopBeats);

    // Each singer's last pass, by the singer. The weak reference tells a
    // singer since deleted from a new one made at the same address, which
    // has prepared nothing yet. A singer gone leaves its entry behind until
    // the map is next cleared; a handful at most. Message thread only.
    struct Pass
    {
        std::weak_ptr<const void> singer;
        juce::String inputs;
        std::vector<CompiledClip> clips;
    };
    static std::map<const void*, Pass> lastPasses;

    const std::shared_ptr<const void> alive = singer != nullptr ? std::shared_ptr<const void> (singer->weak_from_this().lock())
                                                                : std::shared_ptr<const void> (vocalModel->weak_from_this().lock());
    auto inputs = passInputsOf (song, generator, singer != nullptr ? singer->getPreparedEpoch() : 0u,
                                audition, auditionLoopBeats);
    if (const auto found = lastPasses.find (preparer);
        found != lastPasses.end() && alive != nullptr && found->second.singer.lock() == alive && found->second.inputs == inputs)
        return found->second.clips;

    if (singer != nullptr)
        singer->beginPreparing();
    if (vocalModel != nullptr)
        vocalModel->beginPreparing();

    auto compiled = compileClips (song, generator, tempo, singer, vocalModel, audition, auditionLoopBeats);

    if (singer != nullptr)
        singer->endPreparing();
    if (vocalModel != nullptr)
        vocalModel->endPreparing();

    if (lastPasses.size() > 32)
        lastPasses.clear();
    lastPasses[preparer] = { alive, std::move (inputs), compiled };
    return compiled;
}

void rebuildClips (const model::Song& song, const model::Generator& generator,
                   te::Edit& edit, te::AudioTrack& track,
                   const Audition* audition, double auditionLoopBeats)
{
    using Content = sync::NoteContent;
    const auto content = sync::findNoteContent (generator.getType());

    // A singer gets triggers in place of notes (see wantedTriggersFor),
    // and is told which of its notes are still in the song once they have
    // all been asked for.
    auto* singerShell = content == Content::voicebankTriggers
                            ? dynamic_cast<plugins::UtauPlugin*> (findInstrument (track)) : nullptr;
    auto* vocalShell = content == Content::modelledTriggers
                           ? dynamic_cast<plugins::VocalModelPlugin*> (findInstrument (track)) : nullptr;
    auto* singer = singerShell != nullptr ? &singerShell->getSinger() : nullptr;
    auto* vocalModel = vocalShell != nullptr ? &vocalShell->getSinger() : nullptr;

    // The model's own tempo map: the Edit's, made the same way (SongTempo.h).
    const auto desired = compileClipsPreparing (song, generator, tempoSequenceOf (song), singer, vocalModel,
                                                audition, auditionLoopBeats);

    auto timeOf = [&edit] (const CompiledClip& want)
    {
        const te::BeatRange beats (te::BeatPosition::fromBeats (want.startBeat),
                                   te::BeatPosition::fromBeats (want.startBeat + want.lengthBeats));
        return edit.tempoSequence.toTime (beats);
    };

    // Copy: removal mutates the list we would be walking. Anything that is
    // not the clip of a placement still on the playlist goes.
    for (auto clip : juce::Array<te::Clip*> (track.getClips()))
    {
        const auto id = getPlaylistClipId (*clip);
        const auto stillWanted = dynamic_cast<te::MidiClip*> (clip) != nullptr
                                  && id.isNotEmpty()
                                  && std::any_of (desired.begin(), desired.end(),
                                                  [&] (const CompiledClip& d) { return d.id == id; });

        if (! stillWanted)
            clip->removeFromParent();
    }

    for (const auto& want : desired)
    {
        auto midiClip = findMidiClip (track, want.id);

        if (midiClip == nullptr)
        {
            midiClip = track.insertMIDIClip (want.name, timeOf (want), nullptr).get();

            if (midiClip == nullptr)
                continue;

            midiClip->state.setProperty (midiClipIdProperty, want.id, nullptr);
        }

        if (midiClip->getName() != want.name)
            midiClip->setName (want.name);

        if (const te::ClipPosition position { timeOf (want), te::TimeDuration() };
            ! positionsMatch (midiClip->getPosition(), position))
            midiClip->setPosition (position);

        if (! sequenceMatches (*midiClip, want.notes) || ! triggersMatch (*midiClip, want.triggers)
             || ! controllersMatch (*midiClip, want.controllers))
        {
            auto& sequence = midiClip->getSequence();
            sequence.clear (nullptr);

            for (const auto& note : want.notes)
                sequence.addNote (note.pitch,
                                  te::BeatPosition::fromBeats (note.startBeats),
                                  te::BeatDuration::fromBeats (note.lengthBeats),
                                  note.velocity, 0, nullptr);

            for (const auto& controller : want.controllers)
                sequence.addControllerEvent (te::BeatPosition::fromBeats (controller.beat),
                                             controller.type, controller.value, nullptr);

            for (const auto& trigger : want.triggers)
                sequence.addSysExEvent (juce::MidiMessage::createSysExMessage (trigger.data.getData(),
                                                                              (int) trigger.data.getSize()),
                                        te::BeatPosition::fromBeats (trigger.startBeats), nullptr);
        }
    }
}

} // namespace carve::sync::detail

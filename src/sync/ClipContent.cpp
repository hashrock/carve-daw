#include "ClipContent.h"

#include <tuple>

#include "model/PatternSplit.h"

namespace carve::sync::detail
{

namespace
{
    constexpr double controllerStepBeats = 1.0 / 64.0;

    int typeOf (model::Pattern::Controller controller)
    {
        switch (controller)
        {
            case model::Pattern::Controller::pitchBend:     return controllerType::pitchWheel;
            case model::Pattern::Controller::singDynamics:  return 11;   // Expression
            case model::Pattern::Controller::modWheel:
            case model::Pattern::Controller::singPitch:     return 1;
        }

        return 1;
    }

    int controllerValue (model::Pattern::Controller controller, float value)
    {
        if (controller == model::Pattern::Controller::pitchBend)
            return juce::jlimit (0, 16383, 8192 + juce::roundToInt (value * 8191.0f));

        // Whole CC steps (the engine sends the top 7 bits), so what the
        // singer reads back is exactly dynamicsFromStep's.
        if (controller == model::Pattern::Controller::singDynamics)
            return model::Pattern::dynamicsToStep (value) << 7;

        return juce::jlimit (0, 16383, juce::roundToInt (value * 16383.0f));
    }

} // namespace

std::vector<WantedNote> wantedNotesFor (const model::Pattern& pattern, double patternLength,
                                        double clipLength, int transpose)
{
    std::vector<WantedNote> wanted;
    const auto notes = pattern.getNotes();

    // A placement can be longer than its pattern, in which case the
    // pattern repeats, and shorter, in which case it is cut off. The
    // repeat count is capped so a pattern shortened to almost nothing
    // can't spin here.
    constexpr int maxRepeats = 512;

    for (int repeat = 0; repeat < maxRepeats; ++repeat)
    {
        const auto offset = repeat * patternLength;

        if (offset >= clipLength - 1.0e-9)
            break;

        for (const auto& note : notes)
        {
            const auto noteStart = offset + note.getStart();

            if (noteStart >= clipLength - 1.0e-9)
                continue;

            wanted.push_back ({ model::Note::clampPitch (note.getPitch() + transpose),
                                noteStart,
                                std::min (note.getLength(), clipLength - noteStart),
                                note.getVelocity() });
        }
    }

    return wanted;
}

std::vector<WantedController> wantedControllersFor (const model::Generator& generator, const model::Pattern& pattern,
                                                    double patternLength, double clipLength)
{
    std::vector<WantedController> wanted;
    constexpr int maxRepeats = 512;

    for (auto controller : { model::Pattern::Controller::pitchBend, model::Pattern::Controller::modWheel,
                             model::Pattern::Controller::singDynamics })
    {
        if (! generator.readsController (controller))
            continue;

        const auto points = pattern.getControllerPoints (controller);

        if (points.empty())
            continue;

        const auto type = typeOf (controller);
        const auto rest = controllerValue (controller, model::Pattern::restingValue (controller));
        int last = -1;

        auto add = [&] (double beat, float value)
        {
            const auto v = controllerValue (controller, value);

            if (v != last && beat < clipLength - 1.0e-9)
            {
                wanted.push_back ({ type, beat, v });
                last = v;
            }
        };

        for (int repeat = 0; repeat < maxRepeats; ++repeat)
        {
            const auto offset = repeat * patternLength;

            if (offset >= clipLength - 1.0e-9)
                break;

            // Each repeat starts from where the curve starts, the wheel
            // at rest unless a point says otherwise at beat zero.
            add (offset, pattern.getControllerValue (controller, 0.0));

            for (size_t i = 0; i < points.size(); ++i)
            {
                const auto& point = points[i];

                if (point.beat >= patternLength)
                    break;

                if (i > 0)
                {
                    const auto& before = points[i - 1];

                    for (auto beat = before.beat + controllerStepBeats; beat < point.beat - 1.0e-9;
                         beat += controllerStepBeats)
                        add (offset + beat, pattern.getControllerValue (controller, beat));
                }

                add (offset + point.beat, point.value);
            }
        }

        // Back at rest just before the clip ends, inside it so it is played.
        if (last != rest)
            wanted.push_back ({ type, std::max (0.0, clipLength - controllerStepBeats / 4.0), rest });
    }

    return wanted;
}

// What every clip of a generator holds, compiled from the model: the
// playlist's placements in order, or Pattern mode's audition.
std::vector<CompiledClip> compileClips (const model::Song& song, const model::Generator& generator,
                                        const TempoSequence& tempo,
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

        const auto clipLength = placement.getLength (pattern->getLengthBeats());
        const auto patternLength = placement.getPlayedLength (pattern->getLengthBeats());

        if (patternLength <= 0.0 || clipLength <= 0.0)
            continue;

        // Without an id there is nothing to match a live clip by: see the
        // same check in syncAudioClips.
        jassert (placement.getId().isNotEmpty());

        if (placement.getId().isEmpty())
            continue;

        const auto startBeat = placement.getStart();
        CompiledClip want { placement.getId(), pattern->getName(), startBeat, clipLength, {}, {}, {} };
        // A placement that leaves out its pattern's head plays the rest of it
        // as if that were the pattern.
        contentFor (want, placement.getOffset() > 0.0 ? model::patternsplit::withoutHead (*pattern, placement.getOffset())
                                                      : *pattern,
                    patternLength, clipLength, placement.getTranspose(), startBeat);
        compiled.push_back (std::move (want));
    }

    return compiled;
}

namespace
{
    // The song's and the generator's part of a singer's pass inputs.
    void writeTreeInputs (juce::MemoryOutputStream& out, const model::Song& song, const model::Generator& generator)
    {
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
    }

    // What a singer's pass reads, as text: equal text, equal pass. See
    // compileClipsPreparing. `treeKey`, when given, stands for the song's and
    // the generator's part of it (ClipCache::passKey), which is then not
    // written out.
    juce::String passInputsOf (const model::Song& song, const model::Generator& generator,
                               std::uint32_t epoch, const Audition* audition, double auditionLoopBeats,
                               const juce::String* treeKey)
    {
        juce::MemoryOutputStream out;
        out << (int) epoch << '\n';
        if (treeKey != nullptr)
            out << *treeKey << '\n';
        else
            writeTreeInputs (out, song, generator);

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
                                                 const TempoSequence& tempo,
                                                 plugins::UtauSinger* singer, plugins::VocalModelSinger* vocalModel,
                                                 const Audition* audition, double auditionLoopBeats,
                                                 const juce::String* treeKey)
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
                                audition, auditionLoopBeats, treeKey);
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

} // namespace carve::sync::detail

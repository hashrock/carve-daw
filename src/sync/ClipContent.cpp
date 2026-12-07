#include "ClipContent.h"

#include <tuple>

namespace carve::sync::detail
{

namespace
{
    constexpr double controllerStepBeats = 1.0 / 64.0;

    int controllerType (model::Pattern::Controller controller)
    {
        switch (controller)
        {
            case model::Pattern::Controller::pitchBend:     return te::MidiControllerEvent::pitchWheelType;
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

        const auto type = controllerType (controller);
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

bool controllersMatch (const te::MidiClip& clip, const std::vector<WantedController>& wanted)
{
    const auto& live = clip.getSequence().getControllerEvents();

    if ((size_t) live.size() != wanted.size())
        return false;

    std::vector<bool> used (wanted.size(), false);

    for (const auto* event : live)
    {
        bool found = false;

        for (size_t i = 0; i < wanted.size() && ! found; ++i)
            if (! used[i] && wanted[i].type == event->getType() && wanted[i].value == event->getControllerValue()
                 && std::abs (wanted[i].beat - event->getBeatPosition().inBeats()) < 1.0e-6)
                used[i] = found = true;

        if (! found)
            return false;
    }

    return true;
}

bool triggersMatch (const te::MidiClip& clip, const std::vector<WantedTrigger>& wanted)
{
    const auto& live = clip.getSequence().getSysexEvents();

    if ((size_t) live.size() != wanted.size())
        return false;

    // Both sorted by beat; ties come out of the MidiList in an unspecified
    // order, so a tie is compared as a set.
    std::vector<bool> used (wanted.size(), false);

    for (const auto* event : live)
    {
        const auto message = event->getMessage();
        const juce::MemoryBlock data (message.getSysExData(), (size_t) juce::jmax (0, message.getSysExDataSize()));
        bool found = false;

        for (size_t i = 0; i < wanted.size() && ! found; ++i)
            if (! used[i] && wanted[i].data == data
                 && std::abs (wanted[i].startBeats - event->getBeatPosition().inBeats()) < 1.0e-6)
                used[i] = found = true;

        if (! found)
            return false;
    }

    return true;
}

// Compared as sets: the MidiList keeps its notes sorted by start beat with
// an unspecified order for ties, and the wanted list is in pattern order,
// so both sides are put into one canonical order first.
bool sequenceMatches (const te::MidiClip& clip, std::vector<WantedNote> wanted)
{
    const auto& liveNotes = clip.getSequence().getNotes();

    if ((size_t) liveNotes.size() != wanted.size())
        return false;

    std::vector<WantedNote> live;
    live.reserve (wanted.size());

    for (const auto* note : liveNotes)
        live.push_back ({ note->getNoteNumber(), note->getStartBeat().inBeats(),
                          note->getLengthBeats().inBeats(), note->getVelocity() });

    const auto order = [] (const WantedNote& a, const WantedNote& b)
    {
        return std::tie (a.startBeats, a.pitch, a.lengthBeats, a.velocity)
             < std::tie (b.startBeats, b.pitch, b.lengthBeats, b.velocity);
    };
    std::sort (live.begin(), live.end(), order);
    std::sort (wanted.begin(), wanted.end(), order);

    for (size_t i = 0; i < wanted.size(); ++i)
        if (live[i].pitch != wanted[i].pitch
             || live[i].velocity != wanted[i].velocity
             || std::abs (live[i].startBeats - wanted[i].startBeats) > 1.0e-6
             || std::abs (live[i].lengthBeats - wanted[i].lengthBeats) > 1.0e-6)
            return false;

    return true;
}

} // namespace carve::sync::detail

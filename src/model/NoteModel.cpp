// A note's extras beyond pitch, start, length and velocity: play modes,
// retriggers, rolls, tuning, slides, techniques and singing parameters.

#include "SongModel.h"
#include "SongTree.h"

#include <cmath>
#include <type_traits>

namespace carve::model
{

using namespace songtree;

//==============================================================================
// Note extras

namespace
{
    const char* playModeKey (Note::PlayMode mode)
    {
        switch (mode)
        {
            case Note::PlayMode::reverse:   return "reverse";
            case Note::PlayMode::tapeStop:  return "stop";
            case Note::PlayMode::fadeIn:    return "fadein";
            case Note::PlayMode::fadeOut:   return "fadeout";
            case Note::PlayMode::buzz:      return "buzz";
            case Note::PlayMode::forward:   break;
        }

        return "";
    }
}

Note::PlayMode Note::getPlayMode() const
{
    const auto key = state[ids::play].toString();

    for (auto mode : { PlayMode::reverse, PlayMode::tapeStop, PlayMode::fadeIn, PlayMode::fadeOut, PlayMode::buzz })
        if (key == playModeKey (mode))
            return mode;

    return PlayMode::forward;
}

void Note::setPlayMode (PlayMode mode, juce::UndoManager* um)
{
    if (mode == PlayMode::forward)
        state.removeProperty (ids::play, um);
    else
        state.setProperty (ids::play, playModeKey (mode), um);
}

juce::String Note::getPlayModeName (PlayMode mode)
{
    switch (mode)
    {
        case PlayMode::reverse:   return "Reverse";
        case PlayMode::tapeStop:  return "Tape Stop";
        case PlayMode::fadeIn:    return "Fade In";
        case PlayMode::fadeOut:   return "Fade Out";
        case PlayMode::buzz:      return "Buzz";
        case PlayMode::forward:   break;
    }

    return "Forward";
}

int Note::getRetrigger() const
{
    const int value = state.getProperty (ids::retrig, 0);

    for (auto division : retriggerDivisions)
        if (value == division)
            return value;

    return 0;
}

void Note::setRetrigger (int divisionsPerBeat, juce::UndoManager* um)
{
    // Snapped to the nearest one offered, so a hand-written 5 is a 4 rather
    // than a roll nothing else can show.
    int best = 0;

    if (divisionsPerBeat > 0)
    {
        best = retriggerDivisions[0];

        for (auto division : retriggerDivisions)
            if (std::abs (division - divisionsPerBeat) < std::abs (best - divisionsPerBeat))
                best = division;
    }

    if (best == 0)
        state.removeProperty (ids::retrig, um);
    else
        state.setProperty (ids::retrig, best, um);
}

int Note::getBuzzPitch() const
{
    return juce::jlimit (lowestBuzzPitch, highestBuzzPitch, (int) state.getProperty (ids::buzz, defaultBuzzPitch));
}

void Note::setBuzzPitch (int midiNote, juce::UndoManager* um)
{
    const auto clamped = juce::jlimit (lowestBuzzPitch, highestBuzzPitch, midiNote);

    if (clamped == defaultBuzzPitch)
        state.removeProperty (ids::buzz, um);
    else
        state.setProperty (ids::buzz, clamped, um);
}

void Note::setBuzzRamped (bool ramped, juce::UndoManager* um)
{
    if (ramped)
        state.setProperty (ids::buzzRamp, true, um);
    else
        state.removeProperty (ids::buzzRamp, um);
}

int Note::getTune() const
{
    return juce::jlimit (-maxTune, maxTune, (int) state.getProperty (ids::tune, 0));
}

void Note::setTune (int semitones, juce::UndoManager* um)
{
    const auto clamped = juce::jlimit (-maxTune, maxTune, semitones);

    if (clamped == 0)
        state.removeProperty (ids::tune, um);
    else
        state.setProperty (ids::tune, clamped, um);
}

Note::RollDynamics Note::getRollDynamics() const
{
    const auto key = state[ids::rollDyn].toString();

    if (key == "cresc")    return RollDynamics::crescendo;
    if (key == "decresc")  return RollDynamics::decrescendo;
    return RollDynamics::flat;
}

void Note::setRollDynamics (RollDynamics dynamics, juce::UndoManager* um)
{
    if (dynamics == RollDynamics::flat)
        state.removeProperty (ids::rollDyn, um);
    else
        state.setProperty (ids::rollDyn, dynamics == RollDynamics::crescendo ? "cresc" : "decresc", um);
}

int Note::rollVelocity (int velocity, RollDynamics dynamics, int index, int count)
{
    if (dynamics == RollDynamics::flat || count <= 1)
        return clampVelocity (velocity);

    // From a tenth of the note's velocity to all of it, evenly, over the
    // roll: quiet enough at the bottom that a crescendo comes up out of
    // nothing, loud enough that its first hits are still hits.
    constexpr double floor = 0.1;
    auto t = (double) index / (count - 1);

    if (dynamics == RollDynamics::decrescendo)
        t = 1.0 - t;

    return clampVelocity (juce::roundToInt (velocity * (floor + (1.0 - floor) * t)));
}

int Note::getRollStep() const
{
    return juce::jlimit (-maxRollStep, maxRollStep, (int) state.getProperty (ids::rollStep, 0));
}

void Note::setRollStep (int semitones, juce::UndoManager* um)
{
    const auto clamped = juce::jlimit (-maxRollStep, maxRollStep, semitones);

    if (clamped == 0)
        state.removeProperty (ids::rollStep, um);
    else
        state.setProperty (ids::rollStep, clamped, um);
}

int Note::rollTune (int tune, int step, int index)
{
    return juce::jlimit (-maxRolledTune, maxRolledTune, tune + step * juce::jmax (0, index));
}

void Note::copyExtrasFrom (const juce::ValueTree& source, juce::UndoManager* um)
{
    const Note from (source);
    setLyric (from.getLyric(), um);
    setPlayMode (from.getPlayMode(), um);
    setRetrigger (from.getRetrigger(), um);
    setBuzzPitch (from.getBuzzPitch(), um);
    setBuzzRamped (from.isBuzzRamped(), um);
    setTune (from.getTune(), um);
    setRollDynamics (from.getRollDynamics(), um);
    setRollStep (from.getRollStep(), um);
    setTechnique (from.getTechnique(), um);
    setSlideLength (from.getSlideLength(), um);
    setSlideOut (from.getSlideOut(), um);

    for (int i = 0; i < numSingParams; ++i)
        setSingParam ((SingParam) i, from.getSingParam ((SingParam) i), um);

    setSingColour (from.getSingColour(), um);
}

namespace
{
    // Each SingParam's property and range, in the enum's order. To add one:
    // the enum (SongModel.h, with numSingParams), a row here, its id in
    // ModelIds.h, and a lane for it in app/NoteLanes.h if it is drawn.
    struct SingParamInfo
    {
        Note::SingParam param;
        const juce::Identifier& id;
        int min, max;
    };

    const SingParamInfo singParams[] = {
        { Note::SingParam::vibrato,     ids::singVib,   -100, 100 },
        { Note::SingParam::portamento,  ids::singPorta, -200, 200 },
        { Note::SingParam::consonant,   ids::singCons,  -100, 100 },
        { Note::SingParam::preutter,    ids::singPre,   -150, 150 },
        { Note::SingParam::overlap,     ids::singOvl,   -150, 150 },
    };

    static_assert (std::extent_v<decltype (singParams)> == Note::numSingParams);

    const SingParamInfo& infoOf (Note::SingParam param)
    {
        const auto& info = singParams[(size_t) param];
        jassert (info.param == param);   // the rows out of the enum's order
        return info;
    }
}

int Note::minSingParam (SingParam param)  { return infoOf (param).min; }
int Note::maxSingParam (SingParam param)  { return infoOf (param).max; }

int Note::getSingParam (SingParam param) const
{
    return juce::jlimit (minSingParam (param), maxSingParam (param), (int) state.getProperty (infoOf (param).id, 0));
}

void Note::setSingParam (SingParam param, int value, juce::UndoManager* um)
{
    const auto clamped = juce::jlimit (minSingParam (param), maxSingParam (param), value);

    if (clamped == 0)
        state.removeProperty (infoOf (param).id, um);
    else
        state.setProperty (infoOf (param).id, clamped, um);
}

std::optional<juce::String> Note::getSingColour() const
{
    if (! state.hasProperty (ids::singColour))
        return std::nullopt;

    return state[ids::singColour].toString();
}

void Note::setSingColour (const std::optional<juce::String>& name, juce::UndoManager* um)
{
    if (name)
        state.setProperty (ids::singColour, *name, um);
    else
        state.removeProperty (ids::singColour, um);
}

double Note::getSlideOut() const
{
    const auto most = slideLengths[std::size (slideLengths) - 1];
    return juce::jlimit (-most, most, (double) state.getProperty (ids::slideOut, 0.0));
}

void Note::setSlideOut (double signedBeats, juce::UndoManager* um)
{
    const auto most = slideLengths[std::size (slideLengths) - 1];

    if (std::abs (signedBeats) < 1.0e-9)
        state.removeProperty (ids::slideOut, um);
    else
        state.setProperty (ids::slideOut, juce::jlimit (-most, most, signedBeats), um);
}


double Note::getSlideLength() const
{
    return juce::jlimit (slideLengths[0], slideLengths[std::size (slideLengths) - 1],
                         (double) state.getProperty (ids::slideLen, defaultSlideLength));
}

void Note::setSlideLength (double beats, juce::UndoManager* um)
{
    if (beats <= 0.0 || std::abs (beats - defaultSlideLength) < 1.0e-9)
        state.removeProperty (ids::slideLen, um);
    else
        state.setProperty (ids::slideLen, juce::jmin (beats, slideLengths[std::size (slideLengths) - 1]), um);
}

Note::Technique Note::getTechnique() const
{
    const auto key = state[ids::tech].toString();
    return key == "pluck"  ? Technique::pluck
         : key == "hammer" ? Technique::hammer
         : key == "slide"  ? Technique::slide
                           : Technique::automatic;
}

void Note::setTechnique (Technique technique, juce::UndoManager* um)
{
    if (technique == Technique::automatic)
        state.removeProperty (ids::tech, um);
    else
        state.setProperty (ids::tech, technique == Technique::pluck ? "pluck"
                                    : technique == Technique::hammer ? "hammer" : "slide", um);
}

juce::String Note::getTechniqueName (Technique technique)
{
    switch (technique)
    {
        case Technique::pluck:     return "Pluck";
        case Technique::hammer:    return "Hammer";
        case Technique::slide:     return "Slide";
        case Technique::automatic: break;
    }

    return "Auto";
}

} // namespace carve::model

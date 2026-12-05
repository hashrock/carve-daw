#pragma once

#include <cmath>
#include <iterator>
#include <optional>
#include <vector>

#include "model/SongModel.h"

namespace carve::app::lanes
{

// What the lane under the piano roll shows and edits. All but pitchBend,
// modWheel and singDynamics are a value per note, drawn as a bar under each one the way
// velocity always was; those two are a pattern's controller curves
// (model::Pattern::Controller), drawn as a line across it. The sing* kinds
// are a UTAU singer's per-note offsets (model::Note::SingParam). New kinds
// go at the end: the lane last shown is remembered by number.
enum class Kind { velocity, tune, retrigger, buzzPitch, slideOut, pitchBend, modWheel,
                  singVibrato, singPortamento, singConsonant, singPreutter, singOverlap, singDynamics, rollStep };

inline bool isPerNote (Kind kind)  { return kind != Kind::pitchBend && kind != Kind::modWheel && kind != Kind::singDynamics; }

inline std::optional<model::Note::SingParam> singParamOf (Kind kind)
{
    switch (kind)
    {
        case Kind::singVibrato:     return model::Note::SingParam::vibrato;
        case Kind::singPortamento:  return model::Note::SingParam::portamento;
        case Kind::singConsonant:   return model::Note::SingParam::consonant;
        case Kind::singPreutter:    return model::Note::SingParam::preutter;
        case Kind::singOverlap:     return model::Note::SingParam::overlap;

        case Kind::velocity:
        case Kind::tune:
        case Kind::retrigger:
        case Kind::rollStep:
        case Kind::buzzPitch:
        case Kind::slideOut:
        case Kind::pitchBend:
        case Kind::modWheel:
        case Kind::singDynamics:    return std::nullopt;
    }

    return std::nullopt;
}

inline model::Pattern::Controller controllerOf (Kind kind)
{
    if (kind == Kind::singDynamics)
        return model::Pattern::Controller::singDynamics;

    return kind == Kind::pitchBend ? model::Pattern::Controller::pitchBend : model::Pattern::Controller::modWheel;
}

inline const char* nameOf (Kind kind)
{
    switch (kind)
    {
        case Kind::velocity:   return NEEDS_TRANS ("Velocity");
        case Kind::tune:       return NEEDS_TRANS ("Tune");
        case Kind::retrigger:  return NEEDS_TRANS ("Retrigger");
        case Kind::rollStep:   return NEEDS_TRANS ("Roll Step");
        case Kind::buzzPitch:  return NEEDS_TRANS ("Buzz Pitch");
        case Kind::slideOut:   return NEEDS_TRANS ("Slide Out");
        case Kind::pitchBend:  return NEEDS_TRANS ("Pitch Bend");
        case Kind::modWheel:   return NEEDS_TRANS ("Mod Wheel");
        case Kind::singVibrato:     return NEEDS_TRANS ("Vibrato");
        case Kind::singPortamento:  return NEEDS_TRANS ("Portamento");
        case Kind::singConsonant:   return NEEDS_TRANS ("Consonant Length");
        case Kind::singPreutter:    return NEEDS_TRANS ("Preutterance");
        case Kind::singOverlap:     return NEEDS_TRANS ("Overlap");
        case Kind::singDynamics:    return NEEDS_TRANS ("Dynamics");
    }

    return "";
}

// What the lane's gutter says, in the width of the roll's keyboard.
inline const char* shortNameOf (Kind kind)
{
    switch (kind)
    {
        case Kind::velocity:   return NEEDS_TRANS ("Vel");
        case Kind::tune:       return NEEDS_TRANS ("Tune");
        case Kind::retrigger:  return NEEDS_TRANS ("Roll");
        case Kind::rollStep:   return NEEDS_TRANS ("Step");
        case Kind::buzzPitch:  return NEEDS_TRANS ("Buzz");
        case Kind::slideOut:   return "Slide";   // a key of its own: shortLabelOf
        case Kind::pitchBend:  return NEEDS_TRANS ("Bend");
        case Kind::modWheel:   return NEEDS_TRANS ("Mod");
        case Kind::singVibrato:     return NEEDS_TRANS ("Vib");
        case Kind::singPortamento:  return NEEDS_TRANS ("Port");
        case Kind::singConsonant:   return NEEDS_TRANS ("Cons");
        case Kind::singPreutter:    return NEEDS_TRANS ("Pre");
        case Kind::singOverlap:     return NEEDS_TRANS ("Ovl");
        case Kind::singDynamics:    return NEEDS_TRANS ("Dyn");
    }

    return "";
}

// The gutter's name, translated. A slide out's short name is the bass
// technique's word, which the table gives at full length for the technique
// buttons; the gutter has room for two Japanese characters, so it has a key
// of its own.
inline juce::String shortLabelOf (Kind kind)
{
    if (kind == Kind::slideOut)
        return juce::translate ("Slide (lane gutter)", shortNameOf (kind));

    return TRANS (shortNameOf (kind));
}

// The lanes a generator has: velocity always; what its instrument reads of
// the rest. A lane for a value nothing plays would be a control that does
// nothing.
inline std::vector<Kind> kindsFor (const model::Generator& generator)
{
    std::vector<Kind> kinds { Kind::velocity };

    if (generator.isUtau())
        kinds.insert (kinds.end(), { Kind::singVibrato, Kind::singPortamento, Kind::singConsonant,
                                     Kind::singPreutter, Kind::singOverlap });

    if (generator.isBreak())
        kinds.insert (kinds.end(), { Kind::tune, Kind::retrigger, Kind::rollStep, Kind::buzzPitch });

    if (generator.isElectricBass())
        kinds.push_back (Kind::slideOut);

    if (generator.readsController (model::Pattern::Controller::pitchBend))
        kinds.push_back (Kind::pitchBend);

    if (generator.readsController (model::Pattern::Controller::modWheel))
        kinds.push_back (Kind::modWheel);

    if (generator.readsController (model::Pattern::Controller::singDynamics))
        kinds.push_back (Kind::singDynamics);

    return kinds;
}

//==============================================================================
// Per-note values, as whole steps from minOf to maxOf: a bar's height in the
// lane is its step. Bipolar ones are drawn up and down from a centre line.

inline int minOf (Kind kind)
{
    switch (kind)
    {
        case Kind::velocity:   return model::Note::quietestVelocity;
        case Kind::tune:       return -model::Note::maxTune;
        case Kind::retrigger:  return 0;
        case Kind::rollStep:   return -model::Note::maxRollStep;
        case Kind::buzzPitch:  return model::Note::lowestBuzzPitch;
        case Kind::slideOut:   return -(int) std::size (model::Note::slideLengths);
        case Kind::pitchBend:
        case Kind::modWheel:
        case Kind::singDynamics:   return 0;
        case Kind::singVibrato:
        case Kind::singPortamento:
        case Kind::singConsonant:
        case Kind::singPreutter:
        case Kind::singOverlap:
            return model::Note::minSingParam (*singParamOf (kind));
    }
}

inline int maxOf (Kind kind)
{
    switch (kind)
    {
        case Kind::velocity:   return model::Note::loudestVelocity;
        case Kind::tune:       return model::Note::maxTune;
        case Kind::retrigger:  return (int) std::size (model::Note::retriggerDivisions);
        case Kind::rollStep:   return model::Note::maxRollStep;
        case Kind::buzzPitch:  return model::Note::highestBuzzPitch;
        case Kind::slideOut:   return (int) std::size (model::Note::slideLengths);
        case Kind::pitchBend:
        case Kind::modWheel:
        case Kind::singDynamics:   return 1;
        case Kind::singVibrato:
        case Kind::singPortamento:
        case Kind::singConsonant:
        case Kind::singPreutter:
        case Kind::singOverlap:
            return model::Note::maxSingParam (*singParamOf (kind));
    }
}

inline bool isBipolar (Kind kind)
{
    return kind == Kind::tune || kind == Kind::rollStep || kind == Kind::slideOut || kind == Kind::pitchBend || kind == Kind::singDynamics
           || singParamOf (kind).has_value();
}

inline int valueOf (Kind kind, const model::Note& note)
{
    switch (kind)
    {
        case Kind::velocity:   return note.getVelocity();
        case Kind::tune:       return note.getTune();
        case Kind::rollStep:   return note.getRollStep();
        case Kind::buzzPitch:  return note.getBuzzPitch();

        case Kind::retrigger:
        {
            // Off is step 0, then the divisions from slowest to fastest.
            const auto division = note.getRetrigger();

            for (int i = 0; i < (int) std::size (model::Note::retriggerDivisions); ++i)
                if (model::Note::retriggerDivisions[i] == division)
                    return i + 1;

            return 0;
        }

        case Kind::slideOut:
        {
            // None is step 0; then the lengths, signed by the direction.
            const auto beats = note.getSlideOut();

            if (std::abs (beats) < 1.0e-9)
                return 0;

            int nearest = 0;

            for (int i = 1; i < (int) std::size (model::Note::slideLengths); ++i)
                if (std::abs (std::abs (beats) - model::Note::slideLengths[i])
                     < std::abs (std::abs (beats) - model::Note::slideLengths[nearest]))
                    nearest = i;

            return (beats < 0.0 ? -1 : 1) * (nearest + 1);
        }

        case Kind::pitchBend:
        case Kind::modWheel:
        case Kind::singDynamics:
            return 0;

        case Kind::singVibrato:
        case Kind::singPortamento:
        case Kind::singConsonant:
        case Kind::singPreutter:
        case Kind::singOverlap:
            return note.getSingParam (*singParamOf (kind));
    }
}

inline void setValue (Kind kind, model::Note note, int value, juce::UndoManager* um)
{
    value = juce::jlimit (minOf (kind), maxOf (kind), value);

    if (value == valueOf (kind, note))
        return;

    switch (kind)
    {
        case Kind::velocity:   note.setVelocity (value, um); break;
        case Kind::tune:       note.setTune (value, um); break;
        case Kind::rollStep:   note.setRollStep (value, um); break;
        case Kind::buzzPitch:  note.setBuzzPitch (value, um); break;

        case Kind::retrigger:
            note.setRetrigger (value == 0 ? 0 : model::Note::retriggerDivisions[value - 1], um);
            break;

        case Kind::slideOut:
            note.setSlideOut (value == 0 ? 0.0 : (value < 0 ? -1.0 : 1.0) * model::Note::slideLengths[std::abs (value) - 1], um);
            break;

        case Kind::pitchBend:
        case Kind::modWheel:
        case Kind::singDynamics:
            break;

        case Kind::singVibrato:
        case Kind::singPortamento:
        case Kind::singConsonant:
        case Kind::singPreutter:
        case Kind::singOverlap:
            note.setSingParam (*singParamOf (kind), value, um);
            break;
    }
}

// A step as the gutter shows it while a bar is dragged.
inline juce::String describe (Kind kind, int value)
{
    switch (kind)
    {
        case Kind::tune:
            return value > 0 ? "+" + juce::String (value) : juce::String (value);

        case Kind::rollStep:
            return value == 0 ? TRANS ("none") : TRANS ("<n>/hit").replace ("<n>", (value > 0 ? "+" : "") + juce::String (value));

        case Kind::retrigger:
            return value == 0 ? TRANS ("off")
                              : "1/" + juce::String (model::Note::retriggerDivisions[value - 1] * 4);

        case Kind::buzzPitch:
            return juce::MidiMessage::getMidiNoteName (value, true, true, 3);

        case Kind::slideOut:
        {
            if (value == 0)
                return TRANS ("none");

            const auto beats = model::Note::slideLengths[std::abs (value) - 1];
            return (value < 0 ? TRANS ("down <length>") : TRANS ("up <length>"))
                       .replace ("<length>", "1/" + juce::String (juce::roundToInt (4.0 / beats)));
        }

        case Kind::velocity:
        case Kind::pitchBend:
        case Kind::modWheel:
        case Kind::singDynamics:
            return juce::String (value);

        case Kind::singConsonant:
            // The length it is sung at, against the recording's.
            return value == 0 ? TRANS ("as recorded")
                              : juce::String (std::pow (2.0, value / 100.0), 2) + "x";

        case Kind::singVibrato:
            return value == 0 ? TRANS ("voice") : (value > 0 ? "+" : "") + juce::String (value);

        case Kind::singPortamento:
        case Kind::singPreutter:
        case Kind::singOverlap:
            return value == 0 ? TRANS ("as set") : (value > 0 ? "+" : "") + juce::String (value) + " ms";
    }

    return juce::String (value);
}

// A controller value as the gutter shows it.
inline juce::String describe (Kind kind, float value)
{
    if (kind == Kind::pitchBend)
        return (value > 0.0f ? "+" : "") + juce::String (value * 2.0f, 2) + " st";

    if (kind == Kind::singDynamics)
        return std::abs (value) < 0.05f ? juce::String ("0 dB") : (value > 0.0f ? "+" : "") + juce::String (value, 1) + " dB";

    return juce::String (juce::roundToInt (value * 127.0f));
}

} // namespace carve::app::lanes

#pragma once

#include <cmath>
#include <iterator>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

#include "model/SongModel.h"

namespace carve::app::lanes
{

// What the lane under the piano roll shows and edits. All but pitchBend,
// modWheel and singDynamics are a value per note, drawn as a bar under each one the way
// velocity always was; those three are a pattern's controller curves
// (model::Pattern::Controller), drawn as a line across it. The sing* kinds
// are a UTAU singer's per-note offsets (model::Note::SingParam). New kinds
// go at the end: the lane last shown is remembered by number.
//
// Each kind is one row of laneTable() below, which says all there is to know
// about it. To add a lane: a kind at the end of this enum, and a row in the
// table where it should sit in the menu. The lanes test checks that every
// kind has its row.
enum class Kind { velocity, tune, retrigger, buzzPitch, slideOut, pitchBend, modWheel,
                  singVibrato, singPortamento, singConsonant, singPreutter, singOverlap, singDynamics, rollStep };

constexpr int numKinds = (int) Kind::rollStep + 1;

struct LaneDescriptor
{
    Kind kind;

    // The menu's name, and the gutter's (in the width of the roll's
    // keyboard). Both are translation keys, except when shortKey is set: the
    // gutter's word is another's English, with a key of its own.
    const char* name;
    const char* shortName;
    const char* shortKey = nullptr;

    // A per-note value, as whole steps from min to max: a bar's height in the
    // lane is its step. A curve's are 0..1. Bipolar ones are drawn up and
    // down from a centre line.
    int min = 0, max = 1;
    bool bipolar = false;

    // Whether a generator gets this lane: what its instrument reads. A lane
    // for a value nothing plays would be a control that does nothing.
    bool (*shownFor) (const model::Generator&);

    // A per-note value: how a note's is read and written, as a step.
    int (*get) (const model::Note&) = nullptr;
    void (*set) (model::Note&, int step, juce::UndoManager*) = nullptr;

    // Or a pattern's curve, which is not per note.
    std::optional<model::Pattern::Controller> controller = {};

    // The singer's offset a sing* lane edits.
    std::optional<model::Note::SingParam> singParam = {};

    // A step as the gutter shows it while a bar is dragged; a curve's value
    // the same way. Null: the bare number.
    juce::String (*describeStep) (int) = nullptr;
    juce::String (*describeCurve) (float) = nullptr;
};

//==============================================================================
// What the rows below are made of: the steps that are not just the stored
// number, and the gutter's words.
namespace detail
{
    // A retrigger is off at step 0, then the divisions from slowest to fastest.
    inline int retriggerStep (const model::Note& note)
    {
        const auto division = note.getRetrigger();

        for (int i = 0; i < (int) std::size (model::Note::retriggerDivisions); ++i)
            if (model::Note::retriggerDivisions[i] == division)
                return i + 1;

        return 0;
    }

    inline void setRetriggerStep (model::Note& note, int step, juce::UndoManager* um)
    {
        note.setRetrigger (step == 0 ? 0 : model::Note::retriggerDivisions[step - 1], um);
    }

    // A slide out is none at step 0; then the lengths, signed by the direction.
    inline int slideOutStep (const model::Note& note)
    {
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

    inline void setSlideOutStep (model::Note& note, int step, juce::UndoManager* um)
    {
        note.setSlideOut (step == 0 ? 0.0 : (step < 0 ? -1.0 : 1.0) * model::Note::slideLengths[std::abs (step) - 1], um);
    }

    template <model::Note::SingParam param>
    int singStep (const model::Note& note)  { return note.getSingParam (param); }

    template <model::Note::SingParam param>
    void setSingStep (model::Note& note, int step, juce::UndoManager* um)  { note.setSingParam (param, step, um); }

    template <model::Pattern::Controller controller>
    bool reads (const model::Generator& generator)  { return generator.readsController (controller); }

    // A per-note value's lane, by the type table's word for whether the
    // instrument reads it.
    template <bool model::GeneratorTypeInfo::* field>
    bool readsField (const model::Generator& generator)  { return generator.getTypeInfo().*field; }

    inline juce::String signedNumber (int value)  { return (value > 0 ? "+" : "") + juce::String (value); }

    inline juce::String describeRollStep (int value)
    {
        return value == 0 ? TRANS ("none") : TRANS ("<n>/hit").replace ("<n>", signedNumber (value));
    }

    inline juce::String describeRetrigger (int value)
    {
        return value == 0 ? TRANS ("off")
                          : "1/" + juce::String (model::Note::retriggerDivisions[value - 1] * 4);
    }

    inline juce::String describeBuzzPitch (int value)  { return juce::MidiMessage::getMidiNoteName (value, true, true, 3); }

    inline juce::String describeSlideOut (int value)
    {
        if (value == 0)
            return TRANS ("none");

        const auto beats = model::Note::slideLengths[std::abs (value) - 1];
        return (value < 0 ? TRANS ("down <length>") : TRANS ("up <length>"))
                   .replace ("<length>", "1/" + juce::String (juce::roundToInt (4.0 / beats)));
    }

    // The length it is sung at, against the recording's.
    inline juce::String describeConsonant (int value)
    {
        return value == 0 ? TRANS ("as recorded") : juce::String (std::pow (2.0, value / 100.0), 2) + "x";
    }

    inline juce::String describeVibrato (int value)  { return value == 0 ? TRANS ("voice") : signedNumber (value); }

    inline juce::String describeMilliseconds (int value)
    {
        return value == 0 ? TRANS ("as set") : signedNumber (value) + " ms";
    }

    inline juce::String describeBend (float value)  { return (value > 0.0f ? "+" : "") + juce::String (value * 2.0f, 2) + " st"; }

    inline juce::String describeMidi (float value)  { return juce::String (juce::roundToInt (value * 127.0f)); }

    inline juce::String describeDecibels (float value)
    {
        return std::abs (value) < 0.05f ? juce::String ("0 dB") : (value > 0.0f ? "+" : "") + juce::String (value, 1) + " dB";
    }
}

//==============================================================================
// Every lane, in the order the menu lists them (which kindsFor keeps): the
// note values first, then the curves, which the menu sets apart.
inline std::span<const LaneDescriptor> laneTable()
{
    using model::Note;
    using model::Generator;
    using TypeInfo = model::GeneratorTypeInfo;
    using Controller = model::Pattern::Controller;
    using SingParam = Note::SingParam;
    using namespace detail;

    static const LaneDescriptor table[] = {
        { .kind = Kind::velocity, .name = NEEDS_TRANS ("Velocity"), .shortName = NEEDS_TRANS ("Vel"),
          .min = Note::quietestVelocity, .max = Note::loudestVelocity,
          .shownFor = [] (const Generator&) { return true; },
          .get = [] (const Note& n) { return n.getVelocity(); },
          .set = [] (Note& n, int v, juce::UndoManager* um) { n.setVelocity (v, um); } },

        { .kind = Kind::singVibrato, .name = NEEDS_TRANS ("Vibrato"), .shortName = NEEDS_TRANS ("Vib"),
          .min = Note::minSingParam (SingParam::vibrato), .max = Note::maxSingParam (SingParam::vibrato), .bipolar = true,
          .shownFor = readsField<&TypeInfo::readsSingParams>,
          .get = singStep<SingParam::vibrato>, .set = setSingStep<SingParam::vibrato>,
          .singParam = SingParam::vibrato, .describeStep = describeVibrato },

        { .kind = Kind::singPortamento, .name = NEEDS_TRANS ("Portamento"), .shortName = NEEDS_TRANS ("Port"),
          .min = Note::minSingParam (SingParam::portamento), .max = Note::maxSingParam (SingParam::portamento), .bipolar = true,
          .shownFor = readsField<&TypeInfo::readsSingParams>,
          .get = singStep<SingParam::portamento>, .set = setSingStep<SingParam::portamento>,
          .singParam = SingParam::portamento, .describeStep = describeMilliseconds },

        { .kind = Kind::singConsonant, .name = NEEDS_TRANS ("Consonant Length"), .shortName = NEEDS_TRANS ("Cons"),
          .min = Note::minSingParam (SingParam::consonant), .max = Note::maxSingParam (SingParam::consonant), .bipolar = true,
          .shownFor = readsField<&TypeInfo::readsSingParams>,
          .get = singStep<SingParam::consonant>, .set = setSingStep<SingParam::consonant>,
          .singParam = SingParam::consonant, .describeStep = describeConsonant },

        { .kind = Kind::singPreutter, .name = NEEDS_TRANS ("Preutterance"), .shortName = NEEDS_TRANS ("Pre"),
          .min = Note::minSingParam (SingParam::preutter), .max = Note::maxSingParam (SingParam::preutter), .bipolar = true,
          .shownFor = readsField<&TypeInfo::readsSingParams>,
          .get = singStep<SingParam::preutter>, .set = setSingStep<SingParam::preutter>,
          .singParam = SingParam::preutter, .describeStep = describeMilliseconds },

        { .kind = Kind::singOverlap, .name = NEEDS_TRANS ("Overlap"), .shortName = NEEDS_TRANS ("Ovl"),
          .min = Note::minSingParam (SingParam::overlap), .max = Note::maxSingParam (SingParam::overlap), .bipolar = true,
          .shownFor = readsField<&TypeInfo::readsSingParams>,
          .get = singStep<SingParam::overlap>, .set = setSingStep<SingParam::overlap>,
          .singParam = SingParam::overlap, .describeStep = describeMilliseconds },

        { .kind = Kind::tune, .name = NEEDS_TRANS ("Tune"), .shortName = NEEDS_TRANS ("Tune"),
          .min = -Note::maxTune, .max = Note::maxTune, .bipolar = true,
          .shownFor = readsField<&TypeInfo::readsSliceSettings>,
          .get = [] (const Note& n) { return n.getTune(); },
          .set = [] (Note& n, int v, juce::UndoManager* um) { n.setTune (v, um); },
          .describeStep = signedNumber },

        { .kind = Kind::retrigger, .name = NEEDS_TRANS ("Retrigger"), .shortName = NEEDS_TRANS ("Roll"),
          .min = 0, .max = (int) std::size (Note::retriggerDivisions),
          .shownFor = readsField<&TypeInfo::readsSliceSettings>,
          .get = retriggerStep, .set = setRetriggerStep,
          .describeStep = describeRetrigger },

        { .kind = Kind::rollStep, .name = NEEDS_TRANS ("Roll Step"), .shortName = NEEDS_TRANS ("Step"),
          .min = -Note::maxRollStep, .max = Note::maxRollStep, .bipolar = true,
          .shownFor = readsField<&TypeInfo::readsSliceSettings>,
          .get = [] (const Note& n) { return n.getRollStep(); },
          .set = [] (Note& n, int v, juce::UndoManager* um) { n.setRollStep (v, um); },
          .describeStep = describeRollStep },

        { .kind = Kind::buzzPitch, .name = NEEDS_TRANS ("Buzz Pitch"), .shortName = NEEDS_TRANS ("Buzz"),
          .min = Note::lowestBuzzPitch, .max = Note::highestBuzzPitch,
          .shownFor = readsField<&TypeInfo::readsPlayModes>,
          .get = [] (const Note& n) { return n.getBuzzPitch(); },
          .set = [] (Note& n, int v, juce::UndoManager* um) { n.setBuzzPitch (v, um); },
          .describeStep = describeBuzzPitch },

        // A slide out's short name is the bass technique's word, which the
        // table gives at full length for the technique buttons; the gutter
        // has room for two Japanese characters, so it has a key of its own.
        { .kind = Kind::slideOut, .name = NEEDS_TRANS ("Slide Out"), .shortName = "Slide",
          .shortKey = NEEDS_TRANS ("Slide (lane gutter)"),
          .min = -(int) std::size (Note::slideLengths), .max = (int) std::size (Note::slideLengths), .bipolar = true,
          .shownFor = readsField<&TypeInfo::readsTechniques>,
          .get = slideOutStep, .set = setSlideOutStep,
          .describeStep = describeSlideOut },

        { .kind = Kind::pitchBend, .name = NEEDS_TRANS ("Pitch Bend"), .shortName = NEEDS_TRANS ("Bend"),
          .bipolar = true,
          .shownFor = reads<Controller::pitchBend>,
          .controller = Controller::pitchBend, .describeCurve = describeBend },

        { .kind = Kind::modWheel, .name = NEEDS_TRANS ("Mod Wheel"), .shortName = NEEDS_TRANS ("Mod"),
          .shownFor = reads<Controller::modWheel>,
          .controller = Controller::modWheel, .describeCurve = describeMidi },

        { .kind = Kind::singDynamics, .name = NEEDS_TRANS ("Dynamics"), .shortName = NEEDS_TRANS ("Dyn"),
          .bipolar = true,
          .shownFor = reads<Controller::singDynamics>,
          .controller = Controller::singDynamics, .describeCurve = describeDecibels },
    };

    static_assert (std::extent_v<decltype (table)> == numKinds, "every lanes::Kind needs its row");
    return table;
}

inline const LaneDescriptor& descriptorOf (Kind kind)
{
    const auto table = laneTable();

    for (const auto& row : table)
        if (row.kind == kind)
            return row;

    jassertfalse;   // a kind with no row
    return table.front();
}

//==============================================================================
inline bool isPerNote (Kind kind)  { return ! descriptorOf (kind).controller.has_value(); }

inline std::optional<model::Note::SingParam> singParamOf (Kind kind)  { return descriptorOf (kind).singParam; }

// A per-note lane has no curve; asked anyway, it says the mod wheel.
inline model::Pattern::Controller controllerOf (Kind kind)
{
    return descriptorOf (kind).controller.value_or (model::Pattern::Controller::modWheel);
}

inline const char* nameOf (Kind kind)       { return descriptorOf (kind).name; }
inline const char* shortNameOf (Kind kind)  { return descriptorOf (kind).shortName; }

// The gutter's name, translated.
inline juce::String shortLabelOf (Kind kind)
{
    const auto& lane = descriptorOf (kind);
    return juce::translate (lane.shortKey != nullptr ? lane.shortKey : lane.shortName, lane.shortName);
}

// The lanes a generator has, in the menu's order: velocity always; what its
// instrument reads of the rest.
inline std::vector<Kind> kindsFor (const model::Generator& generator)
{
    std::vector<Kind> kinds;

    for (const auto& row : laneTable())
        if (row.shownFor (generator))
            kinds.push_back (row.kind);

    return kinds;
}

inline int minOf (Kind kind)      { return descriptorOf (kind).min; }
inline int maxOf (Kind kind)      { return descriptorOf (kind).max; }
inline bool isBipolar (Kind kind) { return descriptorOf (kind).bipolar; }

// A note's value as a step; 0 for a curve's lane.
inline int valueOf (Kind kind, const model::Note& note)
{
    const auto& lane = descriptorOf (kind);
    return lane.get != nullptr ? lane.get (note) : 0;
}

inline void setValue (Kind kind, model::Note note, int value, juce::UndoManager* um)
{
    const auto& lane = descriptorOf (kind);

    if (lane.set == nullptr)
        return;

    value = juce::jlimit (lane.min, lane.max, value);

    if (value != lane.get (note))
        lane.set (note, value, um);
}

// A step as the gutter shows it while a bar is dragged.
inline juce::String describe (Kind kind, int value)
{
    const auto& lane = descriptorOf (kind);
    return lane.describeStep != nullptr ? lane.describeStep (value) : juce::String (value);
}

// A controller value as the gutter shows it. A per-note lane has no curve;
// asked anyway, it answers as the mod wheel.
inline juce::String describe (Kind kind, float value)
{
    const auto& lane = descriptorOf (kind);
    return (lane.describeCurve != nullptr ? lane.describeCurve : detail::describeMidi) (value);
}

} // namespace carve::app::lanes

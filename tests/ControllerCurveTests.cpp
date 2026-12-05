// A pattern's controller curves (the pitch wheel and the mod wheel): what a
// curve says between and around its points, and what a stroke of the pen and
// the eraser do to it.

#include <algorithm>
#include <optional>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "app/NoteLanes.h"
#include "model/SongModel.h"
#include "voice/SungPitch.h"

using namespace carve::model;
using Catch::Matchers::WithinAbs;

namespace
{
using Controller = Pattern::Controller;

struct Fixture
{
    Song song = Song::create ("Curves");
    juce::UndoManager um;
    Generator generator = song.addGenerator ("Lead", Generator::synthType, &um);
    Pattern pattern = generator.createPattern (&um, 4.0);
};
} // namespace

TEST_CASE ("A curve rests until its first point, then follows its points", "[song][controllers]")
{
    Fixture f;

    CHECK (! f.pattern.hasControllerPoints (Controller::pitchBend));
    CHECK (f.pattern.getControllerValue (Controller::pitchBend, 2.0) == 0.0f);

    f.pattern.replaceControllerPoints (Controller::pitchBend, 1.0, 2.0, { { 1.0, -1.0f }, { 2.0, 0.5f } }, &f.um);

    CHECK (f.pattern.getControllerValue (Controller::pitchBend, 0.5) == 0.0f);            // before: at rest
    CHECK (f.pattern.getControllerValue (Controller::pitchBend, 1.0) == -1.0f);
    CHECK_THAT (f.pattern.getControllerValue (Controller::pitchBend, 1.5), WithinAbs (-0.25, 1.0e-6));
    CHECK (f.pattern.getControllerValue (Controller::pitchBend, 3.5) == 0.5f);            // after: held

    // The other wheel is untouched, and the notes do not count the points.
    CHECK (! f.pattern.hasControllerPoints (Controller::modWheel));
    CHECK (f.pattern.getNumNotes() == 0);
}

TEST_CASE ("A stroke replaces what the curve had under it", "[song][controllers]")
{
    Fixture f;
    f.pattern.replaceControllerPoints (Controller::modWheel, 0.0, 4.0,
                                       { { 0.0, 0.1f }, { 1.0, 0.2f }, { 2.0, 0.3f }, { 3.0, 0.4f } }, &f.um);

    f.pattern.replaceControllerPoints (Controller::modWheel, 2.5, 0.5, { { 0.5, 0.9f }, { 2.5, 0.9f } }, &f.um);

    const auto points = f.pattern.getControllerPoints (Controller::modWheel);
    REQUIRE (points.size() == 4);
    CHECK (points[0].beat == 0.0);
    CHECK (points[1].beat == 0.5);
    CHECK (points[2].beat == 2.5);
    CHECK (points[3].beat == 3.0);

    // Values are clamped to the wheel's range, and beats to the pattern.
    f.pattern.replaceControllerPoints (Controller::modWheel, 3.5, 9.0, { { 3.5, 2.0f }, { 9.0, 0.5f } }, &f.um);
    CHECK (f.pattern.getControllerPoints (Controller::modWheel).back().value == 1.0f);
    CHECK (f.pattern.getControllerPoints (Controller::modWheel).back().beat == 3.5);
}

TEST_CASE ("The eraser takes the points it passes over", "[song][controllers]")
{
    Fixture f;
    f.pattern.replaceControllerPoints (Controller::pitchBend, 0.0, 3.0, { { 0.0, 0.5f }, { 1.5, -0.5f }, { 3.0, 0.0f } }, &f.um);

    f.pattern.removeControllerPoints (Controller::pitchBend, 2.0, 1.0, &f.um);
    CHECK (f.pattern.getControllerPoints (Controller::pitchBend).size() == 2);

    f.pattern.removeControllerPoints (Controller::pitchBend, 0.0, 4.0, &f.um);
    CHECK (! f.pattern.hasControllerPoints (Controller::pitchBend));
}

TEST_CASE ("A cloned pattern keeps its curves", "[song][controllers]")
{
    Fixture f;
    f.pattern.replaceControllerPoints (Controller::pitchBend, 1.0, 1.0, { { 1.0, 0.25f } }, &f.um);

    auto clone = f.generator.duplicatePattern (f.pattern, &f.um);
    CHECK (clone.getControllerPoints (Controller::pitchBend).size() == 1);
    CHECK (clone.getControllerValue (Controller::pitchBend, 2.0) == 0.25f);
}

TEST_CASE ("Only the instruments that read a wheel are said to", "[song][controllers]")
{
    Fixture f;
    const auto bend = Controller::pitchBend, mod = Controller::modWheel;

    CHECK (f.generator.readsController (bend));
    CHECK (! f.generator.readsController (mod));

    const auto font = f.song.addGenerator ("F", Generator::soundFontType, &f.um);
    CHECK (font.readsController (bend));
    CHECK (! font.readsController (mod));

    const auto plugin = f.song.addGenerator ("P", "plugin", &f.um);
    CHECK (plugin.readsController (bend));
    CHECK (plugin.readsController (mod));

    const auto wavetable = f.song.addGenerator ("W", Generator::wavetableType, &f.um);
    CHECK (wavetable.readsController (bend));
    CHECK (wavetable.readsController (mod));

    for (const auto* type : { Generator::drumKitType, Generator::vocalModelType, Generator::pianoType })
    {
        const auto other = f.song.addGenerator ("X", type, &f.um);
        CHECK (! other.readsController (bend));
        CHECK (! other.readsController (mod));
    }
}

//==============================================================================
// The lane under the roll reads and writes each per-note value as whole steps.

TEST_CASE ("Every lane step writes a value that reads back as the same step", "[song][controllers][lanes]")
{
    using carve::app::lanes::Kind;
    namespace lanes = carve::app::lanes;

    Fixture f;
    auto note = f.pattern.addNote (0.0, 1.0, 60, 100, &f.um);

    for (auto kind : { Kind::velocity, Kind::tune, Kind::retrigger, Kind::rollStep, Kind::buzzPitch, Kind::slideOut,
                       Kind::singVibrato, Kind::singPortamento, Kind::singConsonant, Kind::singPreutter, Kind::singOverlap })
    {
        for (int step = lanes::minOf (kind); step <= lanes::maxOf (kind); ++step)
        {
            lanes::setValue (kind, note, step, &f.um);
            INFO (lanes::nameOf (kind) << " step " << step);
            CHECK (lanes::valueOf (kind, note) == step);
        }

        // Past either end is the end.
        lanes::setValue (kind, note, lanes::maxOf (kind) + 5, &f.um);
        CHECK (lanes::valueOf (kind, note) == lanes::maxOf (kind));
        lanes::setValue (kind, note, lanes::minOf (kind) - 5, &f.um);
        CHECK (lanes::valueOf (kind, note) == lanes::minOf (kind));
    }

    // Retrigger step 0 is no roll at all, slide out step 0 no slide.
    lanes::setValue (Kind::retrigger, note, 0, &f.um);
    CHECK (note.getRetrigger() == 0);
    lanes::setValue (Kind::slideOut, note, -2, &f.um);
    CHECK (note.getSlideOut() == -Note::slideLengths[1]);
}

TEST_CASE ("A generator's lanes are the values its instrument plays", "[song][controllers][lanes]")
{
    using carve::app::lanes::Kind;
    namespace lanes = carve::app::lanes;

    Fixture f;
    auto has = [] (const std::vector<Kind>& kinds, Kind kind) { return std::find (kinds.begin(), kinds.end(), kind) != kinds.end(); };

    const auto synth = lanes::kindsFor (f.generator);
    CHECK (synth.front() == Kind::velocity);
    CHECK (has (synth, Kind::pitchBend));
    CHECK (! has (synth, Kind::modWheel));
    CHECK (! has (synth, Kind::tune));

    const auto slicer = lanes::kindsFor (f.song.addGenerator ("B", Generator::breakType, &f.um));
    CHECK (has (slicer, Kind::tune));
    CHECK (has (slicer, Kind::retrigger));
    CHECK (has (slicer, Kind::rollStep));
    CHECK (! has (slicer, Kind::pitchBend));

    const auto bass = lanes::kindsFor (f.song.addGenerator ("E", Generator::electricBassType, &f.um));
    CHECK (has (bass, Kind::slideOut));
}

TEST_CASE ("A singer's per-note offsets are lanes, stored only when set, and copied with the note", "[song][controllers][lanes]")
{
    using carve::app::lanes::Kind;
    namespace lanes = carve::app::lanes;

    Fixture f;
    auto has = [] (const std::vector<Kind>& kinds, Kind kind) { return std::find (kinds.begin(), kinds.end(), kind) != kinds.end(); };

    const auto singer = lanes::kindsFor (f.song.addGenerator ("V", Generator::utauType, &f.um));
    CHECK (singer.front() == Kind::velocity);

    for (auto kind : { Kind::singVibrato, Kind::singPortamento, Kind::singConsonant, Kind::singPreutter, Kind::singOverlap })
    {
        CHECK (has (singer, kind));
        CHECK (lanes::isPerNote (kind));
        CHECK (lanes::isBipolar (kind));    // 0 is "as the voice says", in the middle
        CHECK (! has (lanes::kindsFor (f.generator), kind));
    }

    auto note = f.pattern.addNote (0.0, 1.0, 60, 100, &f.um);
    note.setSingParam (Note::SingParam::consonant, 40, &f.um);
    note.setSingParam (Note::SingParam::preutter, -20, &f.um);
    CHECK (note.state.hasProperty (ids::singCons));

    auto copy = f.pattern.addNote (2.0, 1.0, 62, 100, &f.um);
    copy.copyExtrasFrom (note.state, &f.um);
    CHECK (copy.getSingParam (Note::SingParam::consonant) == 40);
    CHECK (copy.getSingParam (Note::SingParam::preutter) == -20);
    CHECK (copy.getSingParam (Note::SingParam::vibrato) == 0);

    note.setSingParam (Note::SingParam::consonant, 0, &f.um);
    CHECK (! note.state.hasProperty (ids::singCons));
}

TEST_CASE ("Each lane's name, range and shape", "[song][controllers][lanes]")
{
    using carve::app::lanes::Kind;
    namespace lanes = carve::app::lanes;
    using SingParam = Note::SingParam;

    struct Expected
    {
        Kind kind;
        const char* name;
        const char* shortName;
        int min, max;
        bool bipolar, perNote;
        std::optional<SingParam> singParam;
    };

    const Expected expected[] = {
        { Kind::velocity,       "Velocity",         "Vel",   1, 127,  false, true,  std::nullopt },
        { Kind::tune,           "Tune",             "Tune",  -12, 12, true,  true,  std::nullopt },
        { Kind::retrigger,      "Retrigger",        "Roll",  0, 7,    false, true,  std::nullopt },
        { Kind::buzzPitch,      "Buzz Pitch",       "Buzz",  24, 96,  false, true,  std::nullopt },
        { Kind::slideOut,       "Slide Out",        "Slide", -5, 5,   true,  true,  std::nullopt },
        { Kind::pitchBend,      "Pitch Bend",       "Bend",  0, 1,    true,  false, std::nullopt },
        { Kind::modWheel,       "Mod Wheel",        "Mod",   0, 1,    false, false, std::nullopt },
        { Kind::singVibrato,    "Vibrato",          "Vib",   -100, 100, true, true, SingParam::vibrato },
        { Kind::singPortamento, "Portamento",       "Port",  -200, 200, true, true, SingParam::portamento },
        { Kind::singConsonant,  "Consonant Length", "Cons",  -100, 100, true, true, SingParam::consonant },
        { Kind::singPreutter,   "Preutterance",     "Pre",   -150, 150, true, true, SingParam::preutter },
        { Kind::singOverlap,    "Overlap",          "Ovl",   -150, 150, true, true, SingParam::overlap },
        { Kind::singDynamics,   "Dynamics",         "Dyn",   0, 1,    true,  false, std::nullopt },
        { Kind::rollStep,       "Roll Step",        "Step",  -12, 12, true,  true,  std::nullopt },
    };

    for (const auto& e : expected)
    {
        INFO (e.name);
        CHECK (juce::String (lanes::nameOf (e.kind)) == e.name);
        CHECK (juce::String (lanes::shortNameOf (e.kind)) == e.shortName);
        CHECK (lanes::minOf (e.kind) == e.min);
        CHECK (lanes::maxOf (e.kind) == e.max);
        CHECK (lanes::isBipolar (e.kind) == e.bipolar);
        CHECK (lanes::isPerNote (e.kind) == e.perNote);
        CHECK (lanes::singParamOf (e.kind) == e.singParam);

        if (e.singParam)
        {
            CHECK (Note::minSingParam (*e.singParam) == e.min);
            CHECK (Note::maxSingParam (*e.singParam) == e.max);
        }
    }

    CHECK (lanes::controllerOf (Kind::pitchBend) == Controller::pitchBend);
    CHECK (lanes::controllerOf (Kind::modWheel) == Controller::modWheel);
    CHECK (lanes::controllerOf (Kind::singDynamics) == Controller::singDynamics);
    CHECK (lanes::controllerOf (Kind::velocity) == Controller::modWheel);   // a per-note lane has no curve

    // The menu's order, which is not the enum's.
    Fixture f;
    CHECK (lanes::kindsFor (f.generator) == std::vector<Kind> { Kind::velocity, Kind::pitchBend });
    CHECK (lanes::kindsFor (f.song.addGenerator ("B", Generator::breakType, &f.um))
           == std::vector<Kind> { Kind::velocity, Kind::tune, Kind::retrigger, Kind::rollStep, Kind::buzzPitch });
    CHECK (lanes::kindsFor (f.song.addGenerator ("E", Generator::electricBassType, &f.um))
           == std::vector<Kind> { Kind::velocity, Kind::slideOut });
    CHECK (lanes::kindsFor (f.song.addGenerator ("V", Generator::utauType, &f.um))
           == std::vector<Kind> { Kind::velocity, Kind::singVibrato, Kind::singPortamento, Kind::singConsonant,
                                  Kind::singPreutter, Kind::singOverlap, Kind::singDynamics });
}

TEST_CASE ("Every lane kind has one row in the lane table", "[song][controllers][lanes]")
{
    namespace lanes = carve::app::lanes;

    for (int k = 0; k < lanes::numKinds; ++k)
    {
        INFO ("kind " << k);
        const auto rows = std::count_if (lanes::laneTable().begin(), lanes::laneTable().end(),
                                         [k] (const auto& row) { return (int) row.kind == k; });
        CHECK (rows == 1);
    }

    for (const auto& row : lanes::laneTable())
    {
        INFO (row.name);
        CHECK (row.shownFor != nullptr);
        CHECK (row.controller.has_value() == (row.get == nullptr));     // a curve, or a value per note
        CHECK ((row.get == nullptr) == (row.set == nullptr));
        CHECK (row.min < row.max);
    }
}

TEST_CASE ("What the lane's gutter says of a step", "[song][controllers][lanes]")
{
    using carve::app::lanes::Kind;
    namespace lanes = carve::app::lanes;

    CHECK (lanes::describe (Kind::velocity, 100) == "100");
    CHECK (lanes::describe (Kind::tune, 3) == "+3");
    CHECK (lanes::describe (Kind::tune, -3) == "-3");
    CHECK (lanes::describe (Kind::tune, 0) == "0");
    CHECK (lanes::describe (Kind::rollStep, 0) == "none");
    CHECK (lanes::describe (Kind::rollStep, 2) == "+2/hit");
    CHECK (lanes::describe (Kind::rollStep, -2) == "-2/hit");
    CHECK (lanes::describe (Kind::retrigger, 0) == "off");
    CHECK (lanes::describe (Kind::retrigger, 1) == "1/8");
    CHECK (lanes::describe (Kind::retrigger, 7) == "1/64");
    CHECK (lanes::describe (Kind::buzzPitch, 48) == "C2");
    CHECK (lanes::describe (Kind::slideOut, 0) == "none");
    CHECK (lanes::describe (Kind::slideOut, 2) == "up 1/16");
    CHECK (lanes::describe (Kind::slideOut, -5) == "down 1/2");
    CHECK (lanes::describe (Kind::singConsonant, 0) == "as recorded");
    CHECK (lanes::describe (Kind::singConsonant, 100) == "2.00x");
    CHECK (lanes::describe (Kind::singVibrato, 0) == "voice");
    CHECK (lanes::describe (Kind::singVibrato, 20) == "+20");
    CHECK (lanes::describe (Kind::singPortamento, 0) == "as set");
    CHECK (lanes::describe (Kind::singPreutter, -30) == "-30 ms");
    CHECK (lanes::describe (Kind::singOverlap, 30) == "+30 ms");

    CHECK (lanes::describe (Kind::pitchBend, 0.5f) == "+1.00 st");
    CHECK (lanes::describe (Kind::pitchBend, -0.25f) == "-0.50 st");
    CHECK (lanes::describe (Kind::modWheel, 0.5f) == "64");
    CHECK (lanes::describe (Kind::singDynamics, 0.0f) == "0 dB");
    CHECK (lanes::describe (Kind::singDynamics, 3.0f) == "+3.0 dB");
}

//==============================================================================
// A UTAU singer's drawn pitch: semitones away from the line it sings by
// itself, 0 wherever nothing has been drawn.

TEST_CASE ("A drawn pitch keeps what is either side of a stroke", "[song][controllers]")
{
    Fixture f;
    const auto pitch = Controller::singPitch;

    // Two strokes with a gap between them: the gap stays at rest, rather
    // than being joined across by a straight line.
    f.pattern.replaceControllerSpan (pitch, 0.5, 1.0, { { 0.5, 2.0f }, { 1.0, 2.0f } }, &f.um);
    f.pattern.replaceControllerSpan (pitch, 2.5, 3.0, { { 2.5, -3.0f }, { 3.0, -3.0f } }, &f.um);

    CHECK (f.pattern.getControllerValue (pitch, 0.25) == 0.0f);
    CHECK (f.pattern.getControllerValue (pitch, 0.75) == 2.0f);
    CHECK_THAT (f.pattern.getControllerValue (pitch, 1.75), WithinAbs (0.0, 1.0e-6));
    CHECK (f.pattern.getControllerValue (pitch, 2.75) == -3.0f);
    CHECK_THAT (f.pattern.getControllerValue (pitch, 3.5), WithinAbs (0.0, 1.0e-6));

    // A stroke over the middle of one keeps its ends.
    f.pattern.replaceControllerSpan (pitch, 0.7, 0.8, { { 0.7, 5.0f }, { 0.8, 5.0f } }, &f.um);
    CHECK_THAT (f.pattern.getControllerValue (pitch, 0.6), WithinAbs (2.0, 1.0e-6));
    CHECK (f.pattern.getControllerValue (pitch, 0.75) == 5.0f);
    CHECK_THAT (f.pattern.getControllerValue (pitch, 0.9), WithinAbs (2.0, 1.0e-6));

    // An octave either way at most; and it is not a wheel the other curves see.
    f.pattern.replaceControllerSpan (pitch, 3.5, 3.6, { { 3.5, 40.0f } }, &f.um);
    CHECK (f.pattern.getControllerValue (pitch, 3.5) == Pattern::maxSungPitchOffset);
    CHECK (! f.pattern.hasControllerPoints (Controller::pitchBend));

    // Drawn back to nothing, the curve goes altogether.
    f.pattern.replaceControllerSpan (pitch, 0.0, 4.0, { { 0.0, 0.0f }, { 4.0, 0.0f } }, &f.um);
    f.pattern.removeControllerIfResting (pitch, &f.um);
    CHECK (! f.pattern.hasControllerPoints (pitch));
}

TEST_CASE ("valueOn reads a curve the way getControllerValue does", "[song][controllers]")
{
    Fixture f;
    f.pattern.replaceControllerPoints (Controller::pitchBend, 0.0, 4.0,
                                       { { 0.5, -1.0f }, { 1.0, 0.25f }, { 1.0, 0.5f }, { 3.0, -0.5f } }, &f.um);
    const auto points = f.pattern.getControllerPoints (Controller::pitchBend);

    for (double beat = 0.0; beat <= 4.0; beat += 1.0 / 16.0)
    {
        INFO ("beat " << beat);
        CHECK (Pattern::valueOn (points, beat) == f.pattern.getControllerValue (Controller::pitchBend, beat));
    }

    CHECK (Pattern::valueOn ({}, 1.0) == 0.0f);
}

TEST_CASE ("The sung line glides across a note's start and vibrates once it is held", "[song][controllers]")
{
    namespace sung = carve::voice::sung;
    sung::Shape shape;
    shape.midi = 64.0;
    shape.fromMidi = 60.0;
    shape.glideMs = 50.0;
    shape.vibrato = 100.0;

    CHECK (sung::glidedPitchAt (shape, -50.0) == 60.0);
    CHECK_THAT (sung::glidedPitchAt (shape, 0.0), WithinAbs (62.0, 1.0e-9));   // halfway on the beat
    CHECK (sung::glidedPitchAt (shape, 50.0) == 64.0);

    CHECK (sung::vibratoAt (shape, sung::vibratoDelayMs) == 0.0);              // not before it settles
    double widest = 0.0;

    for (double ms = 0.0; ms < 2000.0; ms += 1.0)
        widest = std::max (widest, std::abs (sung::vibratoAt (shape, ms)));

    CHECK_THAT (widest, WithinAbs (0.5, 0.01));                                // half a semitone at 100

    shape.fromMidi.reset();
    CHECK (sung::glidedPitchAt (shape, -50.0) == 64.0);                        // nothing to glide from
}

TEST_CASE ("Snap pulls the sung line onto the semitones: a glide becomes steps", "[song][voice]")
{
    namespace sung = carve::voice::sung;

    CHECK (sung::snapped (60.3, 0.0) == 60.3);                                   // off: as it was
    CHECK (sung::snapped (60.3, 100.0) == 60.0);
    CHECK (sung::snapped (60.7, 100.0) == 61.0);
    CHECK_THAT (sung::snapped (60.4, 50.0), WithinAbs (60.2, 1.0e-9));           // half way there

    // A glide from C to E at 100: only whole semitones, every one of them.
    sung::Shape shape;
    shape.midi = 64.0;
    shape.fromMidi = 60.0;
    shape.glideMs = 100.0;
    shape.snap = 100.0;
    std::vector<double> heard;

    for (double ms = -100.0; ms <= 100.0; ms += 1.0)
        if (const auto midi = sung::snapped (sung::pitchAt (shape, ms), shape.snap); heard.empty() || heard.back() != midi)
            heard.push_back (midi);

    CHECK (heard == std::vector<double> { 60.0, 61.0, 62.0, 63.0, 64.0 });

    // Kept on the generator, from the Inst tab's knob; stored only when set.
    juce::ValueTree tree (ids::GENERATOR);
    Generator generator (tree);
    CHECK (generator.getVoiceStyle().snap == 0.0);
    generator.setVoiceStyleValue (ids::voiceSnap, 150.0, nullptr);
    CHECK (generator.getVoiceStyle().snap == 100.0);
    generator.setVoiceStyleValue (ids::voiceSnap, 0.0, nullptr);
    CHECK (! tree.hasProperty (ids::voiceSnap));
}

TEST_CASE ("the sung line's ornaments: overshoot and preparation, scoop", "[sing]")
{
    namespace sung = carve::voice::sung;

    sung::Shape plain;
    plain.midi = 64.0;
    plain.fromMidi = plain.beforeMidi = 60.0;
    plain.glideMs = 40.0;
    plain.lengthMs = 1000.0;

    // All off: the eased glide alone, as it was.
    for (double ms = -300.0; ms <= 1200.0; ms += 5.0)
    {
        const auto a = juce::jlimit (0.0, 1.0, (ms + 40.0) / 80.0);
        CHECK_THAT (sung::glidedPitchAt (plain, ms), WithinAbs (60.0 + 4.0 * (0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * a)), 1.0e-9));
    }

    // A leap up lands above the note by 14% of it, peaks after the glide
    // arrives, and is settled about a hundred ms later.
    auto leap = plain;
    leap.overshoot = 100.0;
    double highest = 0.0, highestAt = 0.0;

    for (double ms = 0.0; ms <= 400.0; ms += 1.0)
        if (const auto midi = sung::glidedPitchAt (leap, ms); midi > highest)
        {
            highest = midi;
            highestAt = ms;
        }

    CHECK_THAT (highest, WithinAbs (64.56, 0.01));
    CHECK (highestAt > 40.0);
    CHECK (highestAt < 90.0);
    CHECK_THAT (sung::glidedPitchAt (leap, 130.0), WithinAbs (64.0, 1.0e-9));

    // ... and first dips away from it, 5% of the leap, before its glide.
    double lowest = 60.0;

    for (double ms = -200.0; ms <= -40.0; ms += 1.0)
        lowest = std::min (lowest, sung::glidedPitchAt (leap, ms));

    CHECK_THAT (lowest, WithinAbs (59.8, 0.02));
    CHECK (sung::leadMsOf (leap) == 40.0 + sung::preparationMs);
    CHECK_THAT (sung::glidedPitchAt (leap, -sung::leadMsOf (leap)), WithinAbs (60.0, 1.0e-9));

    // A leap down: a smaller overshoot below, a slightly shorter glide, no dip.
    auto fall = leap;
    fall.midi = 60.0;
    fall.fromMidi = fall.beforeMidi = 64.0;
    double deepest = 64.0;

    for (double ms = 0.0; ms <= 300.0; ms += 1.0)
        deepest = std::min (deepest, sung::glidedPitchAt (fall, ms));

    CHECK (60.0 - deepest < (highest - 64.0) * 0.5);
    CHECK (60.0 - deepest > 0.0);
    CHECK (sung::glideMsOf (fall) == 36.0);
    CHECK (sung::preparationAt (fall, -100.0) == 0.0);
    CHECK (sung::leadMsOf (fall) == 36.0);

    // A scoop: only into a long note higher than the one before and not
    // lower than the one after.
    sung::Shape high;
    high.midi = 67.0;
    high.beforeMidi = 64.0;
    high.lengthMs = 800.0;
    high.scoop = 100.0;
    CHECK_THAT (sung::glidedPitchAt (high, -30.0), WithinAbs (65.8, 1.0e-9));   // 1.2 under, a little ahead
    CHECK (sung::glidedPitchAt (high, 0.0) > 66.3);                             // up fast
    CHECK (sung::glidedPitchAt (high, 40.0) < 67.0);
    CHECK_THAT (sung::glidedPitchAt (high, 60.0), WithinAbs (67.0, 1.0e-9));

    auto lower = high;
    lower.beforeMidi = 69.0;
    CHECK (sung::scoopAt (lower, 0.0) == 0.0);
    auto beforeHigher = high;
    beforeHigher.afterMidi = 69.0;
    CHECK (sung::scoopAt (beforeHigher, 0.0) == 0.0);
    auto brief = high;
    brief.lengthMs = 200.0;
    CHECK (sung::scoopAt (brief, 0.0) == 0.0);

    // Followed on from below, a scooped note lags beneath its glide, and
    // overshoots that much less.
    auto scooped = leap;
    scooped.scoop = 100.0;
    CHECK (sung::glidedPitchAt (scooped, 40.0) < sung::glidedPitchAt (leap, 40.0));
    CHECK (sung::overshootAt (scooped, 65.0) == 0.0);

    // The vibrato is evened into a step up: on its rise as the next takes over.
    sung::Shape held;
    held.midi = 64.0;
    held.vibrato = 100.0;
    held.lengthMs = 1000.0;
    held.afterMidi = 67.0;
    held.handoverMs = 800.0;
    const auto at = sung::vibratoAt (held, 790.0), after = sung::vibratoAt (held, 791.0);
    CHECK (std::abs (at) < 0.03);
    CHECK (after > at);

    // ... and fades out as the next note's line takes over, up or down.
    CHECK (sung::vibratoAt (held, 800.0) == 0.0);
    held.afterMidi = 60.0;
    CHECK (sung::vibratoAt (held, 800.0) == 0.0);
    CHECK (sung::vibratoAt (held, 700.0) != 0.0);

    juce::ValueTree tree (ids::GENERATOR);
    Generator generator (tree);
    generator.setVoiceStyleValue (ids::voiceOvershoot, 150.0, nullptr);
    generator.setVoiceStyleValue (ids::voiceScoop, 40.0, nullptr);
    CHECK (generator.getVoiceStyle().overshoot == 100.0);
    CHECK (generator.getVoiceStyle().scoop == 40.0);
    generator.setVoiceStyleValue (ids::voiceOvershoot, 0.0, nullptr);
    CHECK (! tree.hasProperty (ids::voiceOvershoot));
}

namespace lanes = carve::app::lanes;

TEST_CASE ("A singer's dynamics: a lane of its own, in dB, and CC 11 steps that come back exactly", "[song][controllers]")
{
    Fixture f;
    const auto singer = lanes::kindsFor (f.song.addGenerator ("V", Generator::utauType, &f.um));
    CHECK (std::find (singer.begin(), singer.end(), lanes::Kind::singDynamics) != singer.end());
    CHECK (! lanes::isPerNote (lanes::Kind::singDynamics));
    CHECK (lanes::controllerOf (lanes::Kind::singDynamics) == Controller::singDynamics);

    const auto synth = lanes::kindsFor (f.generator);
    CHECK (std::find (synth.begin(), synth.end(), lanes::Kind::singDynamics) == synth.end());

    CHECK (Pattern::clampValue (Controller::singDynamics, -40.0f) == Pattern::minDynamicsDb);
    CHECK (Pattern::clampValue (Controller::singDynamics, 40.0f) == Pattern::maxDynamicsDb);

    CHECK (Pattern::dynamicsToStep (0.0f) == Pattern::dynamicsRestStep);
    CHECK (Pattern::dynamicsFromStep (Pattern::dynamicsRestStep) == 0.0f);
    CHECK (Pattern::dynamicsToStep (Pattern::minDynamicsDb) == 0);
    CHECK (Pattern::dynamicsToStep (Pattern::maxDynamicsDb) == 127);

    for (int step = 0; step <= 127; ++step)
        CHECK (Pattern::dynamicsToStep (Pattern::dynamicsFromStep (step)) == step);

    for (float db = Pattern::minDynamicsDb; db <= Pattern::maxDynamicsDb; db += 0.1f)
        CHECK_THAT (Pattern::dynamicsFromStep (Pattern::dynamicsToStep (db)), WithinAbs (db, 0.2));

    // Kept apart from the other curves.
    f.pattern.replaceControllerPoints (Controller::singDynamics, 0.0, 2.0, { { 1.0, -6.0f } }, &f.um);
    CHECK (f.pattern.getControllerPoints (Controller::singDynamics).size() == 1);
    CHECK (! f.pattern.hasControllerPoints (Controller::singPitch));
    CHECK (! f.pattern.hasControllerPoints (Controller::modWheel));
    CHECK (lanes::describe (lanes::Kind::singDynamics, -6.0f) == "-6.0 dB");
}

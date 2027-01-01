#pragma once

#include <cmath>
#include <functional>
#include <optional>
#include <vector>

// The headless half of the plugin module: juce::PluginDescription is all the
// model needs. juce_audio_processors itself pulls in juce_gui_extra and
// juce_gui_basics, which every model-layer test then parsed and carve-tests
// compiled (docs/build-time-profile.md).
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

#include "GeneratorTypes.h"
#include "ModelIds.h"
#include "voice/LyricText.h"
#include "voice/SungDynamics.h"
#include "voice/VoiceStyle.h"

// Typed wrappers around the ValueTree song document.
// Wrappers are cheap value types referencing shared tree state; all edits go
// through the tree so undo, listeners and serialisation come for free.

namespace carve::model
{

// How close two tempo or time signature changes have to be to count as sharing
// a beat. The positions the playlist writes are computed -- a rounded beat, a
// bar line walked to from the start of the song -- so exact equality would let
// a second change land a rounding error away from the first.
inline constexpr double sameBeatTolerance = 1.0e-9;

inline bool isSameBeat (double a, double b)  { return std::abs (a - b) < sameBeatTolerance; }

class Note
{
public:
    explicit Note (juce::ValueTree v) : state (std::move (v)) {}

    // What a note may be, clamped here rather than only at each gesture that
    // writes one. A pitch outside 0..127 is not a MIDI note; velocity 0 is a
    // note off rather than a very quiet note, which is why the floor is 1; and
    // a note before the start of its pattern, or with no length, is never
    // heard. The piano roll already held all four lines -- see
    // PianoRollComponent::setNoteVelocity for the velocity one -- but MIDI
    // import, a pasted clipboard and a hand-written .carve all reach a note
    // without going past it.
    // Named for MIDI rather than for a keyboard. PianoRollComponent draws a
    // row for each of these.
    static constexpr int lowestMidiNote = 0;
    static constexpr int highestMidiNote = 127;
    static constexpr int quietestVelocity = 1;
    static constexpr int loudestVelocity = 127;

    // The absolute floor, below which a note is a click rather than a note.
    // Every gesture that makes one sits above it -- the piano roll draws no
    // shorter than a 1/32 (freeMinLengthBeats) and a MIDI import no shorter
    // than midiio::minNoteLengthBeats -- so this is what catches a note that
    // came from neither.
    static constexpr double minLengthBeats = 1.0 / 128.0;

    static double clampStart (double beats)   { return juce::jmax (0.0, beats); }
    static double clampLength (double beats)  { return juce::jmax (minLengthBeats, beats); }
    static int clampPitch (int midiNote)      { return juce::jlimit (lowestMidiNote, highestMidiNote, midiNote); }
    static int clampVelocity (int vel)        { return juce::jlimit (quietestVelocity, loudestVelocity, vel); }

    double getStart() const     { return state[ids::start]; }
    double getLength() const    { return state[ids::length]; }
    int getPitch() const        { return state[ids::pitch]; }
    int getVelocity() const     { return state[ids::velocity]; }

    void setStart (double beats, juce::UndoManager* um)   { state.setProperty (ids::start, clampStart (beats), um); }
    void setLength (double beats, juce::UndoManager* um)  { state.setProperty (ids::length, clampLength (beats), um); }
    void setPitch (int midiNote, juce::UndoManager* um)   { state.setProperty (ids::pitch, clampPitch (midiNote), um); }
    void setVelocity (int vel, juce::UndoManager* um)     { state.setProperty (ids::velocity, clampVelocity (vel), um); }

    // What a singing generator sings on this note. Empty means "not set",
    // which sings getDefaultLyric(); only a singing generator reads it, and every
    // other generator carries it along untouched, so a pattern copied from a
    // vocal part to a synth and back keeps its words. Stored only when set,
    // so a song without singing writes no lyric anywhere.
    static juce::String getDefaultLyric()  { return voice::lyrics::getDefaultLyric(); }   // あ

    juce::String getLyric() const  { return state[ids::lyric].toString(); }

    void setLyric (const juce::String& lyric, juce::UndoManager* um)
    {
        if (const auto trimmed = lyric.trim(); trimmed.isEmpty())
            state.removeProperty (ids::lyric, um);
        else
            state.setProperty (ids::lyric, trimmed, um);
    }

    // How a break slicer plays the note's slice: forwards as recorded, or one
    // of the turntable and tape tricks. Like a lyric, every other generator
    // carries it along untouched, and it is stored only when it is not the
    // plain forward play.
    // The numbers are what the sync sends the slicer (BreakPlugin::Mode).
    // 3 was a scratch, since removed; a song that still says "scratch"
    // plays the note forward.
    enum class PlayMode { forward = 0, reverse = 1, tapeStop = 2, fadeIn = 4, fadeOut = 5, buzz = 6 };

    PlayMode getPlayMode() const;
    void setPlayMode (PlayMode, juce::UndoManager*);

    static juce::String getPlayModeName (PlayMode);

    // Retrigger: the slice restarted every 1/n of a beat for as long as the
    // note lasts -- a roll. 0 is off; otherwise n is one of
    // retriggerDivisions (2 = eighths, 3 = eighth triplets, 4 = sixteenths
    // ... 16 = sixty-fourths). A break slicer reads it; others carry it.
    static constexpr int retriggerDivisions[] = { 2, 3, 4, 6, 8, 12, 16 };

    int getRetrigger() const;
    void setRetrigger (int divisionsPerBeat, juce::UndoManager*);

    // Buzz: the head of the slice restarted so fast that the restarts are a
    // pitch -- a snare played as a note. getBuzzPitch is that note (MIDI,
    // C0..C6), the same whatever the tempo; with the ramp on, the restarts
    // start at a sixteenth-note roll and speed up into the pitch over the
    // note, the breakcore roll that turns into a tone.
    static constexpr int lowestBuzzPitch = 24, highestBuzzPitch = 96, defaultBuzzPitch = 48;

    int getBuzzPitch() const;
    void setBuzzPitch (int midiNote, juce::UndoManager*);
    bool isBuzzRamped() const  { return state.getProperty (ids::buzzRamp, false); }
    void setBuzzRamped (bool, juce::UndoManager*);

    // Tune: the slice played higher or lower by this many semitones, faster
    // or slower as a sampler would -- this note only. -12..12, 0 as recorded.
    static constexpr int maxTune = 12;

    int getTune() const;
    void setTune (int semitones, juce::UndoManager*);

    // A roll's dynamics: every restart as loud as the note, or rising to the
    // note's velocity from near silence (crescendo), or falling from it
    // (decrescendo). Nothing without a roll.
    enum class RollDynamics { flat, crescendo, decrescendo };

    RollDynamics getRollDynamics() const;
    void setRollDynamics (RollDynamics, juce::UndoManager*);

    // A roll's climb: every restart tuned this many semitones further than
    // the one before, so a roll rises (or falls) as it goes -- the snare
    // roll that winds up into a squeal. -12..12, 0 every restart at the
    // note's own tune. Nothing without a roll.
    static constexpr int maxRollStep = 12;

    int getRollStep() const;
    void setRollStep (int semitones, juce::UndoManager*);

    // How far a roll's climb can take a restart from as recorded, either
    // way: three octaves, eight times the speed. Past it the restarts hold
    // there rather than climbing out of anything a slice can still sound as.
    static constexpr int maxRolledTune = 36;

    // The tune restart `index` of a roll plays at: the note's tune, plus
    // the climb so far, held at maxRolledTune.
    static int rollTune (int tune, int step, int index);

    // How the electric bass gets to this note: plucked afresh, hammered on
    // (pulled off, going down) from the note before, or slid to from it. A
    // marked note moves from the one before even when the two do not
    // overlap; unmarked, the bass does what its own Left Hand setting says
    // for overlapping notes. Others carry it along. The numbers are what the
    // sync sends the bass (ElectricBassPlugin).
    enum class Technique { automatic = 0, pluck = 1, hammer = 2, slide = 3 };

    Technique getTechnique() const;
    void setTechnique (Technique, juce::UndoManager*);
    static juce::String getTechniqueName (Technique);

    // A slide lands on the note's own beat, having left the note before this
    // many beats earlier -- the way a bassist plays one, the move made at the
    // end of the old note so the new one is in time. In beats, so it keeps
    // time with the song: one of slideLengths, a sixteenth unless set.
    static constexpr double slideLengths[] = { 0.125, 0.25, 0.5, 1.0, 2.0 };   // 1/32 .. 1/2 notes
    static constexpr double defaultSlideLength = 0.25;

    double getSlideLength() const;
    void setSlideLength (double beats, juce::UndoManager*);

    // A slide out: the note slid off its end into nothing, falling (or
    // rising) and fading over its last this-many beats. Signed: negative
    // slides down, positive up, 0 is none. Its size is one of slideLengths.
    double getSlideOut() const;
    void setSlideOut (double signedBeats, juce::UndoManager*);

    // How a UTAU singer sings this note, as offsets from the voice's own
    // settings (Generator::VoiceStyle) and the voicebank's oto.ini: 0 is as
    // they say, and is not stored. Others carry them along.
    //
    //   vibrato      added to the voice's Vibrato depth (0..100 after it)
    //   portamento   ms added to the voice's Portamento, the glide in
    //   consonant    the consonant's length: +100 twice as long, -100 half
    //                (UTAU's consonant velocity, the other way up)
    //   preutter     ms added to the preutterance: the consonant starts
    //                that much earlier before the beat
    //   overlap      ms added to the overlap: the cross-fade with the note
    //                before is that much longer
    //
    // Each one's property and range are a row of singParams in NoteModel.cpp.
    enum class SingParam { vibrato, portamento, consonant, preutter, overlap };
    static constexpr int numSingParams = 5;

    static int minSingParam (SingParam);
    static int maxSingParam (SingParam);
    int getSingParam (SingParam) const;
    void setSingParam (SingParam, int value, juce::UndoManager*);

    // The voice colour a UTAU singer sings this note in, by its name in the
    // voicebank (voice::Voicebank::getColours): an empty one is the bank's own
    // voice, and nothing the generator's (Generator::getVoiceColour).
    std::optional<juce::String> getSingColour() const;
    void setSingColour (const std::optional<juce::String>&, juce::UndoManager*);

    // How loud restart `index` of `count` of this note's roll is.
    static int rollVelocity (int velocity, RollDynamics, int index, int count);

    // The lyric, the play mode, the retrigger, the buzz, the tune, the
    // roll's dynamics and climb, the bass technique, the singing offsets and the voice colour -- everything about a note
    // beyond where it is and how loud -- taken from another one. What every
    // copy of a note goes through, so a duplicated roll stays a roll.
    void copyExtrasFrom (const juce::ValueTree& source, juce::UndoManager*);

    juce::ValueTree state;
};

// A pattern is made when the user asks for one and carries a name from that
// moment on, so nothing has to be typed before drawing: patternStem below is
// what the automatic name is built from.
//
// The stem a generator's own new patterns are numbered from: the first two
// characters of its name ("Bass" -> "Ba", "Drum Kit 1" -> "Dr"), so a name
// stays as short to read as the old A1..D9 slot keys were while still saying
// which instrument it belongs to. Falls back to "Pt" for a nameless generator.
juce::String patternStemForGenerator (const juce::String& generatorName);

// The stem a copy is numbered from: the source's name with any trailing number
// taken off, so cloning "Ba1" offers "Ba2" rather than "Ba1 copy". A name that
// ends in no number keeps all of it and gains a space, so "Melody" clones to
// "Melody 2". Both stems already carry their separator -- a name is the stem
// with a number stuck straight on the end.
juce::String patternStemForCopy (const juce::String& patternName);

class Pattern
{
public:
    explicit Pattern (juce::ValueTree v) : state (std::move (v)) {}

    // What a new pattern gets when the caller has no song to ask: one bar of
    // 4/4.
    static constexpr double defaultLengthBeats = 4.0;

    // A sixteenth of a beat at the shortest. A zero or negative pattern has no
    // bars to draw, and PlaylistClip::getLength falls back to it, so it would
    // take every placement that inherits its length down with it.
    static constexpr double minLengthBeats = 1.0 / 16.0;

    static double clampLengthBeats (double beats)  { return juce::jmax (minLengthBeats, beats); }

    juce::String getId() const      { return state[ids::id]; }
    juce::String getName() const    { return state[ids::name]; }
    double getLengthBeats() const   { return state[ids::lengthBeats]; }

    void setName (const juce::String& n, juce::UndoManager* um)  { state.setProperty (ids::name, n, um); }

    void setLengthBeats (double beats, juce::UndoManager* um)
    {
        state.setProperty (ids::lengthBeats, clampLengthBeats (beats), um);
    }

    bool isEmpty() const  { return getNumNotes() == 0; }

    // Notes, and only notes: a PATTERN may hold other kinds of child, so
    // these three agree with each other rather than with getNumChildren().
    int getNumNotes() const;
    Note getNote (int index) const;
    std::vector<Note> getNotes() const;

    Note addNote (double startBeats, double lengthBeats, int pitch, int velocity, juce::UndoManager* um);
    void removeNote (const Note& note, juce::UndoManager* um);

    // Drops every note, keeping the pattern's id, name and length -- so
    // everything already pointing at it (a playlist clip, the piano roll) still
    // is. What a MIDI import needs before it writes the file's notes in.
    void clearNotes (juce::UndoManager* um);

    // Replaces this pattern's notes with copies of another's. The source may
    // belong to any generator: a note names a pitch and nothing about the
    // instrument that sounds it, so a pattern crosses generators unchanged.
    void copyNotesFrom (const Pattern& source, juce::UndoManager* um);

    //==============================================================================
    // Controller curves: the pitch wheel and the mod wheel, drawn over the
    // pattern. Each is a list of points in beat order; before the first the
    // wheel is at rest (restingValue), between two it moves in a straight
    // line, and after the last it stays. An instrument that does not read
    // the wheel ignores its curve.
    //
    // singPitch is not a wheel: it is how far a singer's pitch is drawn away
    // from the line it would sing by itself (a UTAU singer's: the notes, glided
    // into and vibrated; the modelled one's: singing::lineSegments), in semitones -- the pitch drawn over the notes in the piano
    // roll. Only the singer reads it; it is never sent as MIDI.
    //
    // singDynamics is a UTAU singer's dynamics: how much louder or quieter it
    // sings than its notes' velocities say, in dB, apart from the track's
    // volume. It goes out as MIDI CC 11 (Expression), the controller made for
    // exactly that, and is applied as the singer plays -- nothing is
    // synthesised again for it.
    enum class Controller { pitchBend, modWheel, singPitch, singDynamics };

    struct ControllerPoint
    {
        double beat;
        float value;   // pitch bend -1..1, mod wheel 0..1, sung pitch -12..12 semitones, dynamics -24..12 dB
    };

    static constexpr float maxSungPitchOffset = 12.0f;

    static float restingValue (Controller)              { return 0.0f; }
    static constexpr float minDynamicsDb = voice::sungDynamics::minDb, maxDynamicsDb = voice::sungDynamics::maxDb;

    static float minValue (Controller c)
    {
        switch (c)
        {
            case Controller::pitchBend:     return -1.0f;
            case Controller::modWheel:      return 0.0f;
            case Controller::singPitch:     return -maxSungPitchOffset;
            case Controller::singDynamics:  return minDynamicsDb;
        }

        return 0.0f;
    }
    static float maxValue (Controller c)
    {
        switch (c)
        {
            case Controller::pitchBend:
            case Controller::modWheel:      return 1.0f;
            case Controller::singPitch:     return maxSungPitchOffset;
            case Controller::singDynamics:  return maxDynamicsDb;
        }

        return 1.0f;
    }

    // The dynamics as CC 11 and back (voice/SungDynamics.h, which the singer
    // reads them back with).
    static constexpr int dynamicsRestStep = voice::sungDynamics::restStep;
    static int dynamicsToStep (float db)     { return voice::sungDynamics::toStep (db); }
    static float dynamicsFromStep (int step) { return voice::sungDynamics::fromStep (step); }
    static float clampValue (Controller c, float value) { return juce::jlimit (minValue (c), maxValue (c), value); }

    // A curve's value at a beat, from its points (in beat order, as
    // getControllerPoints gives them) -- for reading one many times over
    // without going back to the tree each time.
    static float valueOn (const std::vector<ControllerPoint>& points, double beat);

    std::vector<ControllerPoint> getControllerPoints (Controller) const;
    bool hasControllerPoints (Controller) const;

    // The curve's value at a beat, by the rules above.
    float getControllerValue (Controller, double beat) const;

    // What a stroke of the pen does: the points from `from` to `to` (in
    // either order, clamped to the pattern) replace whatever the curve had
    // between those beats.
    void replaceControllerPoints (Controller, double from, double to,
                                  const std::vector<ControllerPoint>& points, juce::UndoManager*);

    // The same, but the curve either side keeps the shape it had: a point
    // just outside each end holds what the curve was there. Without them a
    // stroke drawn between two others would be joined to both by straight
    // lines across what was never drawn -- which for a drawn pitch, 0 where
    // nothing is drawn, would bend notes nobody touched.
    void replaceControllerSpan (Controller, double from, double to,
                                const std::vector<ControllerPoint>& points, juce::UndoManager*);

    // How far outside a span's ends replaceControllerSpan puts those points.
    static constexpr double spanPinBeats = 1.0 / 512.0;

    // A curve that is at rest everywhere, gone: what a drawn pitch drawn
    // back to nothing leaves behind.
    void removeControllerIfResting (Controller, juce::UndoManager*);

    // The points between two beats, gone. Both ends included.
    void removeControllerPoints (Controller, double from, double to, juce::UndoManager*);

    // Replaces this pattern's curves with copies of another's.
    void copyControllersFrom (const Pattern& source, juce::UndoManager*);

    juce::ValueTree state;
};


// How a node that points at a file on disk stores it: an absolute path in
// `file`, plus the same file relative to the .carve in `relPath`. Resolving
// prefers the relative one when it lands on a file that exists, because that
// is exactly the case where the absolute one is wrong (the project was copied
// elsewhere, and the old path may still exist on this machine pointing at
// something else). Both sampler sounds and playlist audio clips use this, so
// a song moved with its media plays the same anywhere.
struct FileRef
{
    static juce::File getFile (const juce::ValueTree&);
    static void setFile (juce::ValueTree, const juce::File&, juce::UndoManager*);

    // Called with every file a song is pointed at, as it is pointed at it:
    // setFile is the one door all of them come through, whether from a
    // chooser, a drop, the browser or a relink. The model does nothing with
    // this itself. The app uses it to keep its access to the file across
    // launches where the system would otherwise take it away (see
    // app/SandboxAccess.h). Empty unless someone sets it.
    static std::function<void (const juce::File&)>& onFileReferenced();

    // Asked, when a song is loaded, about a file that is at neither of the
    // places the song has for it: where that file is now, or File() for
    // nowhere. For files whose folder is known to move under the song's feet
    // -- the app's own, which iOS moves on every update. The model does
    // nothing with this itself; empty unless someone sets it.
    static std::function<juce::File (const juce::File&)>& relocate();

    // Whether the node names a file at all, and what that file is called.
    // Both read the stored strings rather than getFile(): a hand-written song
    // can hold a relative `file`, or a `relPath` alone, and getFile() gives
    // an empty File for either -- but the node still means a file, and a
    // search for it by name needs the name it was given.
    static bool hasFile (const juce::ValueTree&);
    static juce::String getFileName (const juce::ValueTree&);

    // Called by Song::loadFromFile / saveToFile once the song's own location
    // is known, which is the only thing a relative path is relative to.
    static void resolve (juce::ValueTree, const juce::File& songDirectory);
    static void refresh (juce::ValueTree, const juce::File& songDirectory);
};

// How long an audio file is, in seconds, or 0 for anything that can't be
// read. The playlist needs this to give a dropped file a length, and that is
// the only thing in the model that has to look at audio data rather than at
// the tree.
double readAudioFileLengthSeconds (const juce::File&);


// One sample a sampler generator plays: a file, mapped across a key range and
// pitched from a root note. That is deliberately all of it -- one sample laid
// over the keyboard, or a handful with a root note each, covers the one-shot
// and drum-kit cases without a zone editor.
class SamplerSound
{
public:
    explicit SamplerSound (juce::ValueTree v) : state (std::move (v)) {}

    // A sound carrying nothing but a path plays its whole file across the
    // whole keyboard at unity gain, which is what a just-chosen sample should
    // do. Everything below is stored only once it differs from that.
    static constexpr int defaultRootNote = 60;      // middle C: the sample plays back untransposed there
    static constexpr int lowestNote = 0;
    static constexpr int highestNote = 127;

    juce::String getId() const    { return state[ids::id]; }
    juce::String getName() const  { return state[ids::name]; }

    void setName (const juce::String& n, juce::UndoManager* um)  { state.setProperty (ids::name, n, um); }

    // The sample, as an absolute path. A relative one is stored alongside it;
    // see FileRef for why, and which of the two wins.
    juce::File getFile() const                                   { return FileRef::getFile (state); }
    void setFile (const juce::File& f, juce::UndoManager* um)    { FileRef::setFile (state, f, um); }

    int getRootNote() const  { return state.getProperty (ids::rootNote, defaultRootNote); }
    int getMinNote() const   { return state.getProperty (ids::minNote, lowestNote); }
    int getMaxNote() const   { return state.getProperty (ids::maxNote, highestNote); }

    void setRootNote (int midiNote, juce::UndoManager* um)
    {
        state.setProperty (ids::rootNote, juce::jlimit (lowestNote, highestNote, midiNote), um);
    }

    void setKeyRange (int lowest, int highest, juce::UndoManager*);

    float getGainDb() const  { return state.getProperty (ids::gainDb, 0.0f); }
    float getPan() const     { return state.getProperty (ids::pan, 0.0f); }

    void setGainDb (float db, juce::UndoManager* um)  { state.setProperty (ids::gainDb, juce::jlimit (-48.0f, 48.0f, db), um); }
    void setPan (float p, juce::UndoManager* um)      { state.setProperty (ids::pan, juce::jlimit (-1.0f, 1.0f, p), um); }

    // The stretch of the file this sound is: from getStartSeconds, for
    // getSpanSeconds (0 = on to the end of the file). Both zero -- the whole
    // file -- for anything but a slice taken from a break. Stored only when set.
    double getStartSeconds() const  { return juce::jmax (0.0, (double) state.getProperty (ids::start, 0.0)); }
    double getSpanSeconds() const   { return juce::jmax (0.0, (double) state.getProperty (ids::span, 0.0)); }

    void setRegion (double startSeconds, double spanSeconds, juce::UndoManager* um)
    {
        if (startSeconds > 0.0) state.setProperty (ids::start, startSeconds, um);
        else                    state.removeProperty (ids::start, um);

        if (spanSeconds > 0.0)  state.setProperty (ids::span, spanSeconds, um);
        else                    state.removeProperty (ids::span, um);
    }

    // How much of that stretch plays, in seconds; zero plays all of it, which
    // is what old songs (and a just-assigned sample) do.
    double getLengthSeconds() const { return state.getProperty (ids::length, 0.0); }
    void setLengthSeconds (double seconds, juce::UndoManager* um)
    {
        state.setProperty (ids::length, juce::jlimit (0.0, 36000.0, seconds), um);
    }

    // What the sampler is to play, in seconds from getStartSeconds: the
    // length when one is set, else the span, else 0 for the rest of the file.
    double getPlayedSeconds() const
    {
        const auto length = getLengthSeconds();
        const auto span = getSpanSeconds();

        if (length > 0.0)
            return span > 0.0 ? juce::jmin (length, span) : length;

        return span;
    }

    juce::ValueTree state;
};


// One insert effect on a generator's track. Either one of Carve's own
// plugins, named by its xmlTypeName, or an external VST3/AU described the same
// way the instrument is. The id is what the sync keeps the live plugin by
// (plugins::LiveShared), so it plays on through a change to the song.
class Effect
{
public:
    explicit Effect (juce::ValueTree v) : state (std::move (v)) {}

    static constexpr const char* externalType = "plugin";

    // The Ducker's xmlTypeName (plugins::DuckerPlugin), spelled here because
    // the model does not see the plugins. sync/LiveSync.cpp checks the two agree.
    static constexpr const char* duckerType = "carveDucker";

    juce::String getId() const    { return state[ids::id]; }
    juce::String getType() const  { return state[ids::type]; }
    bool isExternal() const       { return getType() == externalType; }
    bool isDucker() const         { return getType() == duckerType; }
    bool isEnabled() const        { return state.getProperty (ids::enabled, true); }

    void setEnabled (bool e, juce::UndoManager* um)  { state.setProperty (ids::enabled, e, um); }

    // Which generator's audio feeds this effect's sidechain input, for effects
    // that have one (the compressor). Empty means none. Stored as a generator
    // id rather than anything engine-side, so it survives a reload; the sync
    // resolves it to the live track each time (CoreSong).
    //
    // A Ducker keeps its trigger here too -- the Kick Designer whose notes it
    // pumps to -- so that deleting or copying a generator treats both kinds of
    // key alike. Set a Ducker's through Song::setDuckerTrigger, which only
    // takes a Kick Designer.
    //
    // What an EQ ducks under (setDuckSourceId) is one as well, kept under a
    // name of its own: versions before it would wire a sidechainSource into
    // the two inputs their EQ has, and play the other track through it.
    juce::String getSidechainSourceId() const
    {
        return state.hasProperty (ids::duckSource) ? state[ids::duckSource] : state[ids::sidechainSource];
    }

    void setSidechainSourceId (const juce::String& generatorId, juce::UndoManager* um)  { setSource (ids::sidechainSource, generatorId, um); }
    void setDuckSourceId (const juce::String& generatorId, juce::UndoManager* um)  { setSource (ids::duckSource, generatorId, um); }

    // For an external effect: which plugin, and its last captured state.
    void setPlugin (const juce::PluginDescription&, juce::UndoManager*);
    std::optional<juce::PluginDescription> getPluginDescription() const;
    void setPluginState (const juce::String& base64, juce::UndoManager* um)  { state.setProperty (ids::state, base64, um); }
    juce::String getPluginState() const  { return state[ids::state]; }

    // One of Carve's own plugins *is* its ValueTree, so its parameters are
    // kept by storing that tree here rather than as an opaque blob. Without
    // this every reload would hand the user a compressor back at its defaults.
    juce::ValueTree getInternalState() const;
    void setInternalState (const juce::ValueTree& pluginState, juce::UndoManager*);

    juce::ValueTree state;

private:
    // One effect hears one track, so whichever name it was kept under goes.
    void setSource (const juce::Identifier& kind, const juce::String& generatorId, juce::UndoManager* um)
    {
        for (const auto& name : { ids::sidechainSource, ids::duckSource })
            if (name != kind || generatorId.isEmpty())
                state.removeProperty (name, um);
        if (generatorId.isNotEmpty())
            state.setProperty (kind, generatorId, um);
    }
};

// An insert chain: the EFFECTS list of whatever owns it. A generator, a group,
// a return, the master bus and the mastering chain all carry the same EFFECT
// nodes with the same ids and the same order semantics, so they share this
// rather than each spelling out the list again -- which they once did, five
// times over, and which is how one of them ends up missing a fix.
//
// Wraps the owner rather than the EFFECTS node itself, because that node is
// not there until the first effect is: a chain that has never had anything in
// it reads as empty and creates nothing.
class EffectChain
{
public:
    // The chain under the owner's EFFECTS child.
    explicit EffectChain (juce::ValueTree ownerState) : owner (std::move (ownerState)) {}

    // The chain one node further down, under the owner's `viaChild` (the
    // mastering chain, MASTER/MASTERING/EFFECTS). Both nodes are made on the
    // first add rather than on any read, so a song that never uses the chain
    // saves exactly as it did before the chain existed.
    EffectChain (juce::ValueTree ownerState, const juce::Identifier& viaChild)
        : owner (std::move (ownerState)), via (viaChild) {}

    // In signal order.
    std::vector<Effect> getEffects() const;
    std::optional<Effect> findEffect (const juce::String& effectId) const;

    // `type` is one of Carve's plugins' xmlTypeName, or Effect::externalType with a
    // description for a VST3/AU.
    Effect addEffect (const juce::String& type, const juce::PluginDescription*, juce::UndoManager*);

    // Takes the owner's automation lanes and modulator assignments on the
    // effect with it, so nothing is left driving a parameter that is gone.
    void removeEffect (const Effect&, juce::UndoManager*);
    void moveEffect (const Effect&, int newIndex, juce::UndoManager*);

    // The EFFECTS node, or an invalid tree while the chain has never had
    // anything in it.
    juce::ValueTree getState() const;

private:
    juce::ValueTree owner;
    juce::Identifier via;   // null: EFFECTS hangs off the owner directly
};


// One point on an automation lane. The value is the parameter's own value --
// fader position for volume, -1..1 for pan -- because that is what tracktion's
// curves store, so nothing translates twice.
class AutomationPoint
{
public:
    explicit AutomationPoint (juce::ValueTree v) : state (std::move (v)) {}

    double getBeat() const   { return state[ids::beat]; }
    float getValue() const   { return state[ids::value]; }
    float getCurve() const   { return state.getProperty (ids::curve, 0.0f); }

    void setBeat (double beat, juce::UndoManager* um)   { state.setProperty (ids::beat, juce::jmax (0.0, beat), um); }
    void setValue (float value, juce::UndoManager* um)  { state.setProperty (ids::value, value, um); }
    void setCurve (float curve, juce::UndoManager* um)  { state.setProperty (ids::curve, juce::jlimit (-1.0f, 1.0f, curve), um); }

    juce::ValueTree state;
};

// A parameter's automation over the whole song. Positions are beats -- the
// engine wants seconds, but a curve stored in seconds would detach from the
// music at the first tempo change; the sync converts on the way in (CoreRender).
class AutomationLane
{
public:
    explicit AutomationLane (juce::ValueTree v) : state (std::move (v)) {}

    // What the volume/pan targets are called; anything else is an effect id
    // (or instrumentTarget), with getParam() naming the parameter.
    static constexpr const char* volumeTarget = "volume";
    static constexpr const char* panTarget = "pan";
    static constexpr const char* instrumentTarget = "instrument";

    juce::String getTarget() const  { return state[ids::target]; }
    juce::String getParam() const   { return state[ids::param]; }

    int getNumPoints() const;
    std::vector<AutomationPoint> getPoints() const;   // beat order

    AutomationPoint addPoint (double beat, float value, juce::UndoManager*);
    void removePoint (const AutomationPoint&, juce::UndoManager*);

    juce::ValueTree state;
};


// A modulation source on a generator -- an LFO for now, the kind field there
// for others (step, envelope follower, random). Its
// assignments say which parameters it drives, addressed the same way an
// automation lane is.
class ModifierAssign
{
public:
    explicit ModifierAssign (juce::ValueTree v) : state (std::move (v)) {}

    juce::String getTarget() const  { return state[ids::target]; }
    juce::String getParam() const   { return state[ids::param]; }
    float getAmount() const         { return state.getProperty (ids::amount, 1.0f); }

    void setAmount (float a, juce::UndoManager* um)  { state.setProperty (ids::amount, juce::jlimit (-1.0f, 1.0f, a), um); }

    juce::ValueTree state;
};

class GenModifier
{
public:
    explicit GenModifier (juce::ValueTree v) : state (std::move (v)) {}

    static constexpr const char* lfoKind = "lfo";

    juce::String getId() const    { return state[ids::id]; }
    juce::String getKind() const  { return state.getProperty (ids::kind, lfoKind); }

    // Mirrored one to one onto the LFOModifier's own properties, so the model
    // needs no opinion about their meaning -- rateType 3 is "bar", wave 0 is
    // sine, exactly as tracktion defines them.
    float getRate() const      { return state.getProperty (ids::rate, 1.0f); }
    float getRateType() const  { return state.getProperty (ids::rateType, 3.0f); }
    float getDepth() const     { return state.getProperty (ids::depth, 1.0f); }
    float getWave() const      { return state.getProperty (ids::wave, 0.0f); }
    float getSyncType() const  { return state.getProperty (ids::syncType, 0.0f); }
    bool isBipolar() const     { return state.getProperty (ids::bipolar, false); }
    float getPhase() const     { return state.getProperty (ids::phase, 0.0f); }
    float getOffset() const    { return state.getProperty (ids::offset, 0.0f); }

    void set (const juce::Identifier& property, const juce::var& value, juce::UndoManager* um)
    {
        state.setProperty (property, value, um);
    }

    std::vector<ModifierAssign> getAssigns() const;
    ModifierAssign addAssign (const juce::String& target, const juce::String& param, juce::UndoManager*);
    void removeAssign (const ModifierAssign&, juce::UndoManager*);

    juce::ValueTree state;
};

class Send;
class Return;

class Generator
{
public:
    explicit Generator (juce::ValueTree v) : state (std::move (v)) {}

    juce::String getId() const      { return state[ids::id]; }
    juce::String getName() const    { return state[ids::name]; }
    juce::String getType() const    { return state[ids::type]; }

    // What this generator's type can do (see GeneratorTypes.h). The
    // questions below that are about abilities rather than about one type
    // are answered from it.
    const GeneratorTypeInfo& getTypeInfo() const  { return getGeneratorTypeInfo (getType()); }
    GeneratorFamily getFamily() const             { return getTypeInfo().family; }

    // Plays patterns: the instruments. An audio row places files and a
    // visual sampler places pictures, both straight on the playlist.
    bool playsPatterns() const  { return getFamily() == GeneratorFamily::instrument; }

    // Has a track in the engine, a strip in the mixer, and something in the
    // export's audio: everything but the visual samplers.
    bool makesSound() const     { return getFamily() != GeneratorFamily::visual; }

    // A layer of the video; and the kind whose clips are picture files.
    bool isVisual() const                    { return getFamily() == GeneratorFamily::visual; }
    VisualContent getVisualContent() const   { return getTypeInfo().visualContent; }
    bool showsPictures() const               { return getVisualContent() == VisualContent::pictures; }

    // The one generator type the model itself has to reason about: a sampler
    // keeps its instrument's whole configuration in the tree, where the other
    // two only name a plugin.
    static constexpr const char* samplerType = "sampler";

    // A drum kit is the same SamplerPlugin with one sample per pad instead of
    // one stretched across the keyboard, so it differs only in how it is
    // presented and filled in -- everything downstream treats it as a sampler.
    static constexpr const char* drumKitType = "drum-sampler";

    // An audio generator plays files placed on its playlist row instead of
    // patterns, so it hosts no instrument at all -- its track carries wave
    // clips where every other type carries MIDI. It still has a fader, a pan
    // and an effect chain, which is why it is a generator type rather than a
    // separate kind of thing.
    static constexpr const char* audioType = "audio";

    // A reference track: an audio row holding a finished record to hold the
    // mix up against. Laid out exactly as an audio row is -- files dropped
    // on it, clips moved to line its drop up with the song's -- but never
    // mixed in: its Edit track is muted, and soloing it is what plays it,
    // instead of the mix (see ReferencePlayerPlugin). Its fader is a trim on
    // the reference, and with matchLevel on (the default) it is played at
    // the mix's loudness. isAudio() is true of it: everything an audio row
    // does, it does; isReference() is for what it does differently.
    static constexpr const char* referenceType = "reference";

    // The built-in synth and the built-in drum machine. Both are Carve's
    // own plugins, so their settings are kept the way an internal
    // effect's are: the plugin's own tree, under INSTRUMENT (see
    // getInternalState), rather than as an opaque blob.
    static constexpr const char* synthType = "internal-synth";
    static constexpr const char* drumSynthType = "drum-synth";

    // A kick designer: a patch of its own, stored the way the two above are.
    static constexpr const char* gabberKickType = "gabber-kick";

    // A recorded drum kit and a recorded bass, resynthesised from an analysis
    // compiled into the app -- no files to find -- with their knobs stored
    // the way the three above keep theirs.
    static constexpr const char* acousticDrumsType = "acoustic-drums";
    static constexpr const char* electricBassType = "electric-bass";

    // A modelled acoustic piano: computed, not recorded, so nothing to
    // load either, and its knobs kept the same way.
    static constexpr const char* pianoType = "piano";

    // A wavetable synth: its tables are computed (or imported into its own
    // tree), so nothing to load, and its knobs kept the same way.
    static constexpr const char* wavetableType = "wavetable";

    // A modelled electric bass, the same way: strings, hands, pickups and amp
    // computed, nothing to load, its knobs its plugin's own tree.
    static constexpr const char* bassModelType = "bass-model";

    // A singer computed rather than recorded (a physical model of the lungs,
    // vocal folds and tract), sung from the lyrics on its notes as the
    // voicebank Singer is. Nothing on disk: its knobs are its plugin's own tree, kept
    // the way the instruments above keep theirs.
    static constexpr const char* vocalModelType = "vocal-model";

    // The same singer reading its lyrics as English: words through a
    // pronouncing dictionary, a "+" note carrying on the word before. The
    // same plugin, told the language when it is made.
    static constexpr const char* vocalModelEnType = "vocal-model-en";

    // An SF2 player. Its sound is a file on disk, the way a sampler's is, so
    // the file is kept the way a sampler sound's is -- one SOUND node, with
    // the relative-path, missing-media and relink handling that comes with
    // it -- and the preset it plays sits on that node too. Nothing in its
    // plugin's own tree is worth keeping, so unlike the two above it has no
    // INSTRUMENT state: the model is the whole of it, and an undo of a
    // preset change is an ordinary model undo.
    static constexpr const char* soundFontType = "soundfont";

    // An SFZ player: a text file naming the samples it plays and when, the
    // format sample libraries come in. Kept as the SF2 player's file is (one
    // SOUND node, with the relative-path and missing-media handling that comes
    // with it); its samples are found beside the .sfz, as the file names
    // them. Like the SF2 player, it keeps no INSTRUMENT state: the file is
    // the whole of it. Keyswitched articulations are notes on the instrument's switch
    // keys, which the player takes as switches rather than playing them.
    static constexpr const char* sfzType = "sfz";

    // A singer: a UTAU voicebank, sung from the lyrics on its notes. Like the
    // SoundFont player, all it plays from is on disk and named by one SOUND
    // node -- here a folder -- and the plugin keeps nothing of its own.
    static constexpr const char* utauType = "utau";

    // A sampler of pictures: sixty-four pads laid out and played exactly as a
    // drum sampler's are, each holding an image instead of a sample. It makes
    // no sound and has no track: the Video window and the video export read
    // its notes straight from the model (see VisualSampler.h).
    static constexpr const char* visualSamplerType = "visual-sampler";

    // Drawn over the pictures: the song's notes going by, its spectrum, and
    // words typed into a clip.
    // Rows of the same kind as a video track, whose clips name no file and
    // say where on the song they show (see VisualLook, VisualNotes.h).
    static constexpr const char* visualPianoRollType = "visual-piano-roll";
    static constexpr const char* visualSpectrumType = "visual-spectrum";
    static constexpr const char* visualTextType = "visual-text";

    // The whole frame in one colour, to go behind the rest.
    static constexpr const char* visualColourType = "visual-colour";

    // A drawn character that sings a part's words.
    static constexpr const char* visualPortraitType = "visual-portrait";

    // A hosted plugin, named by its description (getPluginDescription).
    static constexpr const char* pluginType = "plugin";

    // One type each. What a family of types shares -- pads, lyrics, a
    // sampler underneath -- is asked of getTypeInfo() instead.
    bool isDrumKit() const    { return getType() == drumKitType; }
    bool isDrumSynth() const  { return getType() == drumSynthType; }
    bool isAcousticDrums() const { return getType() == acousticDrumsType; }
    bool isElectricBass() const  { return getType() == electricBassType; }
    bool isVocalModel() const    { return getType() == vocalModelType || getType() == vocalModelEnType; }
    bool isEnglishVocalModel() const  { return getType() == vocalModelEnType; }
    bool isSampler() const    { return getType() == samplerType; }
    bool isReference() const  { return getType() == referenceType; }
    bool isPlugin() const     { return getType() == pluginType; }

    // An audio row: a plain one or a reference. isReference() is for what a
    // reference does differently.
    bool isAudio() const    { return getFamily() == GeneratorFamily::audio; }

    // Laid out as sixty-four pads on the drum notes: a drum sampler, and a
    // visual sampler, which borrows its grid and its piano roll lanes.
    bool hasPads() const  { return getTypeInfo().pads; }
    bool keepsPluginState() const  { return getTypeInfo().keepsPluginState; }
    bool playsSamplerSounds() const  { return getTypeInfo().playsSamplerSounds; }

    bool isReferenceLevelMatched() const  { return state.getProperty (ids::matchLevel, true); }
    void setReferenceLevelMatched (bool matched, juce::UndoManager* um)  { state.setProperty (ids::matchLevel, matched, um); }
    bool isSoundFont() const  { return getType() == soundFontType; }
    bool isUtau() const       { return getType() == utauType; }

    // Whether its notes are sung, lyrics and all: the voicebank Singer and
    // the modelled one. What is particular to a voicebank (which lyrics it has
    // recordings for) is isUtau()'s alone.
    bool singsLyrics() const  { return getTypeInfo().singsLyrics; }
    bool heardInMix() const   { return getTypeInfo().heardInMix; }

    // Whether its instrument reads a controller, so a pattern's curve for it
    // (Pattern::Controller) means something. Which type reads which is in
    // the type table.
    bool readsController (Pattern::Controller controller) const
    {
        const auto& info = getTypeInfo();

        switch (controller)
        {
            case Pattern::Controller::pitchBend:     return info.readsPitchBend;
            case Pattern::Controller::modWheel:      return info.readsModWheel;
            case Pattern::Controller::singDynamics:  return info.readsSingDynamics;

            // Not a controller anything is sent: a singer reads its drawn
            // pitch from the pattern (see sync/TriggerContent.cpp).
            case Pattern::Controller::singPitch:     return false;
        }

        return false;
    }

    // Whether its instrument reads a note's play mode (Note::PlayMode) or
    // how it is reached (Note::Technique): the type table's answer.
    bool readsPlayModes() const   { return getTypeInfo().readsPlayModes; }
    bool readsTechniques() const  { return getTypeInfo().readsTechniques; }

    // A breakbeat slicer: one loop (an Amen, a Think) cut into slices, slice
    // i on note breakFirstNote + i. The loop is the generator's one SOUND,
    // the way a SoundFont's file is; where it is cut is SLICES, in the model,
    // so moving a cut is an ordinary undoable edit and nothing about it lives
    // in the plugin.
    static constexpr const char* breakType = "break";
    bool isBreak() const      { return getType() == breakType; }

    // The kick's note, as on a drum kit: a slicer is played like one, and its
    // slices sit where a kit's pads would in any other DAW's piano roll.
    static constexpr int breakFirstNote = 36;
    static constexpr int maxBreakSlices = 64;

    // How close two cuts may be. A slice shorter than this is a click.
    static constexpr double minBreakSliceSeconds = 0.005;

    // What a fresh loop is cut into: sixteenths of a one-bar loop, eighths
    // of a two-bar one -- either way the grid the drummer played on, which
    // for a straight break is most of the way to the right cuts.
    static constexpr int defaultBreakSlices = 16;

    // For type "break": the loop (an empty File for none yet).
    juce::File getBreakFile() const;

    // A new loop, cut into defaultBreakSlices even slices, with its length in
    // bars guessed from its length in seconds (see guessBreakBars). What a
    // load does; the user's cuts on the old loop mean nothing on a new one.
    void setBreakFile (const juce::File&, double loopSeconds, double beatsPerBar, juce::UndoManager*);

    // How many bars the loop is. With the time signature that is its tempo,
    // which only matters to repitching -- slices played from a pattern land
    // on the song's beats whatever the loop's tempo was.
    int getBreakBars() const;
    void setBreakBars (int bars, juce::UndoManager*);

    // The loop's own tempo, from its length and its bars.
    double getBreakBpm (double loopSeconds, double beatsPerBar) const;

    // How many bars a loop of this length is. A file named with its tempo
    // ("amen_175.wav", "think 92bpm.wav") is taken at its word: a number from
    // 60 to 250 in the name is the BPM, and the bars are whatever that makes
    // of the length. Otherwise 1, 2, 4, 8 or 16 bars, whichever lands closest
    // to 140 BPM -- an Amen (4 bars, about 7 s) comes out at 4.
    static int guessBreakBars (double loopSeconds, double beatsPerBar, const juce::String& fileName = {});

    // Repitch: the whole loop sped up or slowed down with the song, pitch and
    // all, the way a sampler played at a faster tempo sounds. Off, each slice
    // plays at its own speed and the song's tempo only moves where they start.
    bool isBreakRepitched() const  { return state.getProperty (ids::breakRepitch, false); }
    void setBreakRepitched (bool, juce::UndoManager*);

    // Where each slice starts, in seconds into the loop, in order. Empty with
    // no loop.
    std::vector<double> getBreakSlices() const;

    // Every cut at once, replacing what was there: an even division, or
    // what transient detection found. Sorted, with cuts closer than
    // minBreakSliceSeconds and past loopSeconds dropped, and at most
    // maxBreakSlices kept. Notes are left alone -- a re-slice is a new set of
    // slices, and slice 3 is still the third.
    void setBreakSlices (std::vector<double> starts, double loopSeconds, juce::UndoManager*);
    void divideBreakEvenly (int count, double loopSeconds, juce::UndoManager*);

    // One cut moved, kept between its neighbours. Slice numbers don't change,
    // so no note does either.
    void moveBreakSlice (int index, double start, double loopSeconds, juce::UndoManager*);

    // A new cut at `start`, splitting the slice it lands in. The new slice is
    // the back half, so every note on a later slice moves up a key to keep
    // playing the sound it did, and notes on the slice that was split stay on
    // its front half. Returns the new slice's index, or -1 when no cut fits
    // there (too close to another, past the end, or the slicer is full).
    int insertBreakSlice (double start, double loopSeconds, juce::UndoManager*);

    // A cut removed: the slice before it grows over it, and the notes follow
    // -- those on the removed slice to that grown one, those after it down a
    // key. The first slice's removal hands its notes to the slice that is
    // first after it. The last remaining slice is never removed.
    bool removeBreakSlice (int index, juce::UndoManager*);

    // A new pattern that plays the loop as it was recorded: each slice on
    // the beat it came from, as long as it lasts. What a loaded break opens
    // on, so the first thing it does is sound like itself.
    Pattern createBreakPattern (double loopSeconds, double beatsPerBar, juce::UndoManager*);

    // Whether a pattern is exactly what createBreakPattern would write for
    // the cuts as they are now, and writing that into one. Together they let
    // an edit of the cuts carry the as-recorded pattern along: one that
    // played the loop as recorded before the edit is rewritten to play it
    // as recorded after it, rather than playing the old cuts' rhythm on the
    // new ones. A pattern the user has changed is theirs and is left alone.
    bool playsBreakAsRecorded (const Pattern&, double loopSeconds, double beatsPerBar) const;
    void fillBreakAsRecorded (Pattern&, double loopSeconds, double beatsPerBar, juce::UndoManager*) const;

    // For type "utau": the voicebank's folder (an empty File for none yet).
    // Kept as the generator's one SOUND, the way a SoundFont's file is, so
    // a voicebank moved with the song is found by its relative path and a
    // missing one is listed with the rest of the missing media.
    juce::File getVoicebankFolder() const;
    void setVoicebankFolder (const juce::File&, juce::UndoManager*);

    // For type "utau": how the voice is coloured on top of the recordings
    // (voice/VoiceStyle.h, where the singer reads it from).
    using VoiceStyle = voice::VoiceStyle;

    VoiceStyle getVoiceStyle() const;

    // One of them, by its id (ids::voiceGender etc.), clamped to its range.
    void setVoiceStyleValue (const juce::Identifier&, double value, juce::UndoManager*);

    // Each VoiceStyle value: the property it is kept in, its range, and the
    // member it is read into. The one list getVoiceStyle, setVoiceStyleValue
    // and replaceInstrument all walk, so a value added to VoiceStyle is a row
    // here and nothing else.
    struct VoiceStyleField
    {
        juce::Identifier id;
        double low, high;
        double VoiceStyle::* member;
    };

    static const std::vector<VoiceStyleField>& getVoiceStyleFields();

    // For type "utau": the voice colour its notes are sung in unless one says
    // otherwise (Note::getSingColour), by its name in the voicebank. Empty:
    // the bank's own voice.
    juce::String getVoiceColour() const  { return state[ids::voiceColour].toString(); }
    void setVoiceColour (const juce::String& name, juce::UndoManager*);

    // For type "soundfont": the .sf2 it plays (an empty File for none yet),
    // and which of its presets. Bank 128 is where a General MIDI font keeps
    // its drum kits. Choosing a new file goes back to bank 0 program 0, which
    // in a GM font is the piano and in any other is its first preset.
    juce::File getSoundFontFile() const;
    void setSoundFontFile (const juce::File&, juce::UndoManager*);
    int getSoundFontBank() const;
    int getSoundFontProgram() const;
    void setSoundFontPreset (int bank, int program, juce::UndoManager*);

    // For type "sfz": the .sfz it plays (an empty File for none yet).
    juce::File getSfzFile() const;
    // Another file takes the last one's controls (its controllers' values,
    // kept with the player's knobs) with it.
    void setSfzFile (const juce::File&, juce::UndoManager*);

    void setName (const juce::String& n, juce::UndoManager* um)  { state.setProperty (ids::name, n, um); }

    // Plays the generator's notes on another instrument: `type` is one of
    // the types above (not audio -- the notes have to go somewhere), or
    // "plugin" with the plugin's description. What the notes are and where
    // they go stays: the name, the patterns and their clips, the effects,
    // sends, mixer and group, the modulators and the automation on anything
    // but the instrument. Everything about the old instrument goes -- its
    // plugin and its settings, its samples, font, voicebank or loop, its
    // voice and its cuts -- and so do the lanes and assignments on its
    // parameters, which the new one does not have. The new instrument starts
    // as a new generator of its type would. From one singer to another, words
    // the new one would not sing as written are written again
    // (singing::refitLyrics), which can make one note two, and a pitch drawn
    // by hand is kept where it was drawn (singing::refitDrawnPitch).
    void replaceInstrument (const juce::String& type, const juce::PluginDescription*, juce::UndoManager*);

    // Whether replaceInstrument can be used on this generator: one of the
    // instrument family. Not an audio row, and not a visual sampler, whose
    // pads hold pictures, which no instrument plays.
    bool canReplaceInstrument() const  { return getFamily() == GeneratorFamily::instrument; }

    // Mixer state, applied to the generator's track by the sync (CoreSong). Stored as
    // optional properties so older songs (and the demo) load with the defaults
    // a freshly created track used to get.
    static constexpr float defaultVolumeDb = -6.0f;

    float getVolumeDb() const  { return state.getProperty (ids::volumeDb, defaultVolumeDb); }
    float getPan() const       { return state.getProperty (ids::pan, 0.0f); }
    bool isMuted() const       { return state.getProperty (ids::mute, false); }
    bool isSoloed() const      { return state.getProperty (ids::solo, false); }

    void setVolumeDb (float db, juce::UndoManager* um)  { state.setProperty (ids::volumeDb, db, um); }
    void setPan (float p, juce::UndoManager* um)        { state.setProperty (ids::pan, p, um); }
    void setMuted (bool m, juce::UndoManager* um)       { state.setProperty (ids::mute, m, um); }

    // Solo is a way of listening to the mix, not a change to it, so it is
    // never in the undo history (as in Logic, Live and FL Studio): ⌘Z after a
    // solo undoes the last edit, not the solo. It is still saved, and still an
    // unsaved change. Mute, which is part of the mix, stays undoable.
    //
    // A reference track's solo is exclusive among the references -- the A/B
    // switch is between the mix and one reference -- and is made so here, in
    // the same click, rather than tidied up after.
    void setSoloed (bool s);

    // The group bus this generator feeds, or empty for straight to the master.
    // Not a mixer property: it moves audio from one bus to another, which is a
    // different graph rather than a different fader position.
    juce::String getGroupId() const  { return state[ids::groupId]; }

    void setGroupId (const juce::String& id, juce::UndoManager* um)
    {
        if (id.isEmpty())
            state.removeProperty (ids::groupId, um);
        else
            state.setProperty (ids::groupId, id, um);
    }

    // True for the properties above. Lets listeners treat mixer moves (which
    // arrive continuously while a fader is dragged) differently from
    // structural edits.
    static bool isMixerProperty (const juce::Identifier& property)
    {
        return property == ids::volumeDb || property == ids::pan
                || property == ids::mute || property == ids::solo;
    }

    // For type "plugin": which external plugin this generator hosts, and its
    // saved state (base64 of getStateInformation). The state is captured from
    // the live instance on save and restored on load.
    void setPlugin (const juce::PluginDescription&, juce::UndoManager*);
    std::optional<juce::PluginDescription> getPluginDescription() const;
    void setPluginState (const juce::String& base64, juce::UndoManager*);
    juce::String getPluginState() const;

    // For an internal instrument (4OSC, the drum synth): its plugin's own
    // ValueTree, captured on save and handed back to the plugin cache on
    // load, the same way an internal effect keeps its settings. Kept under an
    // INSTRUMENT node of our own so it can never be mistaken for the PLUGIN
    // node that describes an external instrument.
    //
    // There is one INSTRUMENT per plugin type the generator has played this
    // session. The live state is captured without the undo manager (it is
    // not an edit), so nothing undoable may add or remove these nodes: the
    // history finds children by index, and a node it does not know about
    // moves them. replaceInstrument therefore leaves them, the sync asks for
    // the one its type plays (getInternalState (pluginType)) -- so undoing a
    // replace finds the old instrument's knobs where they were -- and a load,
    // which has no history to keep, drops the rest.
    juce::ValueTree getInternalState() const;   // the first, whatever its type
    juce::ValueTree getInternalState (const juce::String& pluginTypeName) const;

    // Writes the state into the INSTRUMENT holding that plugin type, in
    // place: the holder keeps its position among the generator's children,
    // which the undo history remembers children by. A type with no holder
    // yet gets one on the end. An invalid tree removes every holder.
    void setInternalState (const juce::ValueTree& pluginState, juce::UndoManager*);

    // Every INSTRUMENT but the one holding `pluginType`. Only for a song
    // with no undo history (a load):
    // removing a child behind the history's back moves the children it
    // remembers by position.
    void dropInternalStatesOtherThan (const juce::String& pluginTypeName, juce::UndoManager*);
    int getNumInternalStates() const;

    // For type "sampler": the samples it plays, in the order the sampler gets
    // them. Empty for every other type, and the SOUNDS node stays out of the
    // tree entirely until a sample is assigned, so nothing else changes shape.
    std::vector<SamplerSound> getSounds() const;

    SamplerSound addSound (const juce::File&, juce::UndoManager*);
    void removeSound (const SamplerSound&, juce::UndoManager*);

    // Points the generator at one sample across the whole keyboard, dropping
    // whatever it had. This is what the panel's file chooser and file drops
    // do: the tree can hold a multi-sample kit, but nothing edits one yet.
    SamplerSound setSingleSound (const juce::File&, juce::UndoManager*);

    // Modulation sources and what they drive.
    std::vector<GenModifier> getModifiers() const;
    std::optional<GenModifier> findModifier (const juce::String& modifierId) const;
    GenModifier addModifier (const juce::String& kind, juce::UndoManager*);
    void removeModifier (const GenModifier&, juce::UndoManager*);

    // Automation lanes, one per automated parameter. findLane answers by
    // (target, param); addLane materialises on first use.
    std::vector<AutomationLane> getAutomationLanes() const;
    std::optional<AutomationLane> findAutomationLane (const juce::String& target, const juce::String& param) const;
    AutomationLane addAutomationLane (const juce::String& target, const juce::String& param, juce::UndoManager*);
    void removeAutomationLane (const AutomationLane&, juce::UndoManager*);

    // Sends into return busses. findSend answers by return id; setSendGain
    // materialises the SEND node on first use, so an untouched send stays out
    // of the file.
    std::vector<Send> getSends() const;
    std::optional<Send> findSend (const juce::String& returnId) const;
    Send setSendGain (const juce::String& returnId, float gainDb, juce::UndoManager*);
    void removeSend (const juce::String& returnId, juce::UndoManager*);

    // Insert effects, in signal order, sitting between the instrument and the
    // track fader.
    EffectChain getEffectChain() const  { return EffectChain (state); }

    int getNumPatterns() const;
    Pattern getPattern (int index) const;
    std::vector<Pattern> getPatterns() const;
    std::optional<Pattern> findPattern (const juce::String& patternId) const;

    // `stem` with the first number after it that no pattern of this generator
    // is already called. What both createPattern and duplicatePattern name
    // their result, so neither ever has to ask the user for one.
    juce::String makeUniquePatternName (const juce::String& stem) const;

    // A new, empty, automatically named pattern, appended to the list.
    //
    // lengthBeats is what it opens at. Callers that know the song pass a bar
    // of its signature, so a 6/8 song doesn't open every pattern at a bar and
    // a third.
    Pattern createPattern (juce::UndoManager* um,
                           double lengthBeats = Pattern::defaultLengthBeats);

    // Copies a pattern into this generator: its length and its notes, under a
    // fresh id and an automatic name, so nothing that referenced the source
    // now references the copy. The source may belong to another generator,
    // which is all there is to copying a pattern between them.
    //
    // A copy of one of this generator's own patterns lands directly after it,
    // so a chain of clones reads in order in the picker; one from elsewhere
    // has nothing to sit next to and goes on the end.
    Pattern duplicatePattern (const Pattern& source, juce::UndoManager* um);

    // Appends a pattern under a name the caller chose. createPattern is what
    // the UI uses; this is for the places that have a name already -- the demo
    // song and a MIDI import.
    Pattern addPattern (const juce::String& name, double lengthBeats, juce::UndoManager* um);

    // The same, directly after `previous` in the list -- what a split does, so
    // the pieces read in order in the picker beside the pattern they came
    // from. Appended if `previous` is not one of this generator's.
    Pattern addPatternAfter (const Pattern& previous, const juce::String& name, double lengthBeats,
                             juce::UndoManager* um);
    void removePattern (const Pattern& pattern, juce::UndoManager* um);

    juce::ValueTree state;

private:
    // index < 0 appends. The one place a PATTERN node is built, so addPattern
    // and duplicatePattern cannot drift apart on what one is made of.
    Pattern insertPattern (int index, const juce::String& name, double lengthBeats,
                           juce::UndoManager* um);
};

class PlaylistClip
{
public:
    explicit PlaylistClip (juce::ValueTree v) : state (std::move (v)) {}

    juce::String getId() const           { return state[ids::id]; }
    juce::String getGeneratorId() const  { return state[ids::generatorId]; }
    juce::String getPatternId() const    { return state[ids::patternId]; }
    double getStart() const              { return state[ids::start]; }

    // A placement of its own is at least this long: a trim may cut a clip down
    // but never away. The same number as Pattern::minLengthBeats, and by
    // coincidence rather than by rule -- one is how short a pattern may be,
    // the other how short a placement of one may be.
    static constexpr double minLengthBeats = 1.0 / 16.0;

    // Four octaves either way. Past that a transposed pattern runs off the
    // ends of the MIDI range rather than sounding lower or higher.
    static constexpr int maxTransposeSemitones = 48;

    static double clampStart (double beats)    { return juce::jmax (0.0, beats); }
    static double clampLength (double beats)   { return juce::jmax (minLengthBeats, beats); }
    static int clampTranspose (int semitones)  { return juce::jlimit (-maxTransposeSemitones, maxTransposeSemitones, semitones); }

    // Clamped the way an AudioClip's is: a placement before the start of the
    // song is never played and never drawn, so the two kinds of placement had
    // no business disagreeing about it.
    void setStart (double beats, juce::UndoManager* um)  { state.setProperty (ids::start, clampStart (beats), um); }

    // Which of the generator's patterns this placement plays. Only patterns
    // belonging to the clip's own generator make sense here.
    void setPatternId (const juce::String& id, juce::UndoManager* um)  { state.setProperty (ids::patternId, id, um); }

    // How long this placement plays for, independent of its pattern: shorter
    // cuts the pattern off, longer repeats it. Absent means "as long as the
    // pattern", which is what every clip was before this existed — so older
    // songs keep playing exactly as they did.
    bool hasOwnLength() const  { return state.hasProperty (ids::length); }

    double getLength (double patternLengthBeats) const
    {
        const double length = state.getProperty (ids::length, 0.0);
        return length > 0.0 ? length : getPlayedLength (patternLengthBeats);
    }

    void setLength (double beats, juce::UndoManager* um)
    {
        state.setProperty (ids::length, clampLength (beats), um);
    }

    void clearLength (juce::UndoManager* um)  { state.removeProperty (ids::length, um); }

    // How many beats of the pattern's start this placement leaves out: what a
    // song moved earlier than its first beat loses (see moveHeadTo). The rest
    // is what it plays, and what it repeats when it is longer than that.
    // Absent means the whole pattern.
    double getOffset() const  { return clampOffset (state.getProperty (ids::offset, 0.0)); }

    static double clampOffset (double beats)  { return juce::jmax (0.0, beats); }

    // Written only where there is one, so a clip that plays its whole pattern
    // says nothing about it in the file.
    void setOffset (double beats, juce::UndoManager* um)
    {
        if (clampOffset (beats) > 0.0)
            state.setProperty (ids::offset, clampOffset (beats), um);
        else
            state.removeProperty (ids::offset, um);
    }

    // The pattern's length without what the offset leaves out: one repeat.
    double getPlayedLength (double patternLengthBeats) const
    {
        const auto offset = getOffset();
        return offset > 0.0 ? juce::jmax (minLengthBeats, patternLengthBeats - offset) : patternLengthBeats;
    }

    // Which beat of the pattern sounds this many beats into the clip.
    double patternBeatAt (double clipBeat, double patternLengthBeats) const
    {
        return getOffset() + std::fmod (juce::jmax (0.0, clipBeat), getPlayedLength (patternLengthBeats));
    }

    // Semitones added to every note of the pattern, for this placement only.
    int getTranspose() const  { return state.getProperty (ids::transpose, 0); }

    void setTranspose (int semitones, juce::UndoManager* um)
    {
        state.setProperty (ids::transpose, clampTranspose (semitones), um);
    }

    juce::ValueTree state;
};

// What a pattern placement says about itself beyond where it sits and what it
// plays, for the callers that build one from an existing clip -- a duplicate,
// a paste. No length means "as long as the pattern" and no transpose means "as
// written", which is exactly what a fresh clip has, so a copy of an ordinary
// clip stays identical in the saved file to the clip it came from.
struct ClipPlacement
{
    std::optional<double> length;
    int transpose = 0;
    double offset = 0.0;

    // Everything the source clip states outright, ready to place elsewhere.
    // Deliberately not a copy of its tree: a paste may retarget the clip at
    // another generator's pattern, and the clipboard carries scratch
    // attributes that have no business in the document.
    static ClipPlacement of (const PlaylistClip& source)
    {
        ClipPlacement placement;
        placement.transpose = source.getTranspose();
        placement.offset = source.getOffset();

        // A stored length of zero or less means "inherit" just as an absent
        // one does -- see getLength -- so it is carried over as absent, rather
        // than clamped up into a sixteenth-of-a-beat clip.
        if (const double stored = source.state.getProperty (ids::length, 0.0); stored > 0.0)
            placement.length = stored;

        return placement;
    }
};

// An audio file placed on an audio generator's row. Where a PlaylistClip
// names a pattern and inherits its length, this one names a file and states
// its length outright: there is no pattern to fall back on, and the source's
// own length is only known once something has read it off disk.
//
// Times are in beats, like everything else on the playlist. That does mean a
// tempo change slides the audio around rather than stretching it -- but the
// grid the user drops onto is a bar grid, so beats are what a placement is
// actually expressed in, and pitch-shifting is out of scope either way.
class AudioClip
{
public:
    explicit AudioClip (juce::ValueTree v) : state (std::move (v)) {}

    // A placement can be trimmed down to a tenth of a second. Short, because
    // this is a floor against a zero-length clip rather than a musical limit.
    static constexpr double minLengthSeconds = 0.1;

    juce::String getId() const           { return state[ids::id]; }
    juce::String getGeneratorId() const  { return state[ids::generatorId]; }

    // The source, stored the same way a sampler sound's is; see FileRef.
    juce::File getFile() const                                   { return FileRef::getFile (state); }
    void setFile (const juce::File& f, juce::UndoManager* um)    { FileRef::setFile (state, f, um); }

    // What the clip is called on the grid and on the track: the file's name,
    // because nothing here renames a placement.
    juce::String getName() const  { return getFile().getFileNameWithoutExtension(); }

    // Start is musical and length is not, on purpose. Where a clip sits is an
    // arrangement decision -- a vocal that enters at bar 9 should still enter
    // at bar 9 after a tempo change -- but how much of the file it plays is a
    // property of the file, and no tempo change can stretch it.
    double getStart() const           { return state[ids::start]; }
    double getLengthSeconds() const   { return std::max (minLengthSeconds, (double) state[ids::length]); }

    // Where in the source the placement starts, so a clip can play from part
    // way in. Everything reads and honours it, but no gesture writes one yet:
    // the grid only trims the end. Absent means "from the top", which is what
    // a dropped file gets.
    double getOffsetSeconds() const  { return std::max (0.0, (double) state.getProperty (ids::offset, 0.0)); }

    void setStart (double beats, juce::UndoManager* um)             { state.setProperty (ids::start, std::max (0.0, beats), um); }
    void setLengthSeconds (double seconds, juce::UndoManager* um)   { state.setProperty (ids::length, std::max (minLengthSeconds, seconds), um); }
    void setOffsetSeconds (double seconds, juce::UndoManager* um)   { state.setProperty (ids::offset, std::max (0.0, seconds), um); }

    juce::ValueTree state;
};

// A picture placed on a visual sampler's row of the playlist: the file,
// shown from `start` for `length` beats. Like an AudioClip it names its file
// itself; how it looks while it is up (effect, opacity, speed) is on the
// same node, read through VisualLook.
//
// Pictures are cut far finer than patterns are arranged, so these snap to
// beats and sixteenths where pattern clips snap to bars.
class VisualClip
{
public:
    explicit VisualClip (juce::ValueTree v) : state (std::move (v)) {}

    static constexpr double minLengthBeats = 1.0 / 16.0;

    static double clampStart (double beats)    { return juce::jmax (0.0, beats); }
    static double clampLength (double beats)   { return juce::jmax (minLengthBeats, beats); }

    juce::String getId() const           { return state[ids::id]; }
    juce::String getGeneratorId() const  { return state[ids::generatorId]; }
    double getStart() const              { return state[ids::start]; }
    double getLength() const             { return clampLength (state[ids::length]); }
    double getEnd() const                { return getStart() + getLength(); }

    // The picture, stored the way an audio clip's file is; see FileRef.
    juce::File getFile() const                                 { return FileRef::getFile (state); }
    void setFile (const juce::File& f, juce::UndoManager* um)  { FileRef::setFile (state, f, um); }
    juce::String getName() const                               { return getFile().getFileNameWithoutExtension(); }

    // A picture clip names a file; a piano roll's, a spectrum's or a text's does not,
    // and belongs only on a row of theirs.
    bool namesFile() const                        { return FileRef::hasFile (state); }
    bool fitsOn (const Generator& g) const        { return g.isVisual() && g.showsPictures() == namesFile(); }

    void setStart (double beats, juce::UndoManager* um)   { state.setProperty (ids::start, clampStart (beats), um); }
    void setLength (double beats, juce::UndoManager* um)  { state.setProperty (ids::length, clampLength (beats), um); }

    juce::ValueTree state;
};

class Song;

// Any one placement on the playlist, whichever of the three kinds it is: for
// the code that walks them all -- a load's fix-ups, removing or copying a
// generator's row, the song's length, a selection -- and would otherwise
// loop three times or test the node type itself. What only one kind has
// (a pattern, a file, seconds) stays on PlaylistClip, AudioClip and
// VisualClip; this is what every kind answers, each in its own way.
//
// The switches over Kind in src/model have no default on purpose: a
// fourth kind is a compiler warning at each place that has to learn of it.
class PlaylistItem
{
public:
    enum class Kind { pattern, audio, visual };

    // `v` must be a CLIP, AUDIOCLIP or VISUALCLIP node; see isPlacement.
    explicit PlaylistItem (juce::ValueTree v) : state (std::move (v))  { jassert (isPlacement (state)); }

    static bool isPlacement (const juce::ValueTree& node)
    {
        return node.hasType (ids::CLIP) || node.hasType (ids::AUDIOCLIP) || node.hasType (ids::VISUALCLIP);
    }

    Kind getKind() const
    {
        if (state.hasType (ids::AUDIOCLIP))   return Kind::audio;
        if (state.hasType (ids::VISUALCLIP))  return Kind::visual;
        return Kind::pattern;
    }

    juce::String getId() const           { return state[ids::id]; }
    juce::String getGeneratorId() const  { return state[ids::generatorId]; }
    double getStart() const              { return state[ids::start]; }

    // Through the kind's own setter, and so its own clamp.
    void setStart (double beats, juce::UndoManager*);

    // How many beats of the grid it covers, and where it ends. Both need the
    // song: a pattern clip's length can be its pattern's, and an audio
    // clip's is in seconds and so depends on the tempo it plays through.
    // Nothing for a pattern clip whose generator or pattern is not there.
    std::optional<double> getLengthBeats (const Song&) const;
    std::optional<double> getEndBeats (const Song&) const;

    // Where in the song, in seconds, the first moment of what it plays falls:
    // its pattern's first beat, its file's start. Before the song (negative)
    // when the placement leaves the head of it out.
    double getHeadSeconds (const Song&) const;

    // Moves it so that moment falls there, which is how a sung part and its
    // backing are lined up by a number (the clip panel's Offset). What would
    // come before the song is left out rather than lost: the placement then
    // starts at 0, part way in, and moving it later brings the head back.
    // Its other end keeps to the same moment of what it plays, and at least
    // the shortest clip there is stays. Pictures have no head to leave out:
    // they stop at 0.
    void moveHeadTo (double seconds, const Song&, juce::UndoManager*);

    juce::ValueTree state;
};

class Playlist
{
public:
    explicit Playlist (juce::ValueTree v) : state (std::move (v)) {}

    // Pattern placements only. The audio ones are children of this same node
    // and are reached through getAudioClips(), so neither count includes the
    // other.
    int getNumClips() const;
    PlaylistClip getClip (int index) const;
    std::vector<PlaylistClip> getClips() const;

    PlaylistClip addClip (const Generator& generator, const Pattern& pattern,
                          double startBeats, juce::UndoManager* um);

    // The same, for a placement that does not simply inherit its pattern's
    // length. One write rather than an add followed by a setLength and a
    // setTranspose: each of those re-entered every listener that rebuilds
    // itself off the playlist, and the states in between were a clip that
    // played the wrong thing for the wrong length.
    PlaylistClip addClip (const Generator& generator, const Pattern& pattern,
                          double startBeats, const ClipPlacement& placement,
                          juce::UndoManager* um);

    void removeClip (const PlaylistClip& clip, juce::UndoManager* um);

    // Audio placements live alongside the pattern ones as their own node type,
    // so getClips() keeps returning exactly what it always did.
    std::vector<AudioClip> getAudioClips() const;

    AudioClip addAudioClip (const Generator& generator, const juce::File& file,
                            double startBeats, double lengthSeconds, juce::UndoManager* um);
    void removeAudioClip (const AudioClip& clip, juce::UndoManager* um);

    // Picture placements, a node type of their own like the audio ones.
    std::vector<VisualClip> getVisualClips() const;

    // No file (File()) for a clip on a row that draws from the song.
    VisualClip addVisualClip (const Generator& generator, const juce::File& file, double startBeats,
                              double lengthBeats, juce::UndoManager* um);
    void removeVisualClip (const VisualClip& clip, juce::UndoManager* um);

    // Every placement of every kind, in document order.
    std::vector<PlaylistItem> getItems() const;
    void removeItem (const PlaylistItem& item, juce::UndoManager* um);

    juce::ValueTree state;
};


// Beats are quarter notes, as they are in tracktion, so a 6/8 bar is three of
// them rather than six.
struct TimeSignature
{
    int numerator = 4;
    int denominator = 4;

    double getBeatsPerBar() const  { return numerator * 4.0 / juce::jmax (1, denominator); }

    bool operator== (const TimeSignature&) const = default;
};

// A tempo change part way through the song. The song's own "tempo" is what
// plays until the first of these, so a song without any behaves exactly as it
// did before they existed.
class TempoChange
{
public:
    explicit TempoChange (juce::ValueTree v) : state (std::move (v)) {}

    // What a tempo may be, here rather than only in the spinner that edits
    // one: a song's tempo also arrives from disk, and every beats-to-seconds
    // walk divides by it.
    static constexpr double minBpm = 20.0;
    static constexpr double maxBpm = 999.0;

    static double clampBpm (double bpm)  { return juce::jlimit (minBpm, maxBpm, bpm); }

    double getStartBeat() const  { return state[ids::start]; }
    double getBpm() const        { return juce::jmax (1.0, (double) state[ids::bpm]); }

    // Clamped at zero, and refused outright if another change already owns the
    // beat -- so one change per beat holds on every path that writes one, not
    // only on the one that makes one. See Song::addTempoChange for why.
    void setStartBeat (double beat, juce::UndoManager*);

    void setBpm (double bpm, juce::UndoManager* um)  { state.setProperty (ids::bpm, clampBpm (bpm), um); }

    juce::ValueTree state;
};

// A time signature change. Constrained to a bar line by whatever writes it --
// the model does not enforce it, because "which bar" is only meaningful once
// you have walked the changes before this one.
class TimeSigChange
{
public:
    explicit TimeSigChange (juce::ValueTree v) : state (std::move (v)) {}

    double getStartBeat() const  { return state[ids::start]; }

    TimeSignature getSignature() const
    {
        return { juce::jmax (1, (int) state[ids::numerator]),
                 juce::jmax (1, (int) state[ids::denominator]) };
    }

    // Clamped and refused the same way TempoChange::setStartBeat is.
    void setStartBeat (double beat, juce::UndoManager*);

    void setSignature (TimeSignature sig, juce::UndoManager* um)
    {
        state.setProperty (ids::numerator, juce::jmax (1, sig.numerator), um);
        state.setProperty (ids::denominator, juce::jmax (1, sig.denominator), um);
    }

    juce::ValueTree state;
};

// One generator's send into a return bus. At most one per (generator, return);
// identity is the returnId.
class Send
{
public:
    explicit Send (juce::ValueTree v) : state (std::move (v)) {}

    static constexpr float defaultGainDb = -12.0f;

    juce::String getReturnId() const  { return state[ids::returnId]; }
    float getGainDb() const           { return state.getProperty (ids::gainDb, defaultGainDb); }

    void setGainDb (float db, juce::UndoManager* um)  { state.setProperty (ids::gainDb, juce::jlimit (-60.0f, 12.0f, db), um); }

    juce::ValueTree state;
};

// A shared effect bus: generators send into it by bus number, and the return
// track carries the shared effects. The bus number is allocated once and
// saved, so the send/return pairing survives a reload.
class Return
{
public:
    explicit Return (juce::ValueTree v) : state (std::move (v)) {}

    juce::String getId() const    { return state[ids::id]; }
    juce::String getName() const  { return state[ids::name]; }
    int getBusNumber() const      { return state[ids::busNumber]; }
    float getVolumeDb() const     { return state.getProperty (ids::volumeDb, 0.0f); }
    bool isMuted() const          { return state.getProperty (ids::mute, false); }

    void setName (const juce::String& n, juce::UndoManager* um)  { state.setProperty (ids::name, n, um); }
    void setVolumeDb (float db, juce::UndoManager* um)           { state.setProperty (ids::volumeDb, db, um); }
    void setMuted (bool m, juce::UndoManager* um)                { state.setProperty (ids::mute, m, um); }

    EffectChain getEffectChain() const  { return EffectChain (state); }

    juce::ValueTree state;
};

// A sub-mix bus. Everything whose groupId names it plays through its fader and
// its effects on the way to the master, so a group is one compressor over four
// drum tracks rather than four of them.
//
// Not a Return with the sends filled in: a send is a copy of the signal beside
// the dry one, and this replaces where the dry one goes. That is the whole
// difference between the two, and it is why they are two things.
class Group
{
public:
    explicit Group (juce::ValueTree v) : state (std::move (v)) {}

    juce::String getId() const    { return state[ids::id]; }
    juce::String getName() const  { return state[ids::name]; }

    // Unity, not the generator's -6: a bus that changes the mix the moment it
    // is made is a bus nobody trusts.
    float getVolumeDb() const  { return state.getProperty (ids::volumeDb, 0.0f); }
    float getPan() const       { return state.getProperty (ids::pan, 0.0f); }
    bool isMuted() const       { return state.getProperty (ids::mute, false); }
    bool isSoloed() const      { return state.getProperty (ids::solo, false); }

    void setName (const juce::String& n, juce::UndoManager* um)  { state.setProperty (ids::name, n, um); }
    void setVolumeDb (float db, juce::UndoManager* um)  { state.setProperty (ids::volumeDb, db, um); }
    void setPan (float p, juce::UndoManager* um)        { state.setProperty (ids::pan, juce::jlimit (-1.0f, 1.0f, p), um); }
    void setMuted (bool m, juce::UndoManager* um)       { state.setProperty (ids::mute, m, um); }
    void setSoloed (bool s)                             { state.setProperty (ids::solo, s, nullptr); }   // see Generator::setSoloed

    // The same set a generator calls its mixer properties, so a fader drag on
    // a group takes the same cheap path a fader drag on a track does.
    static bool isMixerProperty (const juce::Identifier& property)
    {
        return property == ids::volumeDb || property == ids::pan
                || property == ids::mute || property == ids::solo;
    }

    EffectChain getEffectChain() const  { return EffectChain (state); }

    juce::ValueTree state;
};

// The mix bus. It carries the same EFFECT nodes a generator does, so one
// effect implementation and one path through the sync cover both -- the only
// difference is which plugin list they end up in.
class MasterBus
{
public:
    explicit MasterBus (juce::ValueTree v) : state (std::move (v)) {}

    // Unity. The fader comes after the master effects, so the -3dB tracktion
    // gives a fresh Edit (which this once matched, to keep songs at the level
    // they had before the master bus was model-backed) held a song with a
    // limiter last 3dB under its ceiling. Songs that never moved the fader
    // play 3dB louder than they did before 2026-12-12.
    static constexpr float defaultVolumeDb = 0.0f;

    float getVolumeDb() const  { return state.getProperty (ids::volumeDb, defaultVolumeDb); }
    void setVolumeDb (float db, juce::UndoManager* um)  { state.setProperty (ids::volumeDb, db, um); }

    EffectChain getEffectChain() const  { return EffectChain (state); }

    juce::ValueTree state;
};

// The mastering chain: what turns the finished mix into the finished file --
// the heavy limiter, the loudness-maximising, the tone-shaping that only
// makes sense once nothing in the mix is going to move again.
//
// It is a chain of its own rather than the tail of the master's because of
// when it is heard. Those effects are expensive and they lie: a lookahead
// limiter adds latency to everything played live, and a mix balanced through
// one is balanced against how hard it squashes. So the chain is heard only in
// mastering mode (an app state, not a song one -- see sync::setMasteringActive)
// and always rendered into a mixdown, whatever the mode, since the file is
// what it exists for. Signal-wise it sits after the master's own effects and
// before the master fader, which the engine always keeps last.
//
// The EFFECT nodes are the generator's again, under MASTER/MASTERING, which
// is only created when the first effect is added: a song that never uses the
// chain saves exactly as it did before there was one.
class MasteringChain
{
public:
    // Wraps the MASTER node, not MASTERING, so that reading an empty chain
    // creates nothing.
    explicit MasteringChain (juce::ValueTree masterState) : master (std::move (masterState)) {}

    // How effect-chain sites and automation tell this chain from the master's
    // (whose owner id is empty) and from every generator and bus (whose ids
    // are UUIDs, and never start with '#').
    static constexpr const char* ownerId = "#mastering";

    EffectChain getEffectChain() const  { return EffectChain (master, ids::MASTERING); }

    // The MASTERING node, or an invalid tree while the chain has never had
    // anything in it.
    juce::ValueTree getState() const  { return master.getChildWithName (ids::MASTERING); }

    juce::ValueTree master;
};

class Song
{
public:
    explicit Song (juce::ValueTree v) : state (std::move (v)) {}

    static Song create (const juce::String& name);
    static std::optional<Song> fromXml (const juce::String& xml);
    static std::optional<Song> loadFromFile (const juce::File& file);

    juce::String toXmlString() const;
    bool saveToFile (const juce::File& file) const;

    // Media paths -- sampler sounds, audio clips and picture clips -- which are the
    // only thing in the model that means anything outside the file. Resolving
    // fixes each one up against where the song is being loaded from, and
    // refreshing rewrites the relative half against where it is being saved
    // to; FileRef explains which of the two paths wins and why. loadFromFile
    // and saveToFile call these, and both do nothing at all to a song that
    // references no media.
    void resolveMediaPaths (const juce::File& songFile) const;
    void refreshMediaPaths (const juce::File& songFile) const;

    // Every node that names a file or a voicebank folder: each generator's
    // sounds, then the audio clips, then the picture clips. That order, not
    // the document's, is the one the missing-media list and a bundle's file
    // names follow. A new kind of node that names a file joins here, and
    // every pass over media picks it up.
    void forEachMediaNode (const std::function<void (juce::ValueTree)>&) const;

    // The media nodes -- the ones forEachMediaNode walks, in its order --
    // that name a file which is not on disk. Nothing here can play them, so
    // the app lists them for the user to point at their new home; a node with
    // no file at all is not missing, it is empty.
    std::vector<juce::ValueTree> findMissingMedia() const;

    // Looks through `folder` and everything under it for a file with each
    // missing node's name and points the node at the first one found, through
    // FileRef so the next save stores the relative path as well. Returns how
    // many nodes were relinked. Matching by name alone is deliberate: a
    // project moved with its media into a different layout, or a sample
    // library moved wholesale, keeps its file names and loses everything
    // else, and a wrong same-named file is one Locate... away from right.
    int relinkMissingMedia (const juce::File& folder, juce::UndoManager*) const;

    // The sync knows a placement by its id (ModelProblems requires one).
    // Everything this code writes has an id; a hand-written song
    // is the gap, and loading is the moment to close it. Called by fromXml, so
    // every load path gets it.
    void ensureClipIds() const;

    // Patterns used to live in a fixed A1..D9 grid, and a song saved then
    // carries a `slot` key on each of them. Nothing reads it any more -- the
    // pattern's name is its identity now, and for those songs that name is
    // still the old slot key, which is exactly the label they had. Dropping
    // the property on load keeps it from riding along in every later save.
    // Called by fromXml, so every load path gets it.
    void dropPatternSlots() const;

    // Drops any tempo or time signature change sharing a beat with another,
    // keeping the *last* in document order. That is the one that was in force:
    // getTempoAt and secondsFromBeats both walk the stable-sorted list writing
    // over what they have as they go, so of a pair on one beat the later one
    // is what the song sounded like. Loading therefore leaves the time axis
    // exactly where it was and only drops what nothing could hear.
    //
    // addTempoChange and addTimeSigChange refuse to make such a pair, so
    // nothing this code writes needs it; a hand-edited or merged .carve is the
    // gap. Called by fromXml, so every load path gets it.
    void dropDuplicateChanges() const;

    // Puts every value in the document back inside the range its setter would
    // have clamped it to: note pitches, velocities, starts and lengths,
    // pattern and placement lengths, the song's own tempo and loop range.
    //
    // The setters are where a value the app chooses is held to its range, and
    // that covers everything the app itself can write. A .carve is the other
    // way in, and nothing on that path had ever been past a setter -- so this
    // is the same rule applied at the same boundary dropDuplicateChanges is.
    // Called by fromXml too.
    void clampValues() const;

    // Takes out what names something the song does not have: a send into a
    // return that is gone, an automation lane or a modulator's assignment on
    // an effect that is gone, a group or a sidechain key naming nothing.
    // Every edit now takes these with what they name (removeReturn,
    // removeGroup, removeGenerator, EffectChain::removeEffect), but a song
    // saved before removeReturn did, or before removeEffect did, still
    // carries them -- and model::findModelProblems, which a Debug build
    // asserts on, would stop at every one. Called by fromXml, so every load
    // path gets it; like the passes above, not undoable.
    void dropDanglingReferences() const;

    juce::String getName() const  { return state[ids::name]; }
    // The tempo until the first tempo change, clamped the same way one of
    // those is. The floor on the way out matches TempoChange::getBpm's, and
    // for the same reason: secondsFromBeats divides by whatever comes back, so
    // a song arriving from disk with no tempo at all must not make it
    // infinite.
    double getTempo() const       { return juce::jmax (1.0, (double) state[ids::tempo]); }

    void setName (const juce::String& n, juce::UndoManager* um)  { state.setProperty (ids::name, n, um); }
    void setTempo (double bpm, juce::UndoManager* um)            { state.setProperty (ids::tempo, TempoChange::clampBpm (bpm), um); }

    // How a fader's pan splits a track between the two sides. Linear (each
    // side 1 -/+ pan, so the near side reaches +6dB at the extreme and the
    // total power rises 3dB) is what every song had before the choice
    // existed, so a song without the property keeps it. New songs pan at
    // constant power, unity in the centre: moving the pan moves the image
    // without making the track louder, and a centred track is where it was.
    enum class PanLaw { linear, equalPower };

    PanLaw getPanLaw() const
    {
        return state[ids::panLaw].toString() == equalPowerPanLawName ? PanLaw::equalPower : PanLaw::linear;
    }

    void setPanLaw (PanLaw law, juce::UndoManager* um)
    {
        state.setProperty (ids::panLaw, law == PanLaw::equalPower ? equalPowerPanLawName : linearPanLawName, um);
    }

    static constexpr const char* linearPanLawName = "linear";
    static constexpr const char* equalPowerPanLawName = "equalPower";

    // Which way up the song's video is: 9:16 upright for a phone's
    // short-video feed, which a song's first video track asks for
    // (addGenerator), or 16:9 across. The pictures are laid out in whichever
    // frame it is; the preview and the export both follow.
    //
    // A song with a video track and no property is from when 16:9 went
    // unwritten, and keeps it.
    enum class VideoShape { landscape, portrait };

    VideoShape getVideoShape() const
    {
        if (state.hasProperty (ids::videoShape))
            return state[ids::videoShape].toString() == portraitVideoShapeName ? VideoShape::portrait : VideoShape::landscape;

        return hasVisualGenerator() ? VideoShape::landscape : VideoShape::portrait;
    }

    void setVideoShape (VideoShape shape, juce::UndoManager* um)
    {
        state.setProperty (ids::videoShape, shape == VideoShape::portrait ? portraitVideoShapeName : landscapeVideoShapeName, um);
    }

    static constexpr const char* portraitVideoShapeName = "portrait";
    static constexpr const char* landscapeVideoShapeName = "landscape";

    // Playback loop range in beats, set from the playlist ruler. An empty
    // range means "loop the whole song", which is what playback did before
    // the range existed, so older songs keep their behaviour. Both ends are
    // clamped at zero and ordered, so no drag can leave an inverted range.
    double getLoopStart() const  { return state.getProperty (ids::loopStart, 0.0); }
    double getLoopEnd() const    { return state.getProperty (ids::loopEnd, 0.0); }
    bool hasLoopRange() const    { return getLoopEnd() > getLoopStart(); }

    void setLoopRange (double startBeats, double endBeats, juce::UndoManager*);
    void clearLoopRange (juce::UndoManager*);

    // The LOOP box: whether playing goes round (the range, or without one the
    // whole song). A song that never said goes by whether it has a range, so
    // one arranged to its end plays to its end; a new song says so (see
    // MainComponent::newSong), to go round what is being written.
    //
    // Saved with the song, so it opens the way it was being worked on, but no
    // undo step: it is how the song is listened to, and undoing an edit should
    // not also change that. A range drawn while the box is off takes the "off"
    // back, as an edit (setLoopRange): it is a loop asked for.
    bool isLoopOn() const  { return state.getProperty (ids::loopOn, hasLoopRange()); }
    void setLoopOn (bool);

    // The loop is read straight off the model by the transport, so nothing
    // has to be rebuilt when it changes. Dragging a range on the ruler writes
    // it once per bar crossed, so the difference matters.
    static bool isLoopProperty (const juce::Identifier& property)
    {
        return property == ids::loopStart || property == ids::loopEnd || property == ids::loopOn;
    }

    // Until December 2026 the app had a Pattern mode, which looped one pattern
    // of every generator without any of them on the playlist, and a song kept
    // the mode it was left in. A song left in it with none of its patterns
    // placed would open silent now, so what the mode played is put on the
    // playlist: each generator's first pattern at bar 1, repeated to the
    // longest one's end, with LOOP on. Every song is marked as past this, so
    // one whose clips are deleted later does not get them back.
    //
    // For a song just opened, before anything listens to it; no undo step.
    // Returns whether anything was placed.
    bool leavePatternMode();

    int getNumGenerators() const;
    Generator getGenerator (int index) const;
    std::vector<Generator> getGenerators() const;

    // The ones that make sound (Generator::makesSound), in the same order:
    // the generators with a track in the engine and a strip in the mixer.
    // The engine's generator tracks are these, one each, in this order.
    std::vector<Generator> getSoundingGenerators() const;
    bool hasVisualGenerator() const;
    std::optional<Generator> findGenerator (const juce::String& generatorId) const;

    Generator addGenerator (const juce::String& name, const juce::String& type, juce::UndoManager* um);

    // Takes the generator and everything that would otherwise point at
    // nothing: its clips on the playlist, and any effect sidechained to it.
    // One transaction's worth, so undo brings the lot back.
    void removeGenerator (const Generator&, juce::UndoManager*);

    // A copy of the generator straight after it: its instrument and
    // everything it plays through, its patterns, and its clips on the
    // playlist, laid on the copy's row where the source's lie. Everything
    // that names something inside the generator (a pattern, an effect, a
    // modulator) is given a fresh id and the references to it follow, so
    // the copy shares nothing with the source but what it points outside
    // itself at -- the returns it sends to, its group, a sidechain key.
    // Named "<name> copy", or "copy 2" and on if that is taken.
    Generator duplicateGenerator (const Generator&, juce::UndoManager*);

    // A generator made in another song -- one nothing listens to, so it could
    // be built off the message thread -- appended here whole, as the last.
    // Ids are kept: they are Uuids, so they are new here too, and clips made
    // alongside it in that song can be placed here naming the same patterns.
    Generator adoptGenerator (const Generator& madeElsewhere, juce::UndoManager*);

    // Moves the generator to `index` in the generator order, clamped to it:
    // its row on the playlist, its strip in the mixer, its track in the
    // engine, and -- for a visual sampler -- how far forward its pictures
    // are drawn (the top row in front). Every kind of generator goes
    // anywhere; nothing else in the song names a generator by its place.
    // One undo step. False, changing nothing, when it is already there.
    bool moveGenerator (const Generator&, int index, juce::UndoManager*);

    // The Ducker's trigger (see Effect::duckerType). Only a Kick Designer
    // generator can be one: its notes are its hits, which is what the ducker
    // follows. Not the generator the ducker itself sits on, nor -- for a
    // ducker on a group bus -- one of the group's members, which would be the
    // kick pumping itself. Nor anything at all for the master or the
    // mastering chain, which carry the kick too.
    //
    // The generators a ducker in the chain ownerId names (a generator, a
    // group, a return, empty for the master) may be triggered by, in
    // generator order.
    std::vector<Generator> getDuckerTriggerCandidates (const juce::String& ownerId) const;

    // Sets the trigger, or clears it with an empty id. False, changing
    // nothing, for an effect that is not a Ducker or a generator that the
    // rule above rules out.
    bool setDuckerTrigger (Effect&, const juce::String& generatorId, juce::UndoManager*);

    // The Kick Designer a Ducker follows, or nothing: none chosen, a
    // generator that is gone, or one that has since been made into another
    // instrument -- all of which leave the ducker passing its input through.
    std::optional<Generator> findDuckerTrigger (const Effect&) const;

    Playlist getPlaylist() const;

    // Materialised on first use, like the playlist, so songs written before the
    // master bus existed gain nothing until something touches it.
    MasterBus getMasterBus() const;

    // The chain after the master's effects that only mastering mode plays
    // (see MasteringChain).
    MasteringChain getMasteringChain() const;


    // The group busses, in the order they were made -- which is the order the
    // mixer shows them in and the order their tracks sit in the Edit.
    std::vector<Group> getGroups() const;
    std::optional<Group> findGroup (const juce::String& groupId) const;
    Group addGroup (const juce::String& name, juce::UndoManager*);

    // Takes the group and empties it: every generator it held goes back to
    // feeding the master, in the same transaction, so undo brings the group
    // back with its members still in it.
    void removeGroup (const Group&, juce::UndoManager*);

    // The generators feeding one group, in generator order.
    std::vector<Generator> getGeneratorsInGroup (const juce::String& groupId) const;

    // Every effect chain in the song, whoever owns it: each generator's, each
    // group's, each return's, the master bus's and the mastering chain's. For
    // what has to reach every effect (a reference to something being
    // removed) without listing the owners again at each such place.
    void forEachEffectChain (const std::function<void (EffectChain)>&) const;

    std::vector<Return> getReturns() const;
    std::optional<Return> findReturn (const juce::String& returnId) const;
    Return addReturn (const juce::String& name, juce::UndoManager*);

    // Takes the sends into it with it. A send names its return by id, so one
    // left behind names nothing: the sync has to recognise it and drop it,
    // and the dead node rides along in every save from then on.
    void removeReturn (const Return&, juce::UndoManager*);

    // Where the last placement on the playlist ends, counting both pattern and
    // audio clips. This is what "the whole song" means to the transport, so it
    // has to live here rather than in whichever view happens to need it.
    double getLengthBeats() const;

    // Beats and seconds, at the song's one tempo. Placing an audio file needs
    // this: the file's length only exists in seconds.

    // Tempo and time signature changes, in beat order. Both lists are empty in
    // a song that never changes either, and the getters below fall back to the
    // song's own tempo and to 4/4 -- so nothing written before these existed
    // has to be migrated.
    std::vector<TempoChange> getTempoChanges() const;

    // The change on this beat, if there is one. At most one can be: see
    // addTempoChange.
    std::optional<TempoChange> findTempoChangeAt (double beat) const;

    // One change per beat: two of a kind on one beat would fight over which of
    // them wins, and which won would be decided by nothing the user can see.
    // So a change on a beat that already has one is not made, and the one
    // already there is returned untouched -- the same shape addAutomationLane
    // and addModifier's addAssign use. Callers that mean "set the tempo here"
    // therefore set the bpm on what comes back.
    //
    // The beat is clamped at zero first, so two changes aimed at different
    // positions before the start of the song cannot both pass and then pile up
    // on beat 0.
    TempoChange addTempoChange (double startBeat, double bpm, juce::UndoManager*);
    void removeTempoChange (const TempoChange&, juce::UndoManager*);
    double getTempoAt (double beat) const;

    std::vector<TimeSigChange> getTimeSigChanges() const;
    std::optional<TimeSigChange> findTimeSigChangeAt (double beat) const;
    TimeSigChange addTimeSigChange (double startBeat, TimeSignature, juce::UndoManager*);
    void removeTimeSigChange (const TimeSigChange&, juce::UndoManager*);
    TimeSignature getTimeSigAt (double beat) const;

    // Bars are 0-based here and displayed 1-based, like every other DAW.
    struct BarsAndBeats
    {
        int bar = 0;
        double beat = 0.0;
    };

    BarsAndBeats toBarsAndBeats (double beat) const;
    double beatOfBar (int bar) const;

    // Piecewise across the tempo changes: the only place in the app that turns
    // beats into wall-clock time, so a tempo change lands everywhere at once.
    double beatsFromSeconds (double seconds) const;
    double secondsFromBeats (double beats) const;

    // Whether anything on the playlist plays this pattern. What the pattern
    // picker warns with before it deletes one.
    bool isPatternUsedInPlaylist (const Pattern& pattern) const;

    // Whether any generator's pattern has a note in it. With an empty
    // playlist that is the difference between "nothing has been made" and
    // "the patterns are made but not yet placed", which the export and the
    // bounce explain differently.
    bool hasPatternNotes() const;

    juce::ValueTree state;
};

// Whether two song trees are the same document: what the title's "*" and the
// question before closing are about. A tree the song is back to by undo
// counts as the same even where the bytes differ: an effect chain, a send
// list or an automation list is made on first use without the undo manager
// (so that looking at one is not an edit), and undoing back past the first
// effect leaves an empty <EFFECTS/> that was not there before. A node with
// nothing in it says nothing, so both sides are compared without them.
bool isSameDocument (const juce::ValueTree& a, const juce::ValueTree& b);

} // namespace carve::model

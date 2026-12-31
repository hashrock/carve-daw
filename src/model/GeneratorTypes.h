#pragma once

#include <juce_core/juce_core.h>

#include "voice/LyricText.h"

namespace carve::model
{

// What a generator's playlist row holds, and so how far it reaches: the one
// distinction the playlist, the mixer and the engine sync make between rows.
enum class GeneratorFamily
{
    // Patterns, played by an instrument on a track of its own: a channel
    // strip in the mixer, sound in the export.
    instrument,

    // Files placed on the row, played from a track of its own. No patterns,
    // no instrument.
    audio,

    // Patterns shown as pictures in the Video window. No track, no channel
    // strip, nothing in the audio at all: the video is drawn from the model.
    visual
};

// What a visual row's clips show. A picture clip names a file; the others
// are drawn from what the song holds, on nothing, so whatever is on the rows
// under them shows through.
enum class VisualContent { none, pictures, pianoRoll, spectrum, text, colour, portrait };

// Everything the app asks of a generator type that is not the type itself:
// what each type can do, declared once, here, rather than worked out from a
// list of types at every place that needs to know. A type added to the app
// is a row in this table (GeneratorTypes.cpp), a menu entry (the generator
// menu's table), and -- for one with an instrument -- a row in the engine's
// table of instrument plugins (sync/EngineIds.h). Everything else reads the
// answers from here. docs/DEVELOPMENT.md ("ジェネレーターの型を足す") lists
// the rest a new instrument brings with it: its plugin, its editor.
struct GeneratorTypeInfo
{
    const char* type = "";
    GeneratorFamily family = GeneratorFamily::instrument;

    // What its clips show, for a visual row; none for anything else.
    VisualContent visualContent = VisualContent::none;

    // Laid out as the drum sampler's sixty-four pads, on notes 36..99: the
    // pad grid on its Inst tab, the pads' names down the piano roll's keys.
    bool pads = false;

    // Where the typing keyboard's A key starts: on the kick for anything
    // played like a drum kit, low for a bass, middle C otherwise.
    int typingHomeNote = 60;

    // Its knobs are its instrument plugin's own tree, kept under the
    // generator (Generator::getInternalState) and captured back before a save.
    bool keepsPluginState = false;

    // Its SOUND nodes are played by the engine's sampler plugin.
    bool playsSamplerSounds = false;

    // It plays one file or folder, named by its one SOUND node (an SF2, an
    // SFZ, a voicebank, a break's loop): a second SOUND is a broken song.
    bool playsOneFile = false;

    // Its notes are sung: lyrics on them, and a lyric lane in the roll.
    bool singsLyrics = false;

    // How it reads them, so a part keeps its words when another singer takes
    // it over (singing::refitLyrics). A voicebank may turn out to be an
    // English or a Korean one; that is the bank's to say, not the type's.
    voice::lyrics::Reading lyricReading = voice::lyrics::Reading::voicebank;

    // Which of a pattern's controller curves its instrument reads (see
    // Pattern::Controller). A curve it does not read is not drawn in the roll
    // and not sent.
    bool readsPitchBend = false;
    bool readsModWheel = false;
    bool readsSingDynamics = false;

    // The pitch it sings a part at can be drawn by hand over the notes
    // (Pattern::Controller::singPitch), away from its own (singing::lineVoiceOf).
    bool drawsSungPitch = false;

    // Which of a note's own fields its instrument reads, past pitch, timing
    // and velocity. The piano roll offers the bar or the lane for one only
    // where it is read; the engine's table (sync/EngineIds.h) says which
    // compiler sends it.
    //
    // A note's play mode (Note::PlayMode -- reverse, tape stop, buzz...), and
    // the pitch a buzz plays at.
    bool readsPlayModes = false;

    // How a note is reached (Note::Technique -- hammer-on, slide), and the
    // slide a note can end with.
    bool readsTechniques = false;

    // A slice's own settings: its tune, and a roll (Note::getRetrigger) with
    // the climb along it.
    bool readsSliceSettings = false;

    // How a note is sung (Note::SingParam -- vibrato, portamento and the
    // three timings of its consonant).
    bool readsSingParams = false;

    // What a MIDI file brought in as a song starts each part on
    // (midiio::instrumentFor): the General MIDI programs this type takes,
    // 0-based and inclusive (-1 for none), the drum channel, or every program
    // no row takes. A guess the user can undo with Replace Instrument, so one
    // row each is enough.
    int gmProgramFirst = -1, gmProgramLast = -1;
    bool takesGmDrums = false;
    bool takesOtherGmPrograms = false;

    // Part of the mix: false for a track that is muted there whatever its
    // switch says and never soloed in it (a reference, which its solo plays
    // through the reference player instead). An export's stems and a bounce
    // leave it out.
    bool heardInMix = true;
};

// The row for `type`. A type this build does not know -- a song from a newer
// version -- gets an instrument row with no abilities, which plays nothing
// and offers nothing, rather than a crash or a guess.
const GeneratorTypeInfo& getGeneratorTypeInfo (const juce::String& type);

// The type a MIDI part starts on, from the rows above: the one taking the drum
// channel for drums, else the one whose program range holds `program`, else
// the one taking the rest. `program` is -1 when the file never set one.
const char* generatorTypeForGeneralMidi (int program, bool drums);

} // namespace carve::model

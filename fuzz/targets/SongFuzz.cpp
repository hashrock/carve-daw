// A .carve song file, as Song::loadFromFile reads one: the XML, then
// everything fromXml does to the tree on the way in (ids for clips without
// one, legacy slots dropped, duplicate tempo changes dropped, values clamped).
//
// A load that gets that far is then read the way the app reads a song --
// every generator, pattern, note, controller curve, effect chain and
// placement, the time axis at the places the transport asks it -- and held
// to three things:
//
//   - what clampValues promises: every note, pattern and placement inside
//     the range its setter would have held it to, and finite
//   - a save and a load again give the same document: loading fixes the
//     file up once, and what it fixed up stays fixed
//   - duplicating and removing a generator, then undoing both, leaves the
//     song as it was (those two walk every reference a generator has)
//
// The media paths (resolveMediaPaths) are left out: they ask the disk.

#include <cmath>

#include "FuzzSupport.h"
#include "model/Singing.h"
#include "model/SongModel.h"

using namespace carve;
using namespace carve::model;

namespace
{

// Where on the time axis to ask the song: its start, the ends of what it
// holds, and a few places beyond, including absurd ones.
std::vector<double> probeBeats (const Song& song)
{
    std::vector<double> beats { 0.0, 1.0, 3.5, 1.0e3, 1.0e9, -1.0 };
    beats.push_back (song.getLengthBeats());
    beats.push_back (song.getLoopStart());
    beats.push_back (song.getLoopEnd());

    for (const auto& change : song.getTempoChanges())
        beats.push_back (change.getStartBeat());

    for (const auto& change : song.getTimeSigChanges())
        beats.push_back (change.getStartBeat());

    return beats;
}

void checkNote (const Note& note)
{
    // Only what the file gave: a missing property reads as zero, which is a
    // different question from whether a given one was clamped.
    if (note.state.hasProperty (ids::start))
        CARVE_FUZZ_CHECK (std::isfinite (note.getStart()) && note.getStart() >= 0.0);

    if (note.state.hasProperty (ids::length))
        CARVE_FUZZ_CHECK (std::isfinite (note.getLength()) && note.getLength() >= Note::minLengthBeats);

    if (note.state.hasProperty (ids::pitch))
        CARVE_FUZZ_CHECK (note.getPitch() >= Note::lowestMidiNote && note.getPitch() <= Note::highestMidiNote);

    if (note.state.hasProperty (ids::velocity))
        CARVE_FUZZ_CHECK (note.getVelocity() >= Note::quietestVelocity && note.getVelocity() <= Note::loudestVelocity);

    (void) note.getLyric();
    (void) note.getPlayMode();
    (void) note.getRetrigger();
    (void) note.getBuzzPitch();
    (void) note.isBuzzRamped();
    (void) note.getTune();
    (void) note.getRollDynamics();
    (void) note.getRollStep();
    (void) note.getTechnique();
    (void) note.getSlideLength();
    (void) note.getSlideOut();

    for (int i = 0; i < Note::numSingParams; ++i)
    {
        const auto param = (Note::SingParam) i;
        const auto value = note.getSingParam (param);
        CARVE_FUZZ_CHECK (value >= Note::minSingParam (param) && value <= Note::maxSingParam (param));
    }
}

void readPattern (const Generator& generator, const Pattern& pattern, double msPerBeat)
{
    (void) pattern.getId();
    (void) pattern.getName();

    if (pattern.state.hasProperty (ids::lengthBeats))
        CARVE_FUZZ_CHECK (std::isfinite (pattern.getLengthBeats())
                          && pattern.getLengthBeats() >= Pattern::minLengthBeats);

    const auto notes = pattern.getNotes();
    CARVE_FUZZ_CHECK ((int) notes.size() == pattern.getNumNotes());

    for (const auto& note : notes)
        checkNote (note);

    using Controller = Pattern::Controller;

    for (auto controller : { Controller::pitchBend, Controller::modWheel, Controller::singPitch, Controller::singDynamics })
    {
        (void) generator.readsController (controller);
        (void) pattern.hasControllerPoints (controller);
        (void) pattern.getControllerPoints (controller);

        for (auto beat : { -1.0, 0.0, 0.5, pattern.getLengthBeats(), 1.0e6 })
            (void) pattern.getControllerValue (controller, beat);
    }

    // The singer's line: what the piano roll draws and the UTAU singer and
    // the vocal model sing.
    if (generator.singsLyrics() && notes.size() < 2000)
    {
        const auto style = generator.getVoiceStyle();
        const singing::LineVoice voice { style.vibrato, style.vibratoRate, style.portamento,
                                         style.snap, style.overshoot, style.scoop };
        const auto ordered = singing::inSingingOrder (notes);
        const auto segments = singing::lineSegments (ordered, voice, msPerBeat);
        (void) singing::soundingSpans (ordered);
        (void) singing::polyphonicSpans (ordered);

        for (size_t i = 0; i < ordered.size(); ++i)
            (void) singing::previousLyricOf (ordered, i);

        for (const auto& note : ordered)
        {
            (void) singing::linePitchAt (segments, note.getStart(), msPerBeat, true);
            (void) singing::linePitchAt (segments, note.getStart() + note.getLength() * 0.5, msPerBeat, true);
        }
    }
}

void readEffectChain (const Song& song, const EffectChain& chain)
{
    (void) chain.getState();

    for (const auto& effect : chain.getEffects())
    {
        (void) effect.getId();
        (void) effect.getType();
        (void) effect.isEnabled();
        (void) effect.getSidechainSourceId();
        (void) effect.getPluginDescription();
        (void) effect.getInternalState();
        (void) song.findDuckerTrigger (effect);
    }
}

void readGenerator (const Song& song, const Generator& generator)
{
    (void) generator.getId();
    (void) generator.getName();
    (void) generator.getTypeInfo();
    (void) generator.playsPatterns();
    (void) generator.makesSound();
    (void) generator.hasPads();
    (void) generator.getVolumeDb();
    (void) generator.getPan();
    (void) generator.getGroupId();
    (void) generator.getPluginDescription();
    (void) generator.getPluginState();
    (void) generator.getInternalState();
    (void) generator.getNumInternalStates();
    (void) generator.getVoiceStyle();
    (void) generator.getSoundFontBank();
    (void) generator.getSoundFontProgram();

    if (generator.isBreak())
    {
        (void) generator.getBreakBars();
        (void) generator.getBreakSlices();

        for (auto loopSeconds : { 0.0, 2.0, 1.0e-9, 1.0e9 })
            (void) generator.getBreakBpm (loopSeconds, 4.0);
    }

    for (const auto& sound : generator.getSounds())
    {
        (void) sound.getId();
        (void) sound.getName();
        (void) sound.getRootNote();
        (void) sound.getMinNote();
        (void) sound.getMaxNote();
        (void) sound.getGainDb();
        (void) sound.getStartSeconds();
        (void) sound.getSpanSeconds();
        (void) sound.getPlayedSeconds();
    }

    for (const auto& modifier : generator.getModifiers())
    {
        (void) modifier.getKind();
        (void) modifier.getRate();

        for (const auto& assign : modifier.getAssigns())
        {
            (void) assign.getTarget();
            (void) assign.getAmount();
        }
    }

    for (const auto& lane : generator.getAutomationLanes())
        for (const auto& point : lane.getPoints())
        {
            (void) point.getBeat();
            (void) point.getValue();
            (void) point.getCurve();
        }

    for (const auto& send : generator.getSends())
    {
        (void) send.getGainDb();
        (void) song.findReturn (send.getReturnId());
    }

    readEffectChain (song, generator.getEffectChain());

    const auto msPerBeat = 60000.0 / song.getTempoAt (0.0);
    CARVE_FUZZ_CHECK (std::isfinite (msPerBeat) && msPerBeat > 0.0);

    for (const auto& pattern : generator.getPatterns())
    {
        readPattern (generator, pattern, msPerBeat);
        (void) song.isPatternUsedInPlaylist (pattern);
    }

    (void) generator.makeUniquePatternName ("Pattern");
    (void) song.getDuckerTriggerCandidates (generator.getId());
}

void readSong (const Song& song)
{
    (void) song.getName();
    (void) song.getPanLaw();
    (void) song.getVideoShape();

    CARVE_FUZZ_CHECK (std::isfinite (song.getTempo()) && song.getTempo() >= 1.0);

    if (song.hasLoopRange())
        CARVE_FUZZ_CHECK (song.getLoopStart() >= 0.0 && song.getLoopEnd() > song.getLoopStart());

    for (const auto& generator : song.getGenerators())
        readGenerator (song, generator);

    (void) song.getSoundingGenerators();

    for (const auto& group : song.getGroups())
        (void) song.getGeneratorsInGroup (group.getId());

    for (const auto& ret : song.getReturns())
        (void) ret.getBusNumber();

    (void) song.getMasterBus().getVolumeDb();
    (void) song.getMasteringChain().getState();
    song.forEachEffectChain ([&song] (EffectChain chain) { readEffectChain (song, chain); });

    const auto playlist = song.getPlaylist();

    for (const auto& item : playlist.getItems())
    {
        (void) item.getKind();
        (void) item.getGeneratorId();
        CARVE_FUZZ_CHECK (item.getId().isNotEmpty());   // ensureClipIds

        if (item.state.hasProperty (ids::start))
            CARVE_FUZZ_CHECK (std::isfinite (item.getStart()) && item.getStart() >= 0.0);

        if (const auto length = item.getLengthBeats (song))
            CARVE_FUZZ_CHECK (! std::isnan (*length));

        (void) item.getEndBeats (song);
    }

    for (const auto& clip : playlist.getClips())
    {
        (void) clip.getTranspose();
        (void) clip.getLength (Pattern::defaultLengthBeats);
    }

    for (const auto& clip : playlist.getAudioClips())
    {
        (void) clip.getLengthSeconds();
        (void) clip.getOffsetSeconds();
    }

    for (const auto& clip : playlist.getVisualClips())
        (void) clip.getEnd();

    (void) song.hasPatternNotes();

    // The time axis, where the transport and the rulers ask it.
    for (const auto& change : song.getTempoChanges())
        CARVE_FUZZ_CHECK (song.findTempoChangeAt (change.getStartBeat()).has_value());

    for (const auto beat : probeBeats (song))
    {
        const auto tempo = song.getTempoAt (beat);
        CARVE_FUZZ_CHECK (std::isfinite (tempo) && tempo > 0.0);

        const auto sig = song.getTimeSigAt (beat);
        CARVE_FUZZ_CHECK (sig.getBeatsPerBar() > 0.0);

        (void) song.toBarsAndBeats (beat);
        (void) song.secondsFromBeats (beat);
        (void) song.beatsFromSeconds (beat);
    }

    for (auto bar : { 0, 1, 7, 1000 })
        (void) song.beatOfBar (bar);
}

// Duplicating a generator renames every id inside it and follows every
// reference; removing one takes its clips and any sidechain that names it.
// Undoing both has to land exactly where the song started.
void duplicateRemoveAndUndo (Song song)
{
    const auto generators = song.getGenerators();

    if (generators.empty() || generators.size() > 16)
        return;

    const auto before = song.state.createCopy();
    juce::UndoManager um;

    for (size_t i = 0; i < std::min<size_t> (generators.size(), 3); ++i)
    {
        um.beginNewTransaction();
        auto copy = song.duplicateGenerator (generators[i], &um);
        readGenerator (song, copy);

        um.beginNewTransaction();
        song.removeGenerator (generators[i], &um);
    }

    readSong (song);

    while (um.canUndo())
        um.undo();

    CARVE_FUZZ_CHECK (song.state.isEquivalentTo (before));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    // Song files are small; a megabyte of XML is a mutation running away
    // with itself, not a song, and only slows the search down.
    if (size > 256 * 1024)
        return 0;

    const auto song = Song::fromXml (fuzz::utf8 (data, size));

    if (! song)
        return 0;

    readSong (*song);

    // Saved and loaded again: the same document. fromXml clamps and fixes up
    // whatever a file gives it, so the second load must find nothing to do.
    const auto saved = song->toXmlString();
    const auto reloaded = Song::fromXml (saved);
    CARVE_FUZZ_CHECK (reloaded.has_value());

    if (const auto again = reloaded->toXmlString(); again != saved)
    {
        // The first line the two disagree on, which is what to look at.
        const auto a = juce::StringArray::fromLines (saved), b = juce::StringArray::fromLines (again);

        for (int i = 0; i < juce::jmax (a.size(), b.size()); ++i)
            if (a[i] != b[i])
            {
                std::fprintf (stderr, "saved:    %s\nreloaded: %s\n", a[i].toRawUTF8(), b[i].toRawUTF8());
                break;
            }

        CARVE_FUZZ_CHECK (again == saved);
    }

    duplicateRemoveAndUndo (*song);
    return 0;
}

#include "SongModel.h"
#include "LegacyInstruments.h"

#include "FileWrite.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <type_traits>

#include <juce_audio_formats/juce_audio_formats.h>

namespace carve::model
{

// A plugin's state tree is named "PLUGIN", as tracktion named it; spelled out
// here because the model layer cannot see plugins/PluginIds.h.
static const juce::Identifier te_pluginStateType ("PLUGIN");

// Our limiter's xmlTypeName. Spelled out rather than included, so the model
// stays clear of the plugins: this file already knows effect types as strings
// (that is what the .carve stores), and src/model deliberately does not
// depend on src/plugins.
static const char* limiterEffectType = "carveLimiter";

namespace
{
    juce::String newId()  { return juce::Uuid().toString(); }

    juce::ValueTree getOrCreateChild (juce::ValueTree parent, const juce::Identifier& type)
    {
        auto child = parent.getChildWithName (type);
        if (! child.isValid())
        {
            child = juce::ValueTree (type);
            parent.appendChild (child, nullptr);
        }
        return child;
    }

    template <typename Wrapper>
    std::vector<Wrapper> collectChildren (const juce::ValueTree& parent, const juce::Identifier& type)
    {
        std::vector<Wrapper> result;
        for (const auto& child : parent)
            if (child.hasType (type))
                result.push_back (Wrapper (child));
        return result;
    }

    // The counted-and-indexed half of collectChildren, for the accessors that
    // walk a node without building a vector. Both filter by type on purpose:
    // several of these nodes already hold more than one kind of child (a
    // playlist holds CLIP and AUDIOCLIP), and the ones that do not are only
    // one feature away from it -- an automation lane under a PATTERN would
    // otherwise be counted as a note.
    int countChildren (const juce::ValueTree& parent, const juce::Identifier& type)
    {
        int count = 0;
        for (const auto& child : parent)
            if (child.hasType (type))
                ++count;
        return count;
    }

    // An invalid tree for an index past the end, which the wrappers turn into
    // an object whose getters all return their default -- the same thing
    // ValueTree::getChild does, rather than a new way to fail.
    juce::ValueTree getChildOfType (const juce::ValueTree& parent, const juce::Identifier& type, int index)
    {
        if (index >= 0)
            for (const auto& child : parent)
                if (child.hasType (type) && index-- == 0)
                    return child;

        return {};
    }
} // namespace

//==============================================================================
// Automatic pattern names

juce::String patternStemForGenerator (const juce::String& generatorName)
{
    const auto trimmed = generatorName.trim();

    // Two characters, or all of them if there are fewer. A generator with no
    // name at all still has to number its patterns from something.
    return trimmed.isEmpty() ? juce::String ("Pt") : trimmed.substring (0, 2);
}

juce::String patternStemForCopy (const juce::String& patternName)
{
    const auto trimmed = patternName.trim();

    if (trimmed.isEmpty())
        return "Pt";

    int end = trimmed.length();
    while (end > 0 && juce::CharacterFunctions::isDigit (trimmed[end - 1]))
        --end;

    // All digits ("12"): there is no stem to keep, so it numbers like a
    // nameless pattern rather than coming back as an empty name.
    if (end == 0)
        return "Pt";

    // A name that ended in a number keeps whatever separator it already had,
    // so "Ba1" clones to "Ba2" and "Bass 1" to "Bass 2". One that ended in
    // anything else gains a space, so "Melody" clones to "Melody 2" and not
    // to "Melody2".
    return end < trimmed.length() ? trimmed.substring (0, end)
                                  : trimmed + " ";
}

//==============================================================================
// Pattern

int Pattern::getNumNotes() const
{
    return countChildren (state, ids::NOTE);
}

Note Pattern::getNote (int index) const
{
    return Note (getChildOfType (state, ids::NOTE, index));
}

std::vector<Note> Pattern::getNotes() const
{
    return collectChildren<Note> (state, ids::NOTE);
}

Note Pattern::addNote (double startBeats, double lengthBeats, int pitch, int velocity, juce::UndoManager* um)
{
    // Through the same clamps the setters use: a note that arrives wrong from
    // a MIDI file or a clipboard should be as impossible as one edited wrong.
    juce::ValueTree note (ids::NOTE);
    note.setProperty (ids::start, Note::clampStart (startBeats), nullptr);
    note.setProperty (ids::length, Note::clampLength (lengthBeats), nullptr);
    note.setProperty (ids::pitch, Note::clampPitch (pitch), nullptr);
    note.setProperty (ids::velocity, Note::clampVelocity (velocity), nullptr);
    state.appendChild (note, um);
    return Note (note);
}

void Pattern::removeNote (const Note& note, juce::UndoManager* um)
{
    state.removeChild (note.state, um);
}

void Pattern::clearNotes (juce::UndoManager* um)
{
    // Backwards, because removing a child shuffles everything after it down.
    for (int i = state.getNumChildren(); --i >= 0;)
        if (state.getChild (i).hasType (ids::NOTE))
            state.removeChild (i, um);
}

void Pattern::copyNotesFrom (const Pattern& source, juce::UndoManager* um)
{
    if (source.state == state)
        return;

    clearNotes (um);

    // createCopy rather than the note's four properties: a NOTE that grows a
    // fifth one later should copy without anyone having to remember this.
    for (const auto& note : source.getNotes())
        state.appendChild (note.state.createCopy(), um);
}


//==============================================================================
// Controller curves

namespace
{
    const char* controllerKey (Pattern::Controller controller)
    {
        switch (controller)
        {
            case Pattern::Controller::pitchBend:  return "bend";
            case Pattern::Controller::modWheel:   return "mod";
            case Pattern::Controller::singPitch:  return "pitch";
            case Pattern::Controller::singDynamics:  return "dyn";
        }

        return "mod";
    }

    bool isPointOf (const juce::ValueTree& child, Pattern::Controller controller)
    {
        return child.hasType (ids::CTRL) && child[ids::kind].toString() == controllerKey (controller);
    }
}

std::vector<Pattern::ControllerPoint> Pattern::getControllerPoints (Controller controller) const
{
    std::vector<ControllerPoint> points;

    for (const auto& child : state)
        if (isPointOf (child, controller))
            points.push_back ({ (double) child[ids::beat], clampValue (controller, (float) child[ids::value]) });

    // Kept in order on every write, and sorted here anyway: a hand-edited
    // file is not bound by that.
    std::stable_sort (points.begin(), points.end(),
                      [] (const ControllerPoint& a, const ControllerPoint& b) { return a.beat < b.beat; });
    return points;
}

bool Pattern::hasControllerPoints (Controller controller) const
{
    for (const auto& child : state)
        if (isPointOf (child, controller))
            return true;

    return false;
}

float Pattern::getControllerValue (Controller controller, double beat) const
{
    return valueOn (getControllerPoints (controller), beat);
}

float Pattern::valueOn (const std::vector<ControllerPoint>& points, double beat)
{
    // Every kind rests at 0 before its first point.
    if (points.empty() || beat < points.front().beat)
        return 0.0f;

    // The first point after the beat; the line from the one before it.
    const auto after = std::upper_bound (points.begin(), points.end(), beat,
                                         [] (double b, const ControllerPoint& p) { return b < p.beat; });

    if (after == points.end())
        return points.back().value;

    const auto& a = *(after - 1);
    const auto& b = *after;
    const auto span = b.beat - a.beat;
    const auto t = span > 0.0 ? (float) ((beat - a.beat) / span) : 1.0f;
    return a.value + (b.value - a.value) * t;
}

void Pattern::removeControllerPoints (Controller controller, double from, double to, juce::UndoManager* um)
{
    if (from > to)
        std::swap (from, to);

    for (int i = state.getNumChildren(); --i >= 0;)
    {
        const auto child = state.getChild (i);

        if (isPointOf (child, controller))
            if (const double beat = child[ids::beat]; beat >= from && beat <= to)
                state.removeChild (i, um);
    }
}

void Pattern::replaceControllerPoints (Controller controller, double from, double to,
                                       const std::vector<ControllerPoint>& points, juce::UndoManager* um)
{
    if (from > to)
        std::swap (from, to);

    const auto length = getLengthBeats();
    from = juce::jlimit (0.0, length, from);
    to = juce::jlimit (0.0, length, to);

    removeControllerPoints (controller, from, to, um);

    // Where the search for the next point's place starts. The points almost
    // always arrive in beat order, and then the next one's place is after
    // this one's: searching from there rather than from the top keeps a
    // long curve (a UST import draws thousands of points) from costing the
    // square of its length.
    int searchFrom = 0;
    double previousBeat = -std::numeric_limits<double>::infinity();

    for (const auto& point : points)
    {
        if (point.beat < from || point.beat > to)
            continue;

        juce::ValueTree node (ids::CTRL);
        node.setProperty (ids::kind, controllerKey (controller), nullptr);
        node.setProperty (ids::beat, point.beat, nullptr);
        node.setProperty (ids::value, clampValue (controller, point.value), nullptr);

        if (point.beat < previousBeat)
            searchFrom = 0;

        // In beat order among the curve's points, after the notes' position
        // in the list does not matter: readers pick CTRL children by type.
        int index = state.getNumChildren();

        for (int i = searchFrom; i < state.getNumChildren(); ++i)
        {
            const auto child = state.getChild (i);

            if (isPointOf (child, controller) && (double) child[ids::beat] > point.beat)
            {
                index = i;
                break;
            }
        }

        state.addChild (node, index, um);
        searchFrom = index + 1;
        previousBeat = point.beat;
    }
}

void Pattern::replaceControllerSpan (Controller controller, double from, double to,
                                     const std::vector<ControllerPoint>& points, juce::UndoManager* um)
{
    if (from > to)
        std::swap (from, to);

    constexpr double pin = spanPinBeats;
    const auto existing = getControllerPoints (controller);
    const auto length = getLengthBeats();
    const auto before = from - pin, after = to + pin;

    std::vector<ControllerPoint> withPins;

    if (before >= 0.0)
        withPins.push_back ({ before, valueOn (existing, before) });

    withPins.insert (withPins.end(), points.begin(), points.end());

    if (after <= length)
        withPins.push_back ({ after, valueOn (existing, after) });

    replaceControllerPoints (controller, juce::jmax (0.0, before), juce::jmin (length, after), withPins, um);
}

void Pattern::removeControllerIfResting (Controller controller, juce::UndoManager* um)
{
    const auto points = getControllerPoints (controller);

    if (! points.empty()
         && std::all_of (points.begin(), points.end(), [] (const ControllerPoint& p) { return std::abs (p.value) < 1.0e-4f; }))
        removeControllerPoints (controller, points.front().beat, points.back().beat, um);
}

void Pattern::copyControllersFrom (const Pattern& source, juce::UndoManager* um)
{
    if (source.state == state)
        return;

    for (int i = state.getNumChildren(); --i >= 0;)
        if (state.getChild (i).hasType (ids::CTRL))
            state.removeChild (i, um);

    for (const auto& child : source.state)
        if (child.hasType (ids::CTRL))
            state.appendChild (child.createCopy(), um);
}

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

//==============================================================================
// FileRef

juce::File FileRef::getFile (const juce::ValueTree& state)
{
    const auto path = state[ids::file].toString();

    // juce::File asserts on anything that isn't an absolute path, and a
    // hand-written song (or one whose paths were never resolved) can hold
    // whatever it likes here.
    return juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File();
}

std::function<void (const juce::File&)>& FileRef::onFileReferenced()
{
    static std::function<void (const juce::File&)> callback;
    return callback;
}

std::function<juce::File (const juce::File&)>& FileRef::relocate()
{
    static std::function<juce::File (const juce::File&)> callback;
    return callback;
}

void FileRef::setFile (juce::ValueTree state, const juce::File& file, juce::UndoManager* um)
{
    if (auto& referenced = onFileReferenced())
        referenced (file);

    state.setProperty (ids::file, file.getFullPathName(), um);

    // Stale the moment the file changes; Song::saveToFile writes a fresh one
    // against whichever .carve the song ends up in.
    state.removeProperty (ids::relPath, um);
}

bool FileRef::hasFile (const juce::ValueTree& state)
{
    return state[ids::file].toString().isNotEmpty() || state[ids::relPath].toString().isNotEmpty();
}

juce::String FileRef::getFileName (const juce::ValueTree& state)
{
    // The absolute path when there is one, otherwise the relative one: the
    // name is the same in both, and either may be all a song has.
    auto path = state[ids::file].toString();

    if (path.isEmpty())
        path = state[ids::relPath].toString();

    // Split by hand rather than through juce::File, which asserts on a
    // relative path; a hand-written song can hold either separator.
    return path.fromLastOccurrenceOf ("/", false, false)
               .fromLastOccurrenceOf ("\\", false, false);
}

void FileRef::resolve (juce::ValueTree state, const juce::File& songDirectory)
{
    const auto relative = state[ids::relPath].toString();

    if (relative.isNotEmpty())
        if (const auto resolved = songDirectory.getChildFile (relative); resolved.exists())   // a file, or a voicebank's folder
        {
            state.setProperty (ids::file, resolved.getFullPathName(), nullptr);
            return;
        }

    // Neither place has it: the app may know where it went.
    const auto absolute = getFile (state);

    if (auto& where = relocate(); where != nullptr && absolute != juce::File() && ! absolute.exists())
        if (const auto moved = where (absolute); moved != juce::File() && moved.exists())
            state.setProperty (ids::file, moved.getFullPathName(), nullptr);
}

void FileRef::refresh (juce::ValueTree state, const juce::File& songDirectory)
{
    const auto file = getFile (state);

    if (file == juce::File())
        return;

    state.setProperty (ids::relPath, file.getRelativePathFrom (songDirectory), nullptr);
}

double readAudioFileLengthSeconds (const juce::File& file)
{
    if (! file.existsAsFile())
        return 0.0;

    // Built here rather than kept around: this runs once per file the user
    // drops, and a static one would be a shutdown-ordering problem for no gain.
    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));

    if (reader == nullptr || reader->sampleRate <= 0.0)
        return 0.0;

    return (double) reader->lengthInSamples / reader->sampleRate;
}

//==============================================================================
// SamplerSound

void SamplerSound::setKeyRange (int lowest, int highest, juce::UndoManager* um)
{
    state.setProperty (ids::minNote, juce::jlimit (lowestNote, highestNote, std::min (lowest, highest)), um);
    state.setProperty (ids::maxNote, juce::jlimit (lowestNote, highestNote, std::max (lowest, highest)), um);
}

std::vector<SamplerSound> Generator::getSounds() const
{
    return collectChildren<SamplerSound> (state.getChildWithName (ids::SOUNDS), ids::SOUND);
}

SamplerSound Generator::addSound (const juce::File& file, juce::UndoManager* um)
{
    juce::ValueTree sound (ids::SOUND);
    sound.setProperty (ids::id, newId(), nullptr);
    sound.setProperty (ids::name, file.getFileNameWithoutExtension(), nullptr);

    getOrCreateChild (state, ids::SOUNDS).appendChild (sound, um);

    SamplerSound wrapper (sound);
    wrapper.setFile (file, um);
    return wrapper;
}

void Generator::removeSound (const SamplerSound& sound, juce::UndoManager* um)
{
    state.getChildWithName (ids::SOUNDS).removeChild (sound.state, um);
}

SamplerSound Generator::setSingleSound (const juce::File& file, juce::UndoManager* um)
{
    // Whole-keyboard replacement: it drops every existing sound. That is right
    // for a sampler and catastrophic for a drum kit, where each sound is a pad.
    jassert (! isDrumKit());

    if (isDrumKit())
        return addSound (file, um);

    for (const auto& existing : getSounds())
        removeSound (existing, um);

    return addSound (file, um);
}

juce::File Generator::getSoundFontFile() const
{
    const auto sounds = getSounds();
    return sounds.empty() ? juce::File() : sounds.front().getFile();
}

void Generator::setSoundFontFile (const juce::File& file, juce::UndoManager* um)
{
    setSingleSound (file, um);
}

juce::File Generator::getVoicebankFolder() const
{
    const auto sounds = getSounds();
    return sounds.empty() ? juce::File() : sounds.front().getFile();
}

void Generator::setVoicebankFolder (const juce::File& folder, juce::UndoManager* um)
{
    // setSingleSound names the sound after the file without its extension,
    // which for a folder is its whole name.
    setSingleSound (folder, um);
}

const std::vector<Generator::VoiceStyleField>& Generator::getVoiceStyleFields()
{
    static const std::vector<VoiceStyleField> fields {
        { ids::voiceGender,      -100.0, 100.0, &VoiceStyle::gender },
        { ids::voiceBreath,         0.0, 100.0, &VoiceStyle::breath },
        { ids::voiceBrightness,  -100.0, 100.0, &VoiceStyle::brightness },
        { ids::voiceModulation,     0.0, 100.0, &VoiceStyle::modulation },
        { ids::voiceNormalize,      0.0, 100.0, &VoiceStyle::normalize },
        { ids::voiceGain,         -24.0,  24.0, &VoiceStyle::gain },
        { ids::voiceVibrato,        0.0, 100.0, &VoiceStyle::vibrato },
        { ids::voiceVibratoRate,    3.0,   8.0, &VoiceStyle::vibratoRate },
        { ids::voicePortamento,     0.0, 200.0, &VoiceStyle::portamento },
        { ids::voiceSnap,           0.0, 100.0, &VoiceStyle::snap },
        { ids::voiceOvershoot,      0.0, 100.0, &VoiceStyle::overshoot },
        { ids::voiceScoop,          0.0, 100.0, &VoiceStyle::scoop },
    };

    return fields;
}

Generator::VoiceStyle Generator::getVoiceStyle() const
{
    VoiceStyle style;

    for (const auto& field : getVoiceStyleFields())
        style.*field.member = juce::jlimit (field.low, field.high,
                                            (double) state.getProperty (field.id, style.*field.member));

    return style;
}

void Generator::setVoiceStyleValue (const juce::Identifier& id, double value, juce::UndoManager* um)
{
    const auto& fields = getVoiceStyleFields();
    const auto field = std::find_if (fields.begin(), fields.end(), [&id] (const auto& f) { return f.id == id; });

    if (field == fields.end())
    {
        jassertfalse;
        return;
    }

    const VoiceStyle defaults;
    const auto fallback = defaults.*field->member;
    const auto clamped = juce::jlimit (field->low, field->high, value);

    if (std::abs (clamped - fallback) < 1.0e-9)
        state.removeProperty (id, um);
    else
        state.setProperty (id, clamped, um);
}

int Generator::getSoundFontBank() const
{
    const auto sounds = getSounds();
    return sounds.empty() ? 0 : (int) sounds.front().state.getProperty (ids::bank, 0);
}

int Generator::getSoundFontProgram() const
{
    const auto sounds = getSounds();
    return sounds.empty() ? 0 : (int) sounds.front().state.getProperty (ids::program, 0);
}

void Generator::setSoundFontPreset (int bank, int program, juce::UndoManager* um)
{
    const auto sounds = getSounds();

    // A preset means nothing without a font to look it up in.
    if (sounds.empty())
        return;

    auto node = sounds.front().state;
    node.setProperty (ids::bank, juce::jlimit (0, 128, bank), um);
    node.setProperty (ids::program, juce::jlimit (0, 127, program), um);
}

//==============================================================================
// Break slicer

juce::File Generator::getBreakFile() const
{
    const auto sounds = getSounds();
    return sounds.empty() ? juce::File() : sounds.front().getFile();
}

void Generator::setBreakFile (const juce::File& file, double loopSeconds, double beatsPerBar,
                              juce::UndoManager* um)
{
    setSingleSound (file, um);
    setBreakBars (guessBreakBars (loopSeconds, beatsPerBar, file.getFileNameWithoutExtension()), um);
    divideBreakEvenly (defaultBreakSlices, loopSeconds, um);
}

int Generator::getBreakBars() const
{
    return juce::jlimit (1, 64, (int) state.getProperty (ids::breakBars, 4));
}

void Generator::setBreakBars (int bars, juce::UndoManager* um)
{
    state.setProperty (ids::breakBars, juce::jlimit (1, 64, bars), um);
}

double Generator::getBreakBpm (double loopSeconds, double beatsPerBar) const
{
    if (loopSeconds <= 0.0)
        return 0.0;

    return getBreakBars() * beatsPerBar * 60.0 / loopSeconds;
}

int Generator::guessBreakBars (double loopSeconds, double beatsPerBar, const juce::String& fileName)
{
    if (loopSeconds <= 0.0 || beatsPerBar <= 0.0)
        return 4;

    // The last number in the name that could be a tempo: sample packs put it
    // at the end ("cw_amen05_158"), after a take number that could not be.
    {
        int namedBpm = 0;
        juce::String digits;

        for (auto c : fileName + " ")
        {
            if (juce::CharacterFunctions::isDigit (c))
            {
                digits << juce::String::charToString (c);
                continue;
            }

            if (const int value = digits.getIntValue(); digits.length() <= 3 && value >= 60 && value <= 250)
                namedBpm = value;

            digits.clear();
        }

        if (namedBpm > 0)
        {
            const auto bars = (int) std::lround (loopSeconds * namedBpm / 60.0 / beatsPerBar);

            if (bars >= 1 && bars <= 64)
                return bars;
        }
    }

    // Distance in octaves of tempo, so 70 and 280 are equally far from 140.
    int best = 4;
    double bestDistance = 1.0e9;

    for (int bars : { 1, 2, 4, 8, 16 })
    {
        const auto bpm = bars * beatsPerBar * 60.0 / loopSeconds;
        const auto distance = std::abs (std::log2 (bpm / 140.0));

        if (distance < bestDistance)
        {
            bestDistance = distance;
            best = bars;
        }
    }

    return best;
}

void Generator::setBreakRepitched (bool repitch, juce::UndoManager* um)
{
    if (repitch)
        state.setProperty (ids::breakRepitch, true, um);
    else
        state.removeProperty (ids::breakRepitch, um);
}

std::vector<double> Generator::getBreakSlices() const
{
    std::vector<double> starts;

    for (const auto& slice : state.getChildWithName (ids::SLICES))
        if (slice.hasType (ids::SLICE))
            starts.push_back (juce::jmax (0.0, (double) slice[ids::start]));

    // Kept in order by every edit below; a hand-written file might not be.
    std::sort (starts.begin(), starts.end());
    return starts;
}

void Generator::setBreakSlices (std::vector<double> starts, double loopSeconds, juce::UndoManager* um)
{
    std::sort (starts.begin(), starts.end());

    std::vector<double> kept;

    for (auto start : starts)
    {
        if (start < 0.0 || (loopSeconds > 0.0 && start > loopSeconds - minBreakSliceSeconds))
            continue;

        if (! kept.empty() && start - kept.back() < minBreakSliceSeconds)
            continue;

        kept.push_back (start);

        if ((int) kept.size() >= maxBreakSlices)
            break;
    }

    if (auto existing = state.getChildWithName (ids::SLICES); existing.isValid())
        state.removeChild (existing, um);

    juce::ValueTree slices (ids::SLICES);

    for (auto start : kept)
    {
        juce::ValueTree slice (ids::SLICE);
        slice.setProperty (ids::start, start, nullptr);
        slices.appendChild (slice, nullptr);
    }

    state.appendChild (slices, um);
}

void Generator::divideBreakEvenly (int count, double loopSeconds, juce::UndoManager* um)
{
    count = juce::jlimit (1, maxBreakSlices, count);

    std::vector<double> starts;

    if (loopSeconds > 0.0)
        for (int i = 0; i < count; ++i)
            starts.push_back (loopSeconds * i / count);

    setBreakSlices (std::move (starts), loopSeconds, um);
}

namespace
{
    // The SLICE nodes, in order. setBreakSlices writes them sorted and the
    // edits below keep them so, which is what makes a node's index its
    // slice number.
    std::vector<juce::ValueTree> sliceNodes (const juce::ValueTree& generator)
    {
        std::vector<juce::ValueTree> nodes;

        for (const auto& slice : generator.getChildWithName (ids::SLICES))
            if (slice.hasType (ids::SLICE))
                nodes.push_back (slice);

        std::stable_sort (nodes.begin(), nodes.end(), [] (const juce::ValueTree& a, const juce::ValueTree& b)
        {
            return (double) a[ids::start] < (double) b[ids::start];
        });

        return nodes;
    }

    // Every note of the generator from the first slice's key up, remapped
    // slice by slice. Notes above the last slice move with the slices too,
    // so a note that played nothing still plays nothing: left where it was,
    // a cut added under it would make it a slice. Notes below the first key
    // are below every slice whatever happens to them.
    void remapSliceNotes (Generator& generator, const std::function<int (int)>& newIndexFor,
                          juce::UndoManager* um)
    {
        for (const auto& pattern : generator.getPatterns())
            for (auto note : pattern.getNotes())
            {
                const int index = note.getPitch() - Generator::breakFirstNote;

                if (index < 0)
                    continue;

                if (const int moved = newIndexFor (index); moved != index)
                    note.setPitch (Generator::breakFirstNote + moved, um);
            }
    }
}

void Generator::moveBreakSlice (int index, double start, double loopSeconds, juce::UndoManager* um)
{
    auto nodes = sliceNodes (state);

    if (index < 0 || index >= (int) nodes.size())
        return;

    const double low = index > 0 ? (double) nodes[(size_t) index - 1][ids::start] + minBreakSliceSeconds : 0.0;
    double high = index + 1 < (int) nodes.size() ? (double) nodes[(size_t) index + 1][ids::start] - minBreakSliceSeconds
                                                 : (loopSeconds > 0.0 ? loopSeconds - minBreakSliceSeconds : start);

    if (high < low)
        return;   // no room to move at all

    const auto clamped = juce::jlimit (low, high, start);

    if (std::abs ((double) nodes[(size_t) index][ids::start] - clamped) > 1.0e-9)
        nodes[(size_t) index].setProperty (ids::start, clamped, um);
}

int Generator::insertBreakSlice (double start, double loopSeconds, juce::UndoManager* um)
{
    auto nodes = sliceNodes (state);

    if ((int) nodes.size() >= maxBreakSlices || start < 0.0
         || (loopSeconds > 0.0 && start > loopSeconds - minBreakSliceSeconds))
        return -1;

    // Where it goes, and whether it is far enough from both neighbours.
    int index = 0;

    while (index < (int) nodes.size() && (double) nodes[(size_t) index][ids::start] < start)
        ++index;

    if (index > 0 && start - (double) nodes[(size_t) index - 1][ids::start] < minBreakSliceSeconds)
        return -1;

    if (index < (int) nodes.size() && (double) nodes[(size_t) index][ids::start] - start < minBreakSliceSeconds)
        return -1;

    // Everything from the new slice's number on moves up one.
    remapSliceNotes (*this, [index] (int i) { return i >= index ? i + 1 : i; }, um);

    juce::ValueTree slice (ids::SLICE);
    slice.setProperty (ids::start, start, nullptr);

    auto slices = getOrCreateChild (state, ids::SLICES);
    const int at = nodes.empty() || index >= (int) nodes.size() ? -1 : slices.indexOf (nodes[(size_t) index]);
    slices.addChild (slice, at, um);

    return index;
}

bool Generator::removeBreakSlice (int index, juce::UndoManager* um)
{
    auto nodes = sliceNodes (state);

    if (nodes.size() <= 1 || index < 0 || index >= (int) nodes.size())
        return false;

    remapSliceNotes (*this, [index] (int i)
    {
        if (i > index)
            return i - 1;

        if (i == index)
            return juce::jmax (0, i - 1);

        return i;
    }, um);

    state.getChildWithName (ids::SLICES).removeChild (nodes[(size_t) index], um);
    return true;
}

namespace
{
    struct AsRecordedNote
    {
        double start, length;
        int pitch;
    };

    // What createBreakPattern writes, as plain numbers.
    std::vector<AsRecordedNote> asRecordedNotes (const std::vector<double>& slices, double loopSeconds,
                                                 double loopBeats)
    {
        std::vector<AsRecordedNote> notes;

        if (loopSeconds <= 0.0)
            return notes;

        for (int i = 0; i < (int) slices.size(); ++i)
        {
            const double end = i + 1 < (int) slices.size() ? slices[(size_t) i + 1] : loopSeconds;
            const double startBeat = slices[(size_t) i] / loopSeconds * loopBeats;
            const double lengthBeats = (end - slices[(size_t) i]) / loopSeconds * loopBeats;

            if (startBeat < loopBeats && lengthBeats > 0.0)
                notes.push_back ({ startBeat, lengthBeats, Generator::breakFirstNote + i });
        }

        return notes;
    }
}

Pattern Generator::createBreakPattern (double loopSeconds, double beatsPerBar, juce::UndoManager* um)
{
    auto pattern = createPattern (um, getBreakBars() * beatsPerBar);
    fillBreakAsRecorded (pattern, loopSeconds, beatsPerBar, um);
    return pattern;
}

bool Generator::playsBreakAsRecorded (const Pattern& pattern, double loopSeconds, double beatsPerBar) const
{
    const double loopBeats = getBreakBars() * beatsPerBar;
    const auto wanted = asRecordedNotes (getBreakSlices(), loopSeconds, loopBeats);
    const auto notes = pattern.getNotes();

    if (wanted.empty() || notes.size() != wanted.size()
         || std::abs (pattern.getLengthBeats() - loopBeats) > 1.0e-6)
        return false;

    // Note order is the order they were written in, which for an untouched
    // pattern is slice order; anything else has been edited.
    for (size_t i = 0; i < notes.size(); ++i)
        if (notes[i].getPitch() != wanted[i].pitch
             || std::abs (notes[i].getStart() - Note::clampStart (wanted[i].start)) > 1.0e-6
             || std::abs (notes[i].getLength() - Note::clampLength (wanted[i].length)) > 1.0e-6)
            return false;

    return true;
}

void Generator::fillBreakAsRecorded (Pattern& pattern, double loopSeconds, double beatsPerBar,
                                     juce::UndoManager* um) const
{
    const double loopBeats = getBreakBars() * beatsPerBar;

    pattern.clearNotes (um);
    pattern.setLengthBeats (loopBeats, um);

    for (const auto& note : asRecordedNotes (getBreakSlices(), loopSeconds, loopBeats))
        pattern.addNote (note.start, note.length, note.pitch, 100, um);
}

//==============================================================================
// Effect

void Effect::setPlugin (const juce::PluginDescription& description, juce::UndoManager* um)
{
    if (auto xml = description.createXml())
        state.setProperty (ids::desc, xml->toString(), um);
}

std::optional<juce::PluginDescription> Effect::getPluginDescription() const
{
    if (auto xml = juce::parseXML (state[ids::desc].toString()))
    {
        juce::PluginDescription description;
        if (description.loadFromXml (*xml))
            return description;
    }
    return std::nullopt;
}

juce::ValueTree Effect::getInternalState() const
{
    return state.getChildWithName (te_pluginStateType);
}

void Effect::setInternalState (const juce::ValueTree& pluginState, juce::UndoManager* um)
{
    auto existing = state.getChildWithName (te_pluginStateType);

    // In place when there is one already. The capture before every save comes
    // through here without the undo manager, and swapping the node for a new
    // one would leave any undoable edit made to it acting on the old node.
    if (existing.isValid() && pluginState.isValid())
    {
        if (! existing.isEquivalentTo (pluginState))
            existing.copyPropertiesAndChildrenFrom (pluginState, um);

        return;
    }

    state.removeChild (existing, um);

    if (pluginState.isValid())
        state.appendChild (pluginState.createCopy(), um);
}

//==============================================================================
// EffectChain

juce::ValueTree EffectChain::getState() const
{
    const auto host = via.isNull() ? owner : owner.getChildWithName (via);
    return host.getChildWithName (ids::EFFECTS);
}

std::vector<Effect> EffectChain::getEffects() const
{
    return collectChildren<Effect> (getState(), ids::EFFECT);
}

std::optional<Effect> EffectChain::findEffect (const juce::String& effectId) const
{
    auto found = getState().getChildWithProperty (ids::id, effectId);
    return found.isValid() ? std::optional<Effect> (Effect (found)) : std::nullopt;
}

Effect EffectChain::addEffect (const juce::String& type,
                               const juce::PluginDescription* description,
                               juce::UndoManager* um)
{
    juce::ValueTree effect (ids::EFFECT);
    effect.setProperty (ids::id, newId(), nullptr);
    effect.setProperty (ids::type, type, nullptr);

    juce::ValueTree effects;

    if (via.isNull())
    {
        // Made outside the UndoManager, as it always has been for these
        // owners: undoing the first add leaves an empty EFFECTS behind, which
        // reads exactly like no EFFECTS at all.
        effects = getOrCreateChild (owner, ids::EFFECTS);
    }
    else
    {
        // Each level through the UndoManager, so undoing the first add takes
        // the nodes it made away with it -- the mastering chain's promise
        // that a song which never kept anything in it saves as before.
        auto host = owner.getChildWithName (via);

        if (! host.isValid())
        {
            host = juce::ValueTree (via);
            owner.appendChild (host, um);
        }

        effects = host.getChildWithName (ids::EFFECTS);

        if (! effects.isValid())
        {
            effects = juce::ValueTree (ids::EFFECTS);
            host.appendChild (effects, um);
        }
    }

    effects.appendChild (effect, um);

    Effect wrapper (effect);
    if (description != nullptr)
        wrapper.setPlugin (*description, um);

    return wrapper;
}

void EffectChain::removeEffect (const Effect& effect, juce::UndoManager* um)
{
    // What drives one of its parameters goes with it, in the same
    // transaction: an automation lane or a modulator's assignment names its
    // effect by id, and one left naming nothing drives nothing, shows a lane
    // for a parameter no chain has, and rides along in every save. Undo
    // brings the effect and what drove it back together. Only a generator
    // carries either today; the owner is asked rather than assumed, so a bus
    // given automation later is covered too.
    const auto id = effect.getId();

    if (auto lanes = owner.getChildWithName (ids::AUTOMATION); lanes.isValid())
        for (int i = lanes.getNumChildren(); --i >= 0;)
            if (const auto lane = lanes.getChild (i); lane.hasType (ids::AUTOCURVE) && lane[ids::target].toString() == id)
                lanes.removeChild (i, um);

    for (auto modifier : owner.getChildWithName (ids::MODIFIERS))
        for (int i = modifier.getNumChildren(); --i >= 0;)
            if (const auto assign = modifier.getChild (i); assign.hasType (ids::ASSIGN) && assign[ids::target].toString() == id)
                modifier.removeChild (i, um);

    getState().removeChild (effect.state, um);
}

void EffectChain::moveEffect (const Effect& effect, int newIndex, juce::UndoManager* um)
{
    auto effects = getState();
    const auto from = effects.indexOf (effect.state);

    if (from < 0)
        return;

    effects.moveChild (from, juce::jlimit (0, effects.getNumChildren() - 1, newIndex), um);
}

//==============================================================================
// Generator

int Generator::getNumPatterns() const
{
    return state.getChildWithName (ids::PATTERNS).getNumChildren();
}

Pattern Generator::getPattern (int index) const
{
    return Pattern (state.getChildWithName (ids::PATTERNS).getChild (index));
}

std::vector<Pattern> Generator::getPatterns() const
{
    return collectChildren<Pattern> (state.getChildWithName (ids::PATTERNS), ids::PATTERN);
}

std::optional<Pattern> Generator::findPattern (const juce::String& patternId) const
{
    auto found = state.getChildWithName (ids::PATTERNS)
                      .getChildWithProperty (ids::id, patternId);
    if (! found.isValid())
        return std::nullopt;
    return Pattern (found);
}

juce::String Generator::makeUniquePatternName (const juce::String& stem) const
{
    const auto patterns = getPatterns();

    // Linear in the pattern count squared, and deliberately: a generator holds
    // a handful of patterns, and the first free number is what makes a name
    // predictable -- deleting "Ba2" and asking for another gives "Ba2" back
    // rather than "Ba5".
    for (int number = 1; ; ++number)
    {
        const auto candidate = stem + juce::String (number);

        if (std::none_of (patterns.begin(), patterns.end(),
                          [&] (const Pattern& p) { return p.getName() == candidate; }))
            return candidate;
    }
}

Pattern Generator::createPattern (juce::UndoManager* um, double lengthBeats)
{
    return addPattern (makeUniquePatternName (patternStemForGenerator (getName())),
                       lengthBeats, um);
}

Pattern Generator::duplicatePattern (const Pattern& source, juce::UndoManager* um)
{
    auto patterns = getOrCreateChild (state, ids::PATTERNS);

    // A copy of one of ours goes straight after the original; one from another
    // generator has nothing to sit next to, so it goes on the end.
    const int sourceIndex = patterns.indexOf (source.state);
    const int index = sourceIndex >= 0 ? sourceIndex + 1 : -1;

    auto copy = insertPattern (index, makeUniquePatternName (patternStemForCopy (source.getName())),
                               source.getLengthBeats(), um);
    copy.copyNotesFrom (source, um);
    copy.copyControllersFrom (source, um);
    return copy;
}

Pattern Generator::addPattern (const juce::String& name, double lengthBeats, juce::UndoManager* um)
{
    return insertPattern (-1, name, lengthBeats, um);
}

Pattern Generator::addPatternAfter (const Pattern& previous, const juce::String& name, double lengthBeats,
                                    juce::UndoManager* um)
{
    const int index = state.getChildWithName (ids::PATTERNS).indexOf (previous.state);
    return insertPattern (index >= 0 ? index + 1 : -1, name, lengthBeats, um);
}

Pattern Generator::insertPattern (int index, const juce::String& name, double lengthBeats,
                                  juce::UndoManager* um)
{
    juce::ValueTree pattern (ids::PATTERN);
    pattern.setProperty (ids::id, newId(), nullptr);
    pattern.setProperty (ids::name, name, nullptr);
    pattern.setProperty (ids::lengthBeats, juce::jmax (Pattern::minLengthBeats, lengthBeats), nullptr);
    getOrCreateChild (state, ids::PATTERNS).addChild (pattern, index, um);
    return Pattern (pattern);
}

void Generator::removePattern (const Pattern& pattern, juce::UndoManager* um)
{
    state.getChildWithName (ids::PATTERNS).removeChild (pattern.state, um);
}

void Generator::replaceInstrument (const juce::String& type, const juce::PluginDescription* description,
                                   juce::UndoManager* um)
{
    jassert (canReplaceInstrument() && getGeneratorTypeInfo (type).family == GeneratorFamily::instrument);

    // Not INSTRUMENT: the stored state of a built-in instrument is kept per
    // plugin type (see getInternalState), and the type now set simply reads
    // another one, or none. Taking it out here -- with the undo manager --
    // while the capture before a save puts states in without it is what let
    // an undo bring back a second state for one type beside the first.
    for (const auto& node : { ids::PLUGIN, ids::SOUNDS, ids::SLICES })
        if (auto child = state.getChildWithName (node); child.isValid())
            state.removeChild (child, um);

    for (const auto& field : getVoiceStyleFields())
        state.removeProperty (field.id, um);

    for (const auto& property : { ids::breakBars, ids::breakRepitch })
        state.removeProperty (property, um);

    for (const auto& lane : getAutomationLanes())
        if (lane.getTarget() == AutomationLane::instrumentTarget)
            removeAutomationLane (lane, um);

    for (auto modifier : getModifiers())
        for (auto& assign : modifier.getAssigns())
            if (assign.getTarget() == AutomationLane::instrumentTarget)
                modifier.removeAssign (assign, um);

    state.setProperty (ids::type, type, um);

    if (description != nullptr)
        setPlugin (*description, um);
}

void Generator::setSoloed (bool s)
{
    state.setProperty (ids::solo, s, nullptr);

    if (s && isReference())
        for (auto sibling : state.getParent())
            if (sibling != state && Generator (sibling).isReference())
                sibling.setProperty (ids::solo, false, nullptr);
}

void Generator::setPlugin (const juce::PluginDescription& description, juce::UndoManager* um)
{
    auto plugin = getOrCreateChild (state, ids::PLUGIN);
    if (auto xml = description.createXml())
        plugin.setProperty (ids::desc, xml->toString(), um);
}

std::optional<juce::PluginDescription> Generator::getPluginDescription() const
{
    auto plugin = state.getChildWithName (ids::PLUGIN);
    if (! plugin.isValid())
        return std::nullopt;

    if (auto xml = juce::parseXML (plugin[ids::desc].toString()))
    {
        juce::PluginDescription description;
        if (description.loadFromXml (*xml))
            return description;
    }
    return std::nullopt;
}

void Generator::setPluginState (const juce::String& base64, juce::UndoManager* um)
{
    getOrCreateChild (state, ids::PLUGIN).setProperty (ids::state, base64, um);
}

juce::String Generator::getPluginState() const
{
    return state.getChildWithName (ids::PLUGIN)[ids::state];
}

juce::ValueTree Generator::getInternalState() const
{
    return state.getChildWithName (ids::INSTRUMENT).getChildWithName (te_pluginStateType);
}

juce::ValueTree Generator::getInternalState (const juce::String& pluginTypeName) const
{
    // One per type (see setInternalState); from the end, so a file with two
    // (written before that held) reads the one a capture wrote last.
    for (int i = state.getNumChildren(); --i >= 0;)
        if (auto holder = state.getChild (i); holder.hasType (ids::INSTRUMENT))
            if (auto stored = holder.getChildWithName (te_pluginStateType);
                stored.isValid() && stored[ids::type].toString() == pluginTypeName)
                return stored;

    return {};
}

void Generator::setInternalState (const juce::ValueTree& pluginState, juce::UndoManager* um)
{
    // Called with no undo manager on every save, before an export and around
    // a duplicate or a replace. It used to take the first INSTRUMENT out and
    // append a new one, which the history -- it remembers a child by its
    // index -- did not hear about: undoing a replaced instrument then put the
    // old node back beside the new one, and the next load read whichever came
    // first. So the holder for this type is written in place, and nothing
    // else moves.
    if (! pluginState.isValid())
    {
        for (auto holder = state.getChildWithName (ids::INSTRUMENT); holder.isValid();
             holder = state.getChildWithName (ids::INSTRUMENT))
            state.removeChild (holder, um);

        return;
    }

    if (auto stored = getInternalState (pluginState[ids::type].toString()); stored.isValid())
    {
        if (! stored.isEquivalentTo (pluginState))
            stored.copyPropertiesAndChildrenFrom (pluginState, um);

        return;
    }

    // On the end, where it shifts the index of nothing the history knows.
    juce::ValueTree holder (ids::INSTRUMENT);
    holder.appendChild (pluginState.createCopy(), nullptr);
    state.appendChild (holder, um);
}

void Generator::dropInternalStatesOtherThan (const juce::String& pluginTypeName, juce::UndoManager* um)
{
    const auto keep = getInternalState (pluginTypeName).getParent();

    for (int i = state.getNumChildren(); --i >= 0;)
        if (auto holder = state.getChild (i); holder.hasType (ids::INSTRUMENT) && holder != keep)
            state.removeChild (i, um);
}

int Generator::getNumInternalStates() const
{
    return countChildren (state, ids::INSTRUMENT);
}

//==============================================================================
// Playlist

int Playlist::getNumClips() const
{
    return countChildren (state, ids::CLIP);
}

PlaylistClip Playlist::getClip (int index) const
{
    return PlaylistClip (getChildOfType (state, ids::CLIP, index));
}

std::vector<PlaylistClip> Playlist::getClips() const
{
    return collectChildren<PlaylistClip> (state, ids::CLIP);
}

PlaylistClip Playlist::addClip (const Generator& generator, const Pattern& pattern,
                                double startBeats, juce::UndoManager* um)
{
    return addClip (generator, pattern, startBeats, {}, um);
}

PlaylistClip Playlist::addClip (const Generator& generator, const Pattern& pattern,
                                double startBeats, const ClipPlacement& placement,
                                juce::UndoManager* um)
{
    juce::ValueTree clip (ids::CLIP);
    clip.setProperty (ids::id, newId(), nullptr);
    clip.setProperty (ids::generatorId, generator.getId(), nullptr);
    clip.setProperty (ids::patternId, pattern.getId(), nullptr);
    clip.setProperty (ids::start, PlaylistClip::clampStart (startBeats), nullptr);

    // Through the setters' clamps, and only when the placement has something
    // to say: an absent length and a zero transpose are what a plain clip
    // has, so writing them out unconditionally would put properties into
    // every song that never had them.
    if (placement.length)
        clip.setProperty (ids::length, PlaylistClip::clampLength (*placement.length), nullptr);

    if (placement.transpose != 0)
        clip.setProperty (ids::transpose, PlaylistClip::clampTranspose (placement.transpose), nullptr);

    // The tree is complete before it is attached, so everything listening to
    // the playlist sees the finished placement on its first callback.
    state.appendChild (clip, um);
    return PlaylistClip (clip);
}

void Playlist::removeClip (const PlaylistClip& clip, juce::UndoManager* um)
{
    state.removeChild (clip.state, um);
}

std::vector<AudioClip> Playlist::getAudioClips() const
{
    return collectChildren<AudioClip> (state, ids::AUDIOCLIP);
}

AudioClip Playlist::addAudioClip (const Generator& generator, const juce::File& file,
                                  double startBeats, double lengthSeconds, juce::UndoManager* um)
{
    juce::ValueTree clip (ids::AUDIOCLIP);
    clip.setProperty (ids::id, newId(), nullptr);
    clip.setProperty (ids::generatorId, generator.getId(), nullptr);
    clip.setProperty (ids::start, std::max (0.0, startBeats), nullptr);
    clip.setProperty (ids::length, std::max (AudioClip::minLengthSeconds, lengthSeconds), nullptr);
    state.appendChild (clip, um);

    AudioClip wrapper (clip);
    wrapper.setFile (file, um);
    return wrapper;
}

void Playlist::removeAudioClip (const AudioClip& clip, juce::UndoManager* um)
{
    state.removeChild (clip.state, um);
}

std::vector<VisualClip> Playlist::getVisualClips() const
{
    return collectChildren<VisualClip> (state, ids::VISUALCLIP);
}

VisualClip Playlist::addVisualClip (const Generator& generator, const juce::File& file, double startBeats,
                                    double lengthBeats, juce::UndoManager* um)
{
    juce::ValueTree clip (ids::VISUALCLIP);
    clip.setProperty (ids::id, newId(), nullptr);
    clip.setProperty (ids::generatorId, generator.getId(), nullptr);
    clip.setProperty (ids::start, VisualClip::clampStart (startBeats), nullptr);
    clip.setProperty (ids::length, VisualClip::clampLength (lengthBeats), nullptr);
    FileRef::setFile (clip, file, nullptr);
    state.appendChild (clip, um);
    return VisualClip (clip);
}

void Playlist::removeVisualClip (const VisualClip& clip, juce::UndoManager* um)
{
    state.removeChild (clip.state, um);
}

std::vector<PlaylistItem> Playlist::getItems() const
{
    std::vector<PlaylistItem> items;

    for (const auto& child : state)
        if (PlaylistItem::isPlacement (child))
            items.emplace_back (child);

    return items;
}

void Playlist::removeItem (const PlaylistItem& item, juce::UndoManager* um)
{
    state.removeChild (item.state, um);
}

//==============================================================================
// PlaylistItem

void PlaylistItem::setStart (double beats, juce::UndoManager* um)
{
    switch (getKind())
    {
        case Kind::pattern:  PlaylistClip (state).setStart (beats, um); return;
        case Kind::audio:    AudioClip (state).setStart (beats, um); return;
        case Kind::visual:   VisualClip (state).setStart (beats, um); return;
    }
}

std::optional<double> PlaylistItem::getLengthBeats (const Song& song) const
{
    switch (getKind())
    {
        case Kind::pattern:
        {
            const PlaylistClip clip (state);

            if (auto generator = song.findGenerator (clip.getGeneratorId()))
                if (auto pattern = generator->findPattern (clip.getPatternId()))
                    return clip.getLength (pattern->getLengthBeats());

            return std::nullopt;
        }

        case Kind::audio:
        {
            const AudioClip clip (state);
            return song.beatsFromSeconds (song.secondsFromBeats (clip.getStart()) + clip.getLengthSeconds())
                     - clip.getStart();
        }

        case Kind::visual:
            return VisualClip (state).getLength();
    }

    return std::nullopt;
}

std::optional<double> PlaylistItem::getEndBeats (const Song& song) const
{
    // The audio end straight from the tempo walk rather than start + length,
    // which would round twice.
    if (getKind() == Kind::audio)
    {
        const AudioClip clip (state);
        return song.beatsFromSeconds (song.secondsFromBeats (clip.getStart()) + clip.getLengthSeconds());
    }

    if (const auto length = getLengthBeats (song))
        return getStart() + *length;

    return std::nullopt;
}

//==============================================================================
// Song

Song Song::create (const juce::String& name)
{
    juce::ValueTree tree (ids::SONG);
    tree.setProperty (ids::name, name, nullptr);
    tree.setProperty (ids::tempo, 120.0, nullptr);
    tree.appendChild (juce::ValueTree (ids::GENERATORS), nullptr);
    tree.appendChild (juce::ValueTree (ids::PLAYLIST), nullptr);

    Song song (tree);

    // A limiter on the master, because the alternative is finding out that a
    // mix clipped by hearing the crackle in the render and going looking for
    // it in the parts. It is an ordinary insert -- visible in the mixer's
    // master strip, adjustable, removable -- rather than something welded to
    // the output, and at its defaults it does nothing at all to a mix that
    // never reaches the ceiling. Only new songs get one: adding it to a song
    // that was mixed without it would change how that song sounds.
    song.getMasterBus().getEffectChain().addEffect (limiterEffectType, nullptr, nullptr);

    // Constant-power panning, for the same reason: new songs only.
    song.setPanLaw (Song::PanLaw::equalPower, nullptr);

    return song;
}

namespace
{
    // An element that names one attribute twice. XML says it must not, but
    // JUCE's parser takes it, and ValueTree::fromXml then holds both: every
    // read sees the first, every write (clampValues included) changes the
    // first, and a save writes them out one after the other into a single
    // attribute -- the last one. So the song played with one value and was
    // saved with the other, and the clamping the load did was undone by the
    // save. The first is kept, which is the one the song was read with.
    void dropRepeatedAttributes (juce::XmlElement& element)
    {
        std::vector<std::pair<juce::String, juce::String>> kept;
        bool repeated = false;

        for (int i = 0; i < element.getNumAttributes(); ++i)
        {
            const auto name = element.getAttributeName (i);

            if (std::any_of (kept.begin(), kept.end(), [&name] (const auto& k) { return k.first == name; }))
                repeated = true;
            else
                kept.emplace_back (name, element.getAttributeValue (i));
        }

        if (repeated)
        {
            element.removeAllAttributes();

            for (const auto& [name, value] : kept)
                element.setAttribute (name, value);
        }

        for (auto* child : element.getChildIterator())
            dropRepeatedAttributes (*child);
    }
}

std::optional<Song> Song::fromXml (const juce::String& xml)
{
    auto parsed = juce::parseXML (xml);

    if (parsed == nullptr)
        return std::nullopt;

    dropRepeatedAttributes (*parsed);
    auto tree = juce::ValueTree::fromXml (*parsed);
    if (! tree.isValid() || ! tree.hasType (ids::SONG))
        return std::nullopt;

    Song song (tree);
    song.ensureClipIds();
    song.dropPatternSlots();
    song.dropDuplicateChanges();
    song.clampValues();
    song.dropDanglingReferences();
    upgradeLegacyInstruments (song.state);
    return song;
}

std::optional<Song> Song::loadFromFile (const juce::File& file)
{
    if (! file.existsAsFile())
        return std::nullopt;

    auto song = fromXml (file.loadFileAsString());

    // Not in fromXml: this is the only place that knows where the song lives,
    // which is exactly what a stored relative path is relative to.
    if (song)
        song->resolveMediaPaths (file);

    return song;
}

juce::String Song::toXmlString() const
{
    return state.toXmlString();
}

bool Song::saveToFile (const juce::File& file) const
{
    refreshMediaPaths (file);
    return replaceFileText (file, toXmlString());
}

// Both of these write to the tree from a const method, the way getPlaylist
// already does: the wrapper is a handle onto shared state, and neither is an
// edit the user should be able to undo.
void Song::ensureClipIds() const
{
    // By value: the wrapper is a handle onto shared state, and writing needs a
    // non-const one.
    for (auto item : getPlaylist().getItems())
        if (item.getId().isEmpty())
            item.state.setProperty (ids::id, newId(), nullptr);
}

void Song::dropPatternSlots() const
{
    // "slot" is not a declared id any more, so it is named here as the string
    // it is in the file. Nothing else in the app knows the property exists.
    static const juce::Identifier legacySlot { "slot" };

    for (auto generator : getGenerators())
        for (auto pattern : generator.getPatterns())
            pattern.state.removeProperty (legacySlot, nullptr);
}

void Song::dropDuplicateChanges() const
{
    // Walked backwards and kept last-wins, which is the one the walks in
    // getTempoAt and secondsFromBeats had in force: both write over what they
    // have for every change at or before the beat, so of a pair on one beat
    // the later one is the one that was heard. This therefore drops only what
    // nothing could hear, and a load leaves the time axis where it was.
    auto dropDuplicatesIn = [] (juce::ValueTree parent, const juce::Identifier& type)
    {
        if (! parent.isValid())
            return;

        std::vector<double> kept;

        for (int i = parent.getNumChildren(); --i >= 0;)
        {
            const auto child = parent.getChild (i);

            if (! child.hasType (type))
                continue;

            const auto beat = (double) child.getProperty (ids::start);

            // A change at no beat at all ("8e309" reads as infinity, "nan"
            // as NaN) is never reached and can't be found again to edit or
            // remove -- no beat is the same as infinity or NaN -- so it goes
            // too.
            if (! std::isfinite (beat))
                parent.removeChild (i, nullptr);
            else if (std::any_of (kept.begin(), kept.end(),
                             [beat] (double other) { return isSameBeat (other, beat); }))
                parent.removeChild (i, nullptr);
            else
                kept.push_back (beat);
        }
    };

    dropDuplicatesIn (state.getChildWithName (ids::TEMPOS), ids::TEMPO);
    dropDuplicatesIn (state.getChildWithName (ids::TIMESIGS), ids::TIMESIG);
}

void Song::clampValues() const
{
    // Written straight onto the tree with a null UndoManager, like the two
    // passes above: what a load fixes up is not an edit the user made, and not
    // one they should be able to undo.
    // A value that reads as NaN ("nan" in a hand-edited file) is removed, so
    // the default is read in its place: a clamp passes NaN straight through,
    // and a NaN written back as a double could not even be saved (JUCE casts
    // it to int on the way out, which is undefined behaviour). So is one
    // still infinite after its clamp ("1e309" for a note's start, where only
    // the bottom is clamped): nothing in the song sits at infinity.
    auto clamp = [] (juce::ValueTree node, const juce::Identifier& property, auto clamped)
    {
        if (! node.hasProperty (property))
            return;

        const auto value = node.getProperty (property);

        if (std::isnan ((double) value))
        {
            node.removeProperty (property, nullptr);
            return;
        }

        const auto result = clamped (value);

        if (std::isfinite ((double) result))
            node.setProperty (property, result, nullptr);
        else
            node.removeProperty (property, nullptr);
    };

    for (const auto& generator : getGenerators())
        for (const auto& pattern : generator.getPatterns())
        {
            clamp (pattern.state, ids::lengthBeats,
                   [] (const juce::var& v) { return Pattern::clampLengthBeats (v); });

            for (const auto& note : pattern.getNotes())
            {
                clamp (note.state, ids::start,    [] (const juce::var& v) { return Note::clampStart (v); });
                clamp (note.state, ids::length,   [] (const juce::var& v) { return Note::clampLength (v); });
                clamp (note.state, ids::pitch,    [] (const juce::var& v) { return Note::clampPitch (v); });
                clamp (note.state, ids::velocity, [] (const juce::var& v) { return Note::clampVelocity (v); });
            }
        }

    for (const auto& item : getPlaylist().getItems())
    {
        switch (item.getKind())
        {
            case PlaylistItem::Kind::pattern:
                clamp (item.state, ids::start,  [] (const juce::var& v) { return PlaylistClip::clampStart (v); });
                clamp (item.state, ids::length, [] (const juce::var& v) { return PlaylistClip::clampLength (v); });
                break;

            case PlaylistItem::Kind::visual:
                clamp (item.state, ids::start,  [] (const juce::var& v) { return VisualClip::clampStart (v); });
                clamp (item.state, ids::length, [] (const juce::var& v) { return VisualClip::clampLength (v); });
                break;

            case PlaylistItem::Kind::audio:
                clamp (item.state, ids::start,  [] (const juce::var& v) { return std::max (0.0, (double) v); });
                clamp (item.state, ids::offset, [] (const juce::var& v) { return std::max (0.0, (double) v); });
                clamp (item.state, ids::length,
                       [] (const juce::var& v) { return std::max (AudioClip::minLengthSeconds, (double) v); });
                break;
        }
    }

    clamp (state, ids::tempo, [] (const juce::var& v) { return TempoChange::clampBpm (v); });

    // The tempo changes too, as setBpm would have: a bpm of "1e310" reads as
    // infinity, and an infinitely fast beat takes no time at all.
    for (const auto& change : getTempoChanges())
        clamp (change.state, ids::bpm, [] (const juce::var& v) { return TempoChange::clampBpm (v); });

    // Through the setter, because the loop range is a pair: clamping the two
    // ends one at a time could leave them crossed over.
    // An end at no finite beat ("1e309" reads as infinity) drops the range: a
    // loop that never comes round is no loop, and the transport would turn
    // it into an infinite time.
    if (state.hasProperty (ids::loopStart) || state.hasProperty (ids::loopEnd))
    {
        if (std::isfinite (getLoopStart()) && std::isfinite (getLoopEnd()))
            Song (state).setLoopRange (getLoopStart(), getLoopEnd(), nullptr);
        else
            Song (state).clearLoopRange (nullptr);
    }
}

void Song::dropDanglingReferences() const
{
    std::set<juce::String> generatorIds, groupIds, returnIds;

    for (const auto& generator : getGenerators())
        generatorIds.insert (generator.getId());

    for (const auto& group : getGroups())
        groupIds.insert (group.getId());

    for (const auto& ret : getReturns())
        returnIds.insert (ret.getId());

    // Each list walked from the end, so a removal leaves the rest where the
    // walk expects them.
    auto dropChildren = [] (juce::ValueTree parent, auto&& dangling)
    {
        for (int i = parent.getNumChildren(); --i >= 0;)
            if (dangling (parent.getChild (i)))
                parent.removeChild (i, nullptr);
    };

    for (auto generator : getGenerators())
    {
        if (const auto group = generator.getGroupId(); group.isNotEmpty() && groupIds.count (group) == 0)
            generator.state.removeProperty (ids::groupId, nullptr);

        dropChildren (generator.state.getChildWithName (ids::SENDS), [&returnIds] (const juce::ValueTree& send)
        {
            return send.hasType (ids::SEND) && returnIds.count (send[ids::returnId].toString()) == 0;
        });

        // The same targets the automation resolves (CoreRender): the fader, the pan, the
        // instrument, or an effect in the generator's own chain.
        std::set<juce::String> effects;

        for (const auto& effect : generator.getEffectChain().getEffects())
            effects.insert (effect.getId());

        auto drivesNothing = [&effects] (const juce::ValueTree& node, const juce::Identifier& type)
        {
            if (! node.hasType (type))
                return false;

            const auto target = node[ids::target].toString();
            return target != AutomationLane::volumeTarget && target != AutomationLane::panTarget
                    && target != AutomationLane::instrumentTarget && effects.count (target) == 0;
        };

        dropChildren (generator.state.getChildWithName (ids::AUTOMATION),
                      [&] (const juce::ValueTree& lane) { return drivesNothing (lane, ids::AUTOCURVE); });

        for (auto modifier : generator.state.getChildWithName (ids::MODIFIERS))
            dropChildren (modifier, [&] (const juce::ValueTree& assign) { return drivesNothing (assign, ids::ASSIGN); });
    }

    forEachEffectChain ([&generatorIds] (EffectChain chain)
    {
        for (auto effect : chain.getEffects())
            if (const auto source = effect.getSidechainSourceId(); source.isNotEmpty() && generatorIds.count (source) == 0)
                effect.setSidechainSourceId ({}, nullptr);
    });
}

void Song::forEachMediaNode (const std::function<void (juce::ValueTree)>& visit) const
{
    for (const auto& generator : getGenerators())
        for (const auto& sound : generator.getSounds())
            visit (sound.state);

    for (const auto& clip : getPlaylist().getAudioClips())
        visit (clip.state);

    for (const auto& clip : getPlaylist().getVisualClips())
        visit (clip.state);
}

void Song::resolveMediaPaths (const juce::File& songFile) const
{
    const auto directory = songFile.getParentDirectory();
    forEachMediaNode ([&directory] (juce::ValueTree node) { FileRef::resolve (node, directory); });
}

void Song::refreshMediaPaths (const juce::File& songFile) const
{
    const auto directory = songFile.getParentDirectory();
    forEachMediaNode ([&directory] (juce::ValueTree node) { FileRef::refresh (node, directory); });
}

std::vector<juce::ValueTree> Song::findMissingMedia() const
{
    std::vector<juce::ValueTree> missing;

    forEachMediaNode ([&missing] (const juce::ValueTree& node)
    {
        // A voicebank is a folder; everything else names a file.
        if (const auto file = FileRef::getFile (node);
            FileRef::hasFile (node) && ! file.existsAsFile() && ! file.isDirectory())
            missing.push_back (node);
    });

    return missing;
}

int Song::relinkMissingMedia (const juce::File& folder, juce::UndoManager* um) const
{
    const auto missing = findMissingMedia();

    if (missing.empty() || ! folder.isDirectory())
        return 0;

    // One walk of the folder for every name rather than one walk per name:
    // a sample library is large, and a song can be missing dozens of files.
    std::map<juce::String, juce::File> found;
    size_t stillToFind = 0;

    for (const auto& node : missing)
        if (found.emplace (FileRef::getFileName (node), juce::File()).second)
            ++stillToFind;

    // Folders too: a voicebank is one.
    for (const auto& entry : juce::RangedDirectoryIterator (folder, true, "*", juce::File::findFilesAndDirectories))
    {
        if (stillToFind == 0)
            break;

        const auto file = entry.getFile();
        auto it = found.find (file.getFileName());

        if (it != found.end() && it->second == juce::File())
        {
            it->second = file;
            --stillToFind;
        }
    }

    int relinked = 0;

    // By value: the wrapper is a handle onto shared state, and setFile needs
    // a non-const tree.
    for (auto node : missing)
    {
        const auto it = found.find (FileRef::getFileName (node));

        if (it == found.end() || it->second == juce::File())
            continue;

        FileRef::setFile (node, it->second, um);
        ++relinked;
    }

    return relinked;
}

namespace
{
    const juce::String patternModeName ("pattern"), songModeName ("song");
}

std::optional<bool> Song::getSavedPatternMode() const
{
    const auto value = state[ids::transportMode].toString();

    if (value == patternModeName)
        return true;

    if (value == songModeName)
        return false;

    return std::nullopt;   // absent, or a name a later version wrote
}

void Song::setSavedPatternMode (bool patternMode)
{
    state.setProperty (ids::transportMode, patternMode ? patternModeName : songModeName, nullptr);
}

void Song::setLoopRange (double startBeats, double endBeats, juce::UndoManager* um)
{
    // Normalise so a right-to-left drag on the ruler still gives a valid range.
    // Both ends are clamped, not just the start: clamping one of a pair that
    // both sit before the song would leave the range inverted.
    const auto start = std::max (0.0, std::min (startBeats, endBeats));
    const auto end = std::max (0.0, std::max (startBeats, endBeats));

    state.setProperty (ids::loopStart, start, um);
    state.setProperty (ids::loopEnd, end, um);
}

void Song::clearLoopRange (juce::UndoManager* um)
{
    state.removeProperty (ids::loopStart, um);
    state.removeProperty (ids::loopEnd, um);
}

int Song::getNumGenerators() const
{
    return state.getChildWithName (ids::GENERATORS).getNumChildren();
}

Generator Song::getGenerator (int index) const
{
    return Generator (state.getChildWithName (ids::GENERATORS).getChild (index));
}

std::vector<Generator> Song::getGenerators() const
{
    return collectChildren<Generator> (state.getChildWithName (ids::GENERATORS), ids::GENERATOR);
}

std::vector<Generator> Song::getSoundingGenerators() const
{
    auto generators = getGenerators();
    generators.erase (std::remove_if (generators.begin(), generators.end(),
                                      [] (const Generator& g) { return ! g.makesSound(); }),
                      generators.end());
    return generators;
}

std::optional<Generator> Song::findGenerator (const juce::String& generatorId) const
{
    auto found = state.getChildWithName (ids::GENERATORS)
                      .getChildWithProperty (ids::id, generatorId);
    if (! found.isValid())
        return std::nullopt;
    return Generator (found);
}

Generator Song::addGenerator (const juce::String& name, const juce::String& type, juce::UndoManager* um)
{
    juce::ValueTree generator (ids::GENERATOR);
    generator.setProperty (ids::id, newId(), nullptr);
    generator.setProperty (ids::name, name, nullptr);
    generator.setProperty (ids::type, type, nullptr);

    // An audio generator plays files off the playlist, so it never has
    // patterns; giving it an empty PATTERNS node would only invite a view to
    // offer a pattern grid for a row that can't play one.
    if (getGeneratorTypeInfo (type).family != GeneratorFamily::audio)
        generator.appendChild (juce::ValueTree (ids::PATTERNS), nullptr);

    getOrCreateChild (state, ids::GENERATORS).appendChild (generator, um);
    return Generator (generator);
}

void Song::removeGenerator (const Generator& generator, juce::UndoManager* um)
{
    const auto id = generator.getId();
    auto playlist = getPlaylist();

    for (const auto& item : playlist.getItems())
        if (item.getGeneratorId() == id)
            playlist.removeItem (item, um);

    // A compressor keyed from this generator, or a ducker triggered by it,
    // would keep naming it; the sync rebuilds sidechains from these ids, so a
    // stale one is a broken bus. Every chain, not only the ones whose effects
    // offer a picker today: a ducker can sit on a group, a return or the
    // master, and a song written by a later version must not be left naming a
    // generator that is gone.
    forEachEffectChain ([&id, um] (EffectChain chain)
    {
        for (auto effect : chain.getEffects())
            if (effect.getSidechainSourceId() == id)
                effect.setSidechainSourceId ({}, um);
    });

    state.getChildWithName (ids::GENERATORS).removeChild (generator.state, um);
}

bool Song::moveGenerator (const Generator& generator, int index, juce::UndoManager* um)
{
    auto generators = state.getChildWithName (ids::GENERATORS);
    const int from = generators.indexOf (generator.state);

    if (from < 0)
        return false;

    const int to = juce::jlimit (0, generators.getNumChildren() - 1, index);

    if (to == from)
        return false;

    generators.moveChild (from, to, um);
    return true;
}

void Song::forEachEffectChain (const std::function<void (EffectChain)>& visit) const
{
    for (const auto& generator : getGenerators())
        visit (generator.getEffectChain());

    for (const auto& group : getGroups())
        visit (group.getEffectChain());

    for (const auto& ret : getReturns())
        visit (ret.getEffectChain());

    // Read without materialising: getMasterBus makes the MASTER node on first
    // use, and a walk must not change the song. (MASTERING lives under it and
    // reads as empty until something is added.)
    if (state.getChildWithName (ids::MASTER).isValid())
    {
        visit (getMasterBus().getEffectChain());
        visit (getMasteringChain().getEffectChain());
    }
}

namespace
{
    // The chain an effect sits in, by its owner's kind and id.
    struct EffectOwner
    {
        juce::Identifier kind;   // GENERATOR, GROUP, RETURN, MASTER, MASTERING
        juce::String id;
    };

    EffectOwner ownerOf (const juce::ValueTree& effect)
    {
        const auto owner = effect.getParent().getParent();
        return { owner.getType(), owner[ids::id].toString() };
    }
} // namespace

std::vector<Generator> Song::getDuckerTriggerCandidates (const juce::String& ownerId) const
{
    std::vector<Generator> result;

    // The master and the mastering chain carry the kick itself.
    if (ownerId.isEmpty() || ownerId == MasteringChain::ownerId)
        return result;

    const auto group = findGroup (ownerId);

    for (const auto& generator : getGenerators())
    {
        if (generator.getType() != Generator::gabberKickType || generator.getId() == ownerId)
            continue;

        if (group && generator.getGroupId() == group->getId())
            continue;

        result.push_back (generator);
    }

    return result;
}

bool Song::setDuckerTrigger (Effect& effect, const juce::String& generatorId, juce::UndoManager* um)
{
    if (! effect.isDucker())
        return false;

    if (generatorId.isEmpty())
    {
        effect.setSidechainSourceId ({}, um);
        return true;
    }

    const auto owner = ownerOf (effect.state);
    const auto candidates = getDuckerTriggerCandidates (owner.id);

    if (std::none_of (candidates.begin(), candidates.end(),
                      [&generatorId] (const Generator& g) { return g.getId() == generatorId; }))
        return false;

    effect.setSidechainSourceId (generatorId, um);
    return true;
}

std::optional<Generator> Song::findDuckerTrigger (const Effect& effect) const
{
    if (! effect.isDucker())
        return std::nullopt;

    const auto id = effect.getSidechainSourceId();

    if (id.isEmpty())
        return std::nullopt;

    // Checked again rather than trusted: the file may be older than a
    // replaced instrument, or written by hand.
    for (const auto& candidate : getDuckerTriggerCandidates (ownerOf (effect.state).id))
        if (candidate.getId() == id)
            return candidate;

    return std::nullopt;
}

Generator Song::adoptGenerator (const Generator& madeElsewhere, juce::UndoManager* um)
{
    jassert (! findGenerator (madeElsewhere.getId()));

    auto copy = madeElsewhere.state.createCopy();
    getOrCreateChild (state, ids::GENERATORS).appendChild (copy, um);
    return Generator (copy);
}

Generator Song::duplicateGenerator (const Generator& source, juce::UndoManager* um)
{
    const auto sourceId = source.getId();
    auto copy = source.state.createCopy();
    copy.setProperty (ids::id, newId(), nullptr);

    // The name: "Bass copy", and on from "Bass copy 2" if that is taken.
    {
        const auto generators = getGenerators();
        auto taken = [&generators] (const juce::String& name)
        {
            return std::any_of (generators.begin(), generators.end(),
                                [&name] (const Generator& g) { return g.getName() == name; });
        };

        const auto stem = source.getName() + " copy";
        auto name = stem;

        for (int number = 2; taken (name); ++number)
            name = stem + " " + juce::String (number);

        copy.setProperty (ids::name, name, nullptr);
    }

    // A reference's solo is the A/B switch between the mix and one
    // reference (setSoloed keeps it to one), so the copy of the soloed one
    // comes in unsoloed rather than playing over it.
    if (source.isReference())
        copy.removeProperty (ids::solo, nullptr);

    // Fresh ids for everything inside, remembering old -> new so the
    // references among them can follow.
    std::map<juce::String, juce::String> renamed;

    std::function<void (juce::ValueTree)> renew = [&] (juce::ValueTree node)
    {
        if (node.hasType (ids::PATTERN) || node.hasType (ids::EFFECT)
             || node.hasType (ids::MODIFIER) || node.hasType (ids::SOUND))
        {
            if (const auto old = node[ids::id].toString(); old.isNotEmpty())
            {
                const auto fresh = newId();
                renamed[old] = fresh;
                node.setProperty (ids::id, fresh, nullptr);
            }
        }

        for (auto child : node)
            renew (child);
    };

    renew (copy);

    // What points at those: an automation lane or a modulator's assignment
    // on one of the effects, and a compressor keyed from the generator itself.
    std::function<void (juce::ValueTree)> repoint = [&] (juce::ValueTree node)
    {
        if (node.hasType (ids::AUTOCURVE) || node.hasType (ids::ASSIGN))
            if (auto found = renamed.find (node[ids::target].toString()); found != renamed.end())
                node.setProperty (ids::target, found->second, nullptr);

        if (node.hasType (ids::EFFECT))
            for (const auto& source : { ids::sidechainSource, ids::duckSource })
                if (node[source].toString() == sourceId)
                    node.setProperty (source, copy[ids::id], nullptr);

        for (auto child : node)
            repoint (child);
    };

    repoint (copy);

    auto generators = state.getChildWithName (ids::GENERATORS);
    generators.addChild (copy, generators.indexOf (source.state) + 1, um);
    Generator duplicate (copy);

    // The playlist, copied onto the new row: the same placements, playing
    // the copies of the patterns they played.
    // A row holds one kind of placement -- its generator's family decides
    // which -- so walking them in document order puts the copies down in the
    // same order a walk kind by kind would.
    auto playlist = getPlaylist();

    for (const auto& item : playlist.getItems())
    {
        if (item.getGeneratorId() != sourceId)
            continue;

        switch (item.getKind())
        {
            case PlaylistItem::Kind::pattern:
            {
                // Rebuilt rather than copied, to play the copy of its pattern.
                const PlaylistClip clip (item.state);

                if (auto found = renamed.find (clip.getPatternId()); found != renamed.end())
                    if (auto pattern = duplicate.findPattern (found->second))
                        playlist.addClip (duplicate, *pattern, clip.getStart(), ClipPlacement::of (clip), um);

                break;
            }

            // A file placement says nothing that points into the generator,
            // so the copy is the node itself on the new row.
            case PlaylistItem::Kind::audio:
            case PlaylistItem::Kind::visual:
            {
                auto placed = item.state.createCopy();
                placed.setProperty (ids::id, newId(), nullptr);
                placed.setProperty (ids::generatorId, duplicate.getId(), nullptr);
                playlist.state.appendChild (placed, um);
                break;
            }
        }
    }

    return duplicate;
}

Playlist Song::getPlaylist() const
{
    return Playlist (getOrCreateChild (state, ids::PLAYLIST));
}

double Song::getLengthBeats() const
{
    double length = 0.0;

    for (const auto& item : getPlaylist().getItems())
        if (const auto end = item.getEndBeats (*this))
            length = std::max (length, *end);

    return length;
}

bool Song::isPatternUsedInPlaylist (const Pattern& pattern) const
{
    const auto patternId = pattern.getId();

    for (const auto& clip : getPlaylist().getClips())
        if (clip.getPatternId() == patternId)
            return true;

    return false;
}

bool Song::hasPatternNotes() const
{
    for (const auto& generator : getGenerators())
        for (const auto& pattern : generator.getPatterns())
            if (! pattern.isEmpty())
                return true;

    return false;
}

//==============================================================================
MasterBus Song::getMasterBus() const
{
    return MasterBus (getOrCreateChild (state, ids::MASTER));
}

MasteringChain Song::getMasteringChain() const
{
    return MasteringChain (getOrCreateChild (state, ids::MASTER));
}

//==============================================================================
// Modifiers

std::vector<ModifierAssign> GenModifier::getAssigns() const
{
    return collectChildren<ModifierAssign> (state, ids::ASSIGN);
}

ModifierAssign GenModifier::addAssign (const juce::String& target, const juce::String& param,
                                       juce::UndoManager* um)
{
    for (const auto& existing : getAssigns())
        if (existing.getTarget() == target && existing.getParam() == param)
            return existing;

    juce::ValueTree assign (ids::ASSIGN);
    assign.setProperty (ids::target, target, nullptr);

    if (param.isNotEmpty())
        assign.setProperty (ids::param, param, nullptr);

    state.appendChild (assign, um);
    return ModifierAssign (assign);
}

void GenModifier::removeAssign (const ModifierAssign& assign, juce::UndoManager* um)
{
    state.removeChild (assign.state, um);
}

std::vector<GenModifier> Generator::getModifiers() const
{
    return collectChildren<GenModifier> (state.getChildWithName (ids::MODIFIERS), ids::MODIFIER);
}

std::optional<GenModifier> Generator::findModifier (const juce::String& modifierId) const
{
    auto found = state.getChildWithName (ids::MODIFIERS).getChildWithProperty (ids::id, modifierId);
    return found.isValid() ? std::optional<GenModifier> (GenModifier (found)) : std::nullopt;
}

GenModifier Generator::addModifier (const juce::String& kind, juce::UndoManager* um)
{
    juce::ValueTree modifier (ids::MODIFIER);
    modifier.setProperty (ids::id, newId(), nullptr);
    modifier.setProperty (ids::kind, kind, nullptr);
    getOrCreateChild (state, ids::MODIFIERS).appendChild (modifier, um);
    return GenModifier (modifier);
}

void Generator::removeModifier (const GenModifier& modifier, juce::UndoManager* um)
{
    state.getChildWithName (ids::MODIFIERS).removeChild (modifier.state, um);
}

//==============================================================================
// Automation

int AutomationLane::getNumPoints() const
{
    return countChildren (state, ids::PT);
}

std::vector<AutomationPoint> AutomationLane::getPoints() const
{
    auto result = collectChildren<AutomationPoint> (state, ids::PT);

    // Beat order is what every consumer assumes; the tree keeps insertion order.
    std::sort (result.begin(), result.end(),
               [] (const AutomationPoint& a, const AutomationPoint& b) { return a.getBeat() < b.getBeat(); });

    return result;
}

AutomationPoint AutomationLane::addPoint (double beat, float value, juce::UndoManager* um)
{
    juce::ValueTree point (ids::PT);
    state.appendChild (point, um);

    AutomationPoint wrapper (point);
    wrapper.setBeat (beat, um);
    wrapper.setValue (value, um);
    return wrapper;
}

void AutomationLane::removePoint (const AutomationPoint& point, juce::UndoManager* um)
{
    state.removeChild (point.state, um);
}

std::vector<AutomationLane> Generator::getAutomationLanes() const
{
    return collectChildren<AutomationLane> (state.getChildWithName (ids::AUTOMATION), ids::AUTOCURVE);
}

std::optional<AutomationLane> Generator::findAutomationLane (const juce::String& target,
                                                             const juce::String& param) const
{
    for (const auto& lane : getAutomationLanes())
        if (lane.getTarget() == target && lane.getParam() == param)
            return lane;

    return std::nullopt;
}

AutomationLane Generator::addAutomationLane (const juce::String& target,
                                             const juce::String& param, juce::UndoManager* um)
{
    if (auto existing = findAutomationLane (target, param))
        return *existing;

    juce::ValueTree lane (ids::AUTOCURVE);
    lane.setProperty (ids::target, target, nullptr);

    if (param.isNotEmpty())
        lane.setProperty (ids::param, param, nullptr);

    getOrCreateChild (state, ids::AUTOMATION).appendChild (lane, um);
    return AutomationLane (lane);
}

void Generator::removeAutomationLane (const AutomationLane& lane, juce::UndoManager* um)
{
    state.getChildWithName (ids::AUTOMATION).removeChild (lane.state, um);
}

//==============================================================================
// Sends and returns

std::vector<Send> Generator::getSends() const
{
    return collectChildren<Send> (state.getChildWithName (ids::SENDS), ids::SEND);
}

std::optional<Send> Generator::findSend (const juce::String& returnId) const
{
    auto found = state.getChildWithName (ids::SENDS)
                      .getChildWithProperty (ids::returnId, returnId);
    return found.isValid() ? std::optional<Send> (Send (found)) : std::nullopt;
}

Send Generator::setSendGain (const juce::String& returnId, float gainDb, juce::UndoManager* um)
{
    if (auto existing = findSend (returnId))
    {
        existing->setGainDb (gainDb, um);
        return *existing;
    }

    juce::ValueTree send (ids::SEND);
    send.setProperty (ids::returnId, returnId, nullptr);
    getOrCreateChild (state, ids::SENDS).appendChild (send, um);

    Send wrapper (send);
    wrapper.setGainDb (gainDb, um);
    return wrapper;
}

void Generator::removeSend (const juce::String& returnId, juce::UndoManager* um)
{
    if (auto existing = findSend (returnId))
        state.getChildWithName (ids::SENDS).removeChild (existing->state, um);
}

//==============================================================================
// Groups

std::vector<Group> Song::getGroups() const
{
    return collectChildren<Group> (state.getChildWithName (ids::GROUPS), ids::GROUP);
}

std::optional<Group> Song::findGroup (const juce::String& groupId) const
{
    auto found = state.getChildWithName (ids::GROUPS).getChildWithProperty (ids::id, groupId);
    return found.isValid() ? std::optional<Group> (Group (found)) : std::nullopt;
}

Group Song::addGroup (const juce::String& name, juce::UndoManager* um)
{
    juce::ValueTree group (ids::GROUP);
    group.setProperty (ids::id, newId(), nullptr);
    group.setProperty (ids::name, name, nullptr);
    getOrCreateChild (state, ids::GROUPS).appendChild (group, um);
    return Group (group);
}

void Song::removeGroup (const Group& group, juce::UndoManager* um)
{
    // Members first and in the same transaction: a generator left naming a
    // group that is gone would be routed to nothing, and one press of undo
    // has to bring both halves back together.
    const auto groupId = group.getId();

    for (auto generator : getGenerators())
        if (generator.getGroupId() == groupId)
            generator.setGroupId ({}, um);

    state.getChildWithName (ids::GROUPS).removeChild (group.state, um);
}

std::vector<Generator> Song::getGeneratorsInGroup (const juce::String& groupId) const
{
    std::vector<Generator> members;

    if (groupId.isEmpty())
        return members;

    for (const auto& generator : getGenerators())
        if (generator.getGroupId() == groupId)
            members.push_back (generator);

    return members;
}

std::vector<Return> Song::getReturns() const
{
    return collectChildren<Return> (state.getChildWithName (ids::RETURNS), ids::RETURN);
}

std::optional<Return> Song::findReturn (const juce::String& returnId) const
{
    auto found = state.getChildWithName (ids::RETURNS).getChildWithProperty (ids::id, returnId);
    return found.isValid() ? std::optional<Return> (Return (found)) : std::nullopt;
}

Return Song::addReturn (const juce::String& name, juce::UndoManager* um)
{
    // The lowest unused positive bus number, persisted: AuxSend and AuxReturn
    // find each other by it, so it must not shuffle between loads.
    int bus = 1;

    for (bool taken = true; taken; )
    {
        taken = false;

        for (const auto& existing : getReturns())
            if (existing.getBusNumber() == bus)
            {
                taken = true;
                ++bus;
                break;
            }
    }

    juce::ValueTree ret (ids::RETURN);
    ret.setProperty (ids::id, newId(), nullptr);
    ret.setProperty (ids::name, name, nullptr);
    ret.setProperty (ids::busNumber, bus, nullptr);
    getOrCreateChild (state, ids::RETURNS).appendChild (ret, um);
    return Return (ret);
}

void Song::removeReturn (const Return& ret, juce::UndoManager* um)
{
    // In the same transaction, so one press of undo brings the return and
    // everything that fed it back together.
    const auto returnId = ret.getId();

    for (auto generator : getGenerators())
        generator.removeSend (returnId, um);

    state.getChildWithName (ids::RETURNS).removeChild (ret.state, um);
}

//==============================================================================
// Tempo and time signature

namespace
{
    template <typename Change>
    std::vector<Change> collectSorted (const juce::ValueTree& parent, const juce::Identifier& type)
    {
        auto result = collectChildren<Change> (parent, type);

        // Beat order is what every walk below assumes; the tree keeps whatever
        // order things were added in.
        //
        // Stable, so that if two changes ever do share a beat -- which nothing
        // this code writes can produce, but a tree assembled in memory could,
        // before dropDuplicateChanges gets to it -- document order decides
        // which is in force, rather than whichever the sort happened to leave
        // last. That is what makes "the load keeps the one that was in force"
        // mean anything. It costs a temporary buffer per call, which these
        // lists are far too short for anyone to notice.
        std::stable_sort (result.begin(), result.end(),
                          [] (const Change& a, const Change& b)
                          { return a.getStartBeat() < b.getStartBeat(); });

        return result;
    }

    // Whether a sibling of `change` already sits on `beat`. What stops a drag
    // from stacking one change on another; the two setStartBeat methods share
    // it because a tempo change and a signature change live in their own
    // lists, so a beat is only occupied by a change of the same kind.
    bool beatTakenBySibling (const juce::ValueTree& change, double beat)
    {
        const auto parent = change.getParent();

        if (! parent.isValid())
            return false;

        for (const auto& sibling : parent)
            if (sibling != change && sibling.hasType (change.getType())
                 && isSameBeat ((double) sibling.getProperty (ids::start), beat))
                return true;

        return false;
    }

    // The shared body of TempoChange::setStartBeat and TimeSigChange's.
    void moveChangeTo (juce::ValueTree change, double beat, juce::UndoManager* um)
    {
        const auto target = juce::jmax (0.0, beat);

        if (! beatTakenBySibling (change, target))
            change.setProperty (ids::start, target, um);
    }

    // The change of this kind sitting on this beat. Walks the children rather
    // than collectSorted's vector: this is a point query, order means nothing
    // to it, and it runs on the marker drag path once per mouse move.
    template <typename Change>
    std::optional<Change> findChangeAt (const juce::ValueTree& parent,
                                        const juce::Identifier& type, double beat)
    {
        for (const auto& child : parent)
            if (child.hasType (type) && isSameBeat ((double) child.getProperty (ids::start), beat))
                return Change (child);

        return std::nullopt;
    }

    // A change node, built before it is appended -- the way every other add in
    // this file works: one undoable action instead of three, and the node is
    // never briefly in the list without the beat it belongs on. The payload is
    // whatever the kind of change carries.
    template <typename Change, typename WritePayload>
    Change appendChange (juce::ValueTree parent, const juce::Identifier& type,
                         double beat, WritePayload&& writePayload, juce::UndoManager* um)
    {
        juce::ValueTree change (type);
        change.setProperty (ids::start, beat, nullptr);
        writePayload (change);
        parent.appendChild (change, um);
        return Change (change);
    }
} // namespace

void TempoChange::setStartBeat (double beat, juce::UndoManager* um)
{
    moveChangeTo (state, beat, um);
}

void TimeSigChange::setStartBeat (double beat, juce::UndoManager* um)
{
    moveChangeTo (state, beat, um);
}

std::vector<TempoChange> Song::getTempoChanges() const
{
    return collectSorted<TempoChange> (state.getChildWithName (ids::TEMPOS), ids::TEMPO);
}

std::optional<TempoChange> Song::findTempoChangeAt (double beat) const
{
    return findChangeAt<TempoChange> (state.getChildWithName (ids::TEMPOS), ids::TEMPO, beat);
}

TempoChange Song::addTempoChange (double startBeat, double bpm, juce::UndoManager* um)
{
    // Clamped before the lookup, not after: setStartBeat clamps too, so a beat
    // before the song would otherwise be looked up where it was asked for and
    // written where it lands.
    const auto beat = juce::jmax (0.0, startBeat);

    if (auto existing = findTempoChangeAt (beat))
        return *existing;

    return appendChange<TempoChange> (getOrCreateChild (state, ids::TEMPOS), ids::TEMPO, beat,
                                      [bpm] (juce::ValueTree& change)
                                      {
                                          change.setProperty (ids::bpm, TempoChange::clampBpm (bpm),
                                                              nullptr);
                                      },
                                      um);
}

void Song::removeTempoChange (const TempoChange& change, juce::UndoManager* um)
{
    state.getChildWithName (ids::TEMPOS).removeChild (change.state, um);
}

double Song::getTempoAt (double beat) const
{
    double bpm = getTempo();

    for (const auto& change : getTempoChanges())
    {
        if (change.getStartBeat() > beat)
            break;

        bpm = change.getBpm();
    }

    return bpm;
}

std::vector<TimeSigChange> Song::getTimeSigChanges() const
{
    return collectSorted<TimeSigChange> (state.getChildWithName (ids::TIMESIGS), ids::TIMESIG);
}

std::optional<TimeSigChange> Song::findTimeSigChangeAt (double beat) const
{
    return findChangeAt<TimeSigChange> (state.getChildWithName (ids::TIMESIGS), ids::TIMESIG, beat);
}

TimeSigChange Song::addTimeSigChange (double startBeat, TimeSignature sig, juce::UndoManager* um)
{
    const auto beat = juce::jmax (0.0, startBeat);

    if (auto existing = findTimeSigChangeAt (beat))
        return *existing;

    return appendChange<TimeSigChange> (getOrCreateChild (state, ids::TIMESIGS), ids::TIMESIG, beat,
                                        [sig] (juce::ValueTree& change)
                                        {
                                            change.setProperty (ids::numerator, juce::jmax (1, sig.numerator), nullptr);
                                            change.setProperty (ids::denominator, juce::jmax (1, sig.denominator), nullptr);
                                        },
                                        um);
}

void Song::removeTimeSigChange (const TimeSigChange& change, juce::UndoManager* um)
{
    state.getChildWithName (ids::TIMESIGS).removeChild (change.state, um);
}

TimeSignature Song::getTimeSigAt (double beat) const
{
    TimeSignature sig;

    for (const auto& change : getTimeSigChanges())
    {
        if (change.getStartBeat() > beat)
            break;

        sig = change.getSignature();
    }

    return sig;
}

double Song::secondsFromBeats (double beats) const
{
    if (beats <= 0.0)
        return 0.0;

    // getTempo and getBpm both floor what they return, so nothing below has to
    // guard against dividing by zero.
    double seconds = 0.0, cursor = 0.0, bpm = getTempo();

    for (const auto& change : getTempoChanges())
    {
        const auto at = change.getStartBeat();

        if (at >= beats)
            break;

        if (at > cursor)
        {
            seconds += (at - cursor) * 60.0 / bpm;
            cursor = at;
        }

        bpm = change.getBpm();
    }

    return seconds + (beats - cursor) * 60.0 / bpm;
}

double Song::beatsFromSeconds (double seconds) const
{
    if (seconds <= 0.0)
        return 0.0;

    double elapsed = 0.0, cursor = 0.0, bpm = getTempo();

    for (const auto& change : getTempoChanges())
    {
        const auto at = change.getStartBeat();

        if (at > cursor)
        {
            const auto span = (at - cursor) * 60.0 / bpm;

            // The answer falls inside this stretch of constant tempo.
            if (elapsed + span >= seconds)
                return cursor + (seconds - elapsed) * bpm / 60.0;

            elapsed += span;
            cursor = at;
        }

        bpm = change.getBpm();
    }

    return cursor + (seconds - elapsed) * bpm / 60.0;
}

namespace
{
    // A count of bars, as the int the rulers and the bar numbers take. A song
    // can arrive with a beat no ruler reaches (a loop start of 2e11 beats in
    // a hand-written .carve), and casting that many bars to an int was
    // undefined behaviour; held to a billion bars, far past any song, it is
    // just a very large bar number.
    int toBarCount (double bars)
    {
        constexpr double most = 1.0e9;
        return (int) juce::jlimit (-most, most, std::isnan (bars) ? 0.0 : bars);
    }
}

Song::BarsAndBeats Song::toBarsAndBeats (double beat) const
{
    // A tolerance, because a bar line computed by division lands a hair either
    // side of the beat a clip was snapped to.
    constexpr double tolerance = 1.0e-9;

    int bar = 0;
    double cursor = 0.0;
    TimeSignature sig;

    for (const auto& change : getTimeSigChanges())
    {
        const auto at = change.getStartBeat();

        if (at > beat)
            break;

        if (at > cursor)
        {
            // ceil, not floor: a change that lands mid-bar cuts that bar short
            // rather than being swallowed by it, which is what every DAW does
            // and what keeps this agreeing with beatOfBar.
            bar = toBarCount ((double) bar + std::ceil ((at - cursor) / sig.getBeatsPerBar() - tolerance));
            cursor = at;
        }

        sig = change.getSignature();
    }

    const auto into = beat - cursor;
    const auto barsIn = std::floor (into / sig.getBeatsPerBar() + tolerance);

    return { toBarCount ((double) bar + barsIn), into - barsIn * sig.getBeatsPerBar() };
}

double Song::beatOfBar (int bar) const
{
    constexpr double tolerance = 1.0e-9;

    int barCursor = 0;
    double cursor = 0.0;
    TimeSignature sig;

    for (const auto& change : getTimeSigChanges())
    {
        const auto at = change.getStartBeat();

        // Matches toBarsAndBeats: a short bar before the change still counts.
        const auto barsUntil = toBarCount (std::ceil ((at - cursor) / sig.getBeatsPerBar() - tolerance));

        if ((double) barCursor + barsUntil > bar)
            break;

        barCursor += barsUntil;
        cursor = at;
        sig = change.getSignature();
    }

    return cursor + (bar - barCursor) * sig.getBeatsPerBar();
}

//==============================================================================
namespace
{
    bool saysNothing (const juce::ValueTree& node)
    {
        if (node.getNumProperties() > 0)
            return false;

        for (const auto& child : node)
            if (! saysNothing (child))
                return false;

        return true;
    }
}

bool isSameDocument (const juce::ValueTree& a, const juce::ValueTree& b)
{
    if (a.getType() != b.getType())
        return false;

    // Same names and values, in any order (NamedValueSet's own comparison).
    if (a.getNumProperties() != b.getNumProperties())
        return false;

    for (int i = 0; i < a.getNumProperties(); ++i)
    {
        const auto name = a.getPropertyName (i);

        if (! b.hasProperty (name) || a[name] != b[name])
            return false;
    }

    // Children in order, skipping the empty ones on either side.
    int i = 0, j = 0;

    for (;;)
    {
        while (i < a.getNumChildren() && saysNothing (a.getChild (i)))
            ++i;

        while (j < b.getNumChildren() && saysNothing (b.getChild (j)))
            ++j;

        if (i == a.getNumChildren() || j == b.getNumChildren())
            return i == a.getNumChildren() && j == b.getNumChildren();

        if (! isSameDocument (a.getChild (i++), b.getChild (j++)))
            return false;
    }
}

} // namespace carve::model

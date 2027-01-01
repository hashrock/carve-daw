// A generator's own state: its sounds (sampler, SoundFont, voicebank), its
// patterns, its instrument and that instrument's saved state, and the
// modifiers, automation lanes and sends hung off it.

#include "SingerSwap.h"
#include "SongModel.h"
#include "SongTree.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace carve::model
{

using namespace songtree;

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

juce::File Generator::getSfzFile() const
{
    const auto sounds = getSounds();
    return sounds.empty() ? juce::File() : sounds.front().getFile();
}

void Generator::setSfzFile (const juce::File& file, juce::UndoManager* um)
{
    // Another instrument's controllers mean something else: where the last
    // one's were set goes with it (the player's "cc76" and the like). The
    // knobs any instrument has stay.
    if (file != getSfzFile())
        for (auto holder : state)
            if (auto knobs = holder.getChildWithName (te_pluginStateType); holder.hasType (ids::INSTRUMENT) && knobs.isValid())
                for (int i = knobs.getNumProperties(); --i >= 0;)
                    if (const auto name = knobs.getPropertyName (i);
                        name.toString().startsWith ("cc") && name.toString().substring (2).containsOnly ("0123456789"))
                        knobs.removeProperty (name, um);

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

void Generator::setVoiceColour (const juce::String& name, juce::UndoManager* um)
{
    if (name.isEmpty())
        state.removeProperty (ids::voiceColour, um);
    else
        state.setProperty (ids::voiceColour, name, um);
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

    // The old singer's line, for a pitch drawn against it. A pattern is at no
    // place in the song: at its opening tempo, as the piano roll draws it.
    const auto song = state.getParent().getParent();
    const auto msPerBeat = 60000.0 / (song.hasType (ids::SONG) ? juce::jmax (1.0, Song (song).getTempoAt (0.0)) : 120.0);
    const auto lineWas = singing::lineVoiceOf (*this);
    std::vector<std::vector<singing::LineSegment>> linesWere;

    if (lineWas)
        for (const auto& pattern : getPatterns())
            linesWere.push_back (singing::lineSegments (singing::inSingingOrder (pattern.getNotes()), *lineWas, msPerBeat));

    if (const auto& from = getTypeInfo(); from.singsLyrics)
        if (const auto& to = getGeneratorTypeInfo (type); to.singsLyrics)
            for (const auto& pattern : getPatterns())
                singing::refitLyrics (pattern, from.lyricReading, to.lyricReading, um);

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

    for (const auto& property : { ids::voiceColour, ids::breakBars, ids::breakRepitch })
        state.removeProperty (property, um);

    for (const auto& lane : getAutomationLanes())
        if (lane.getTarget() == AutomationLane::instrumentTarget)
            removeAutomationLane (lane, um);

    for (auto modifier : getModifiers())
        for (auto& assign : modifier.getAssigns())
            if (assign.getTarget() == AutomationLane::instrumentTarget)
                modifier.removeAssign (assign, um);

    state.setProperty (ids::type, type, um);

    // From one modelled singer to the other the line is made alike, and the
    // words are still the last one's.
    if (const auto line = singing::lineVoiceOf (*this); lineWas && line && ! (lineWas->modelled && line->modelled))
        for (size_t i = 0; i < linesWere.size(); ++i)
            singing::refitDrawnPitch (getPatterns()[i], linesWere[i], *line, msPerBeat, um);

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

    // Beat order is what every consumer assumes; the tree keeps insertion order,
    // and so do two points on one beat (a step).
    std::stable_sort (result.begin(), result.end(),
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

} // namespace carve::model

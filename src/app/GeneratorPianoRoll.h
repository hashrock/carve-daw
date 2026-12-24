#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "EditorHost.h"
#include "PatternPicker.h"
#include "PianoRollWindow.h"
#include "model/SongModel.h"

namespace carve::voice { class Voicebank; }

namespace carve::app
{

// The piano roll as a generator's patterns are edited in it: the pattern
// picker at the head of its toolbar, and the lyrics, the lanes and the rows'
// names set up for the generator. Shown by the generator's window and, on a
// phone, by the main one (PhoneLayout.h).
class GeneratorPianoRoll : public PianoRollContent
{
public:
    // The pattern picker reports its gestures to host, which must outlive
    // this.
    GeneratorPianoRoll (juce::UndoManager&, EditorHost& host);

    // The whole retarget: the picker's list and the roll's pattern.
    void setGenerator (const std::optional<model::Generator>& generator,
                       std::optional<model::Pattern> newPattern);

    // The dynamic state: the picker's list and selection, and what the roll
    // reads from the generator. Cheap, so it is safe to call on every model
    // refresh.
    void setCompact (bool) override;

    void refresh (const std::optional<model::Generator>& generator,
                  const juce::String& selectedPatternId);

private:
    // The same, with the pronouncing dictionary handed to voice::vocal when
    // it is an English bank: what its words are read with, in the roll as
    // by the singer.
    std::shared_ptr<const voice::Voicebank> voicebankWithDictionary (const juce::File& folder);

    // The voicebank in a folder, parsed again only when the folder changes.
    std::shared_ptr<const voice::Voicebank> voicebankAt (const juce::File& folder);

    // What the roll marks silent notes by: the generator's voicebank, read
    // from the model's folder rather than from the plugin, which only has it
    // once the sync after a change has run. Parsed again only when the folder
    // changes.
    PianoRollComponent::LyricCheck lyricCheckFor (const std::optional<model::Generator>& generator);

    // Which rows of the roll are sounds, for the two generators whose notes
    // are not pitches. Rebuilt on every refresh, so a sample dropped on a pad
    // names its lane straight away.
    static std::map<int, PianoRollComponent::DrumRow>
        buildDrumMap (const std::optional<model::Generator>& generator);

    juce::File checkedVoicebankFolder;
    std::shared_ptr<const voice::Voicebank> checkedVoicebank;
    PatternPicker patternPicker;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GeneratorPianoRoll)
};

} // namespace carve::app

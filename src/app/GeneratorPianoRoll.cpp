#include "GeneratorPianoRoll.h"

#include "PhoneLayout.h"
#include "TouchUi.h"

#include "DrumPadGrid.h"
#include "plugins/InstrumentData.h"
#include "plugins/InstrumentTargets.h"
#include "plugins/LiveShared.h"
#include "voice/Arpasing.h"
#include "voice/Korean.h"
#include "voice/VocalScore.h"

namespace carve::app
{

GeneratorPianoRoll::GeneratorPianoRoll (juce::UndoManager& um, EditorHost& host)
    : PianoRollContent (um)
{
    // The roll only reports gestures; the host stays the selection and
    // model-edit authority, and its refresh comes back around through
    // refresh to restock the picker.
    patternPicker.onPatternPicked = [&host] (const juce::String& patternId) { host.selectPattern (patternId); };
    patternPicker.onNewPattern = [&host] { host.createPattern(); };
    patternPicker.onClonePattern = [&host] { host.clonePattern(); };
    patternPicker.onPatternMenu = [this, &host] (juce::Rectangle<int> screenArea)
    {
        host.showPatternMenu (screenArea, [this] (juce::PopupMenu& menu)
        {
            if (isTouchUi)
                menu.addItem (TRANS ("Length..."), [safe = juce::Component::SafePointer (this)]
                {
                    if (safe != nullptr)
                        safe->showLengthPanel();
                });

            addTransposeMenu (menu);
        });
    };

    setToolbarLead (&patternPicker, PatternPicker::preferredWidth);
}

void GeneratorPianoRoll::setGenerator (const std::optional<model::Generator>& generator,
                                       std::optional<model::Pattern> newPattern)
{
    refresh (generator, newPattern ? newPattern->getId() : juce::String());

    // The modelled English singer's sounds under the roll, timed with its
    // Speed knob as it stands when the band paints.
    if (generator && generator->isEnglishVocalModel())
        setModelledPhonemes ([singer = std::make_shared<plugins::VocalModelTarget> (plugins::PluginRef {
                                              plugins::LiveShared::instrumentKey (generator->getId()),
                                              generator->getInternalState (plugins::VocalModelTarget::xmlTypeName) })]
        {
            PhonemeBand::ModelledVoice voice;
            voice.speed = singer->speed->getCurrentValue();
            return std::optional<PhonemeBand::ModelledVoice> (voice);
        });
    else
        setModelledPhonemes (nullptr);

    setPattern (std::move (newPattern));
}

void GeneratorPianoRoll::setCompact (bool shouldBeCompact)
{
    if (shouldBeCompact)
        patternPicker.setListGap (PhoneLayout::gap);

    PianoRollContent::setCompact (shouldBeCompact);
}

void GeneratorPianoRoll::refresh (const std::optional<model::Generator>& generator,
                     const juce::String& selectedPatternId)
{
    patternPicker.setFromGenerator (generator, selectedPatternId);
    setDrumMap (buildDrumMap (generator));
    setShowsLyrics (generator && generator->singsLyrics());
    // A singer on an English (ARPAsing) bank reads lyrics as words too, and
    // one on a Korean bank as Hangul.
    const auto bank = generator && generator->isUtau() ? voicebankWithDictionary (generator->getVoicebankFolder()) : nullptr;
    const auto englishBank = bank != nullptr && bank->isArpasing();
    const auto koreanBank = bank != nullptr && bank->isKoreanCvvc();
    setLyricReading (generator && (generator->isEnglishVocalModel() || englishBank) ? voice::lyrics::Reading::english
                                 : koreanBank                                  ? voice::lyrics::Reading::korean
                                 : generator && generator->isVocalModel()      ? voice::lyrics::Reading::modelled
                                                                                : voice::lyrics::Reading::voicebank);
    setShowsPlayModes (generator && generator->readsPlayModes());
    setShowsTechniques (generator && generator->readsTechniques());
    setLaneKinds (generator ? lanes::kindsFor (*generator) : std::vector<lanes::Kind> { lanes::Kind::velocity });
    setLyricCheck (lyricCheckFor (generator));

    // The phoneme band reads the same voicebank, through the cache below,
    // as it paints: a bank loaded while the window is open shows at once.
    if (generator && generator->isUtau())
        setPhonemeBank ([this, singer = *generator]
        {
            return voicebankAt (singer.getVoicebankFolder());
        },
        [singer = *generator] { return singer.getVoiceColour(); });
    else
        setPhonemeBank (nullptr);

    // Read as the roll paints, so the line follows the Inst tab's knobs.
    if (generator && generator->getTypeInfo().drawsSungPitch)
        setSingingVoice ([singer = *generator] { return model::singing::lineVoiceOf (singer); });
    else
        setSingingVoice (nullptr);
}

std::shared_ptr<const voice::Voicebank> GeneratorPianoRoll::voicebankWithDictionary (const juce::File& folder)
{
    auto bank = voicebankAt (folder);

    if (bank != nullptr && bank->isArpasing())
        plugins::useEnglishDictionary();

    return bank;
}

std::shared_ptr<const voice::Voicebank> GeneratorPianoRoll::voicebankAt (const juce::File& folder)
{
    if (folder != checkedVoicebankFolder)
    {
        checkedVoicebankFolder = folder;
        juce::String error;
        checkedVoicebank = folder.isDirectory() ? voice::Voicebank::loadShared (folder, error) : nullptr;
    }

    return checkedVoicebank;
}

PianoRollComponent::LyricCheck GeneratorPianoRoll::lyricCheckFor (const std::optional<model::Generator>& generator)
{
    // The modelled singer sings whatever reads as kana or romaji; its
    // English self, whatever reads as words, ARPAbet or "+".
    if (generator && generator->isVocalModel())
        return [english = generator->isEnglishVocalModel()] (const juce::String& lyric, const juce::String&, const model::Note&)
        {
            // A note with no lyric arrives as the default, which the
            // English singer sings as its own "ah".
            if (english && lyric == model::Note::getDefaultLyric())
                return true;

            const auto text = lyric.trim().toStdString();
            return ! (english ? voice::vocal::parseEnglish (text) : voice::vocal::parseLyrics (text)).empty();
        };

    if (! generator || ! generator->isUtau())
        return {};

    const auto bank = voicebankWithDictionary (generator->getVoicebankFolder());

    // An English bank's words: whatever the dictionary has, or "+".
    if (bank != nullptr && bank->isArpasing())
        return [] (const juce::String& lyric, const juce::String&, const model::Note&)
        {
            return voice::arpasing::sings (lyric == model::Note::getDefaultLyric() ? juce::String() : lyric);
        };

    if (bank != nullptr && bank->isKoreanCvvc())
        return [bank, singer = *generator] (const juce::String& lyric, const juce::String&, const model::Note& note)
        {
            return voice::korean::sings (*bank, lyric, note.getPitch(), model::singing::colourOf (*bank, note, singer.getVoiceColour()));
        };

    return [bank, singer = *generator] (const juce::String& lyric, const juce::String& previousLyric, const model::Note& note)
    {
        return bank != nullptr
            && bank->resolve (lyric, previousLyric, note.getPitch(),
                              model::singing::colourOf (*bank, note, singer.getVoiceColour())) != nullptr;
    };
}

std::map<int, PianoRollComponent::DrumRow>
    GeneratorPianoRoll::buildDrumMap (const std::optional<model::Generator>& generator)
{
    std::map<int, PianoRollComponent::DrumRow> map;

    if (! generator)
        return map;

    if (generator->isDrumSynth())
    {
        // Fixed circuits at fixed notes, all of them always there.
        using Drum = plugins::DrumSynthTarget::Drum;

        for (int i = 0; i < plugins::DrumSynthTarget::numDrums; ++i)
        {
            const auto drum = (Drum) i;
            map[plugins::DrumSynthTarget::getNoteForDrum (drum)] =
                { plugins::DrumSynthTarget::getDrumName (drum), true };
        }
    }
    else if (generator->isAcousticDrums())
    {
        // Every drum at every note it answers to.
        for (const auto& pad : plugins::AcousticDrumsTarget::getPads())
            for (auto note : pad.notes)
                if (note > 0)
                    map[note] = { pad.name, true };
    }
    else if (generator->isBreak())
    {
        // A lane per slice, numbered as the editor numbers them.
        const auto slices = generator->getBreakSlices();

        for (int i = 0; i < (int) slices.size(); ++i)
            map[model::Generator::breakFirstNote + i] = { "Slice " + juce::String (i + 1), true };
    }
    else if (generator->hasPads())
    {
        // Sixteen pads, some of them empty: a lane with no sample in it is
        // still worth naming, because it is where a sample would go.
        for (int pad = 0; pad < drumkit::numPads; ++pad)
        {
            const auto sound = drumkit::findSoundForPad (*generator, pad);
            map[drumkit::getNoteForPad (pad)] =
                { sound ? sound->getName() : juce::String ("Pad " + juce::String (pad + 1)),
                  sound.has_value() };
        }
    }

    return map;
}

} // namespace carve::app

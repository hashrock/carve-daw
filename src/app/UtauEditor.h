#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "EditorHost.h"
#include "Fonts.h"
#include "InstrumentEditorBase.h"
#include "KnobPanel.h"
#include "RecentMediaList.h"
#include "SoundButton.h"
#include "model/Singing.h"
#include "voice/SungPitch.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

// The singer's Inst tab: who sings, and how.
//
//   the singer   a menu of the voicebanks at hand -- the sound library's and
//                the ones sung with lately -- with a folder of one's own and
//                the library itself at its foot
//   Voice colour which of the voicebank's voices (whisper, power) sings, for
//                a bank with more than one; a note can have its own
//   Voice        the singer's colour: Gender, Breath, Brightness, Modulation,
//                Normalize, and its level, Gain
//   Expression   how the pitch moves: Vibrato and its Rate, Portamento, the
//                glide into a note that follows on, and Snap
//   Pitch        a short phrase sung with those, drawn as the knobs turn
//
// Nothing else is shown unless it needs doing something about: notes being
// synthesised, notes that could not be, notes with nothing to sing their
// lyric with. Lyrics themselves are typed in the piano roll.
//
// Like the SoundFont editor, it reports gestures and reads the plugin's state
// on a timer; the voicebank itself is the model's (GeneratorController).
class UtauEditor : public InstrumentEditorBase<plugins::UtauTarget>,
                   public juce::FileDragAndDropTarget
{
public:
    std::function<void()> onLoadVoicebank;
    std::function<void()> onLoadVoicebankZip;   // a voicebank as the zip it came in (#166)
    std::function<void()> onGetSinger;          // the sound library, for a voicebank for this one
    std::function<void (const juce::File& folder)> onVoicebankDropped;

    // A voice knob let go of: which one (ids::voiceGender etc.) and where.
    // Only on release -- every value is a re-synthesis of the whole part.
    std::function<void (const juce::Identifier&, double)> onVoiceStyleChanged;
    std::function<void (const juce::File& folder)> onRecentChosen;
    std::function<void (const juce::String& name)> onVoiceColourChosen;   // of Voicebank::getColours

    // The singers on offer while there is none: the library's and the ones
    // sung with lately.
    void setRecentItems (std::vector<RecentMediaList::Item> items)  { recent.setItems (std::move (items)); }

    void showRecentMedia (const EditorHost& host) override  { setRecentItems (host.getRecentMedia (MediaKind::voicebank)); }

    // The same list, asked for as the singer menu opens: reading the names
    // means reading each voicebank's character.txt, which is not for every
    // model change.
    std::function<std::vector<RecentMediaList::Item>()> getSingers;

    explicit UtauEditor (plugins::PluginRef);

    // The values the model holds, shown unless a knob is being dragged.
    void setVoiceStyle (const model::Generator::VoiceStyle& style);
    void setVoiceColour (const juce::String& name);

    // The pattern on screen, whose notes without a recording are counted
    // here -- the roll marks them, this says how many there are.
    void setPattern (std::optional<model::Pattern> newPattern);

    // Both of those, from the generator, on every refresh of the window.
    void refreshFromModel (const model::Generator* generator, const juce::String& selectedPatternId,
                           const EditorHost& host) override;

    void paint (juce::Graphics& g) override;

    // It fills the window it is given (GeneratorWindow sizes it), down to a
    // small phone's width; narrower than the two side by side, the sections
    // stack, and narrower than one of them, its knobs take more lines.
    int getMinWidth() const;

    int getMinHeightFor (int width) const;

    // Sizes it to the Inst tab's area, down to those minimums.
    void fitTo (juce::Rectangle<int> area, int scrollBarThickness) override;

    void resized() override;

    // A folder: a voicebank is one. Whether it holds an oto.ini is the
    // plugin's to say, after the drop.
    bool isInterestedInFileDrag (const juce::StringArray& files) override;

    void fileDragEnter (const juce::StringArray&, int, int) override  { setDragOver (true); }
    void fileDragExit (const juce::StringArray&) override             { setDragOver (false); }

    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    static constexpr int margin = 12, singerHeight = 44, statusHeight = 18, sectionGap = 10, maxSingerWidth = 560, previewHeight = 120;

    bool sideBySide (int width) const;

    // The size a section takes in an editor this wide.
    juce::Point<int> getSectionSize (const KnobSection&, int width) const;

    void showSingerMenu();

    juce::File currentFolder() const;

    void refreshFromPlugin (plugins::UtauTarget&) override;

    int countSilentNotes (const voice::Voicebank* bank) const;

    void setDragOver (bool over);

    // The app's own knob, the one the synth and drum editors are made of,
    // committing on release (see ValueKnob). The ones that go both ways --
    // Gender, Brightness -- light their ring from the top.
    struct VoiceKnob
    {
        juce::Identifier id;
        ValueKnob* knob;
    };

    void addKnob (KnobSection& section, const juce::Identifier& id, const juce::String& name,
                  double low, double high, double step, double defaultValue,
                  const juce::String& suffix, const juce::String& tip);

    KnobSection voice { "Voice" }, expression { "Expression" };

    // The knobs' value as they stand, mid-drag included.
    double knobValue (const juce::Identifier& id, double fallback) const;

    // A short phrase -- a note, one a third up following straight on, and
    // one back down -- sung with the Expression knobs as they stand: the
    // glides, the vibrato on the held note, Snap's steps. The line the piano
    // roll draws over a part, here before there is a part to draw it over.
    struct PitchPreview : juce::Component, juce::SettableTooltipClient
    {
        std::function<double (const juce::Identifier&, double)> valueOf;

        void paint (juce::Graphics& g) override;
    } pitchPreview;
    std::vector<VoiceKnob> knobs;
    RecentMediaList recent;

    // What each knob does, on hover. The app has no tooltip window of its
    // own, so this one is, for this editor's children only -- the way the
    // clip panel keeps its own (see ClipPropertiesPanel).
    class OwnTooltips : public juce::TooltipWindow
    {
    public:
        explicit OwnTooltips (juce::Component& ownerToServe)
            : juce::TooltipWindow (nullptr, 500), owner (ownerToServe) {}

        juce::String getTipFor (juce::Component& c) override;

    private:
        juce::Component& owner;
    };

    OwnTooltips tooltips { *this };
    bool dragOver = false;

    SoundButton singerButton { "Singer", TRANS ("Choose a singer"),
                               TRANS ("Choose who sings: a voicebank from the sound library, one sung with lately, a zip, or a folder") };
    juce::TextButton colourButton;
    juce::StringArray colours;
    juce::String voiceColour;
    void refreshColourButton();

    // The library, one press away while there is no singer: on a first run the
    // list under it is empty, and the menu's last line was the only way there.
    juce::TextButton getSingerButton { TRANS ("Get a Singer...") };

    // The singer's page in the interactive help (HelpLink.h).
    juce::TextButton helpButton { "?" };
    juce::Label statusLabel;
    std::optional<model::Pattern> pattern;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UtauEditor)
};

} // namespace carve::app

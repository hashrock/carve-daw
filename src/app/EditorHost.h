#pragma once

#include <functional>
#include <utility>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "RecentMediaList.h"

namespace carve::app
{

// What the generator window's views report their gestures to and ask the
// song about: the pattern picker, the Inst tab's pads and sample button, and
// the built-in editors' loaders and edits. GeneratorController is the one
// implementation -- it is the selection authority and does every model edit
// these stand for -- and the window holds it by reference for as long as the
// window lives (the owner outlives both).
//
// Each used to be a std::function on the view, set one by one by the owner
// to a lambda that called the same-named controller method. The interface
// keeps the view's side of that the same -- it reports, it does not edit --
// without a hop per gesture, and a new gesture is a method here rather than
// a callback in three places.
//
// Every edit acts on the selected generator and is ignored unless that is
// the kind of generator it is for; each is one undoable step.
class EditorHost
{
public:
    virtual ~EditorHost() = default;

    // The pattern picker.
    virtual void selectPattern (const juce::String& patternId) = 0;
    virtual void createPattern() = 0;
    virtual void clonePattern() = 0;
    // `addRollItems` puts in what the roll beside the picker can do.
    virtual void showPatternMenu (juce::Rectangle<int> screenArea,
                                  const std::function<void (juce::PopupMenu&)>& addRollItems) = 0;

    // A drum kit's pads: a click (a chooser on an empty pad, a menu hung off
    // screenArea on a filled one), files dropped from startPad on, and the
    // selected pad's Volume / Pitch / Length knobs (parameter 0, 1, 2; the
    // length in seconds, zero for the whole sound).
    virtual void padClicked (int pad, juce::Rectangle<int> screenArea) = 0;
    virtual void padFilesDropped (int startPad, const juce::StringArray& files) = 0;
    virtual void setPadParameterForSelected (int pad, int parameter, double value) = 0;

    // Whether the engine can read any of these as audio: the drag-over test
    // of everything that takes an audio file.
    virtual bool canImportAudioFiles (const juce::StringArray& files) const = 0;

    // A plain sampler: files dropped on it, and its Load Sample button.
    virtual void sampleFilesDropped (const juce::StringArray& files) = 0;
    virtual void chooseSampleForSelected() = 0;

    // The SF2 player: its Load button, an .sf2 dropped on it, a preset picked.
    virtual void chooseSoundFontForSelected() = 0;
    virtual void soundFontDroppedOnSelected (const juce::File& soundFont) = 0;
    virtual void setSoundFontPresetForSelected (int bank, int program) = 0;

    // The SFZ player: its Load button, and an .sfz dropped on it.
    virtual void chooseSfzForSelected() = 0;
    virtual void sfzDroppedOnSelected (const juce::File& sfz) = 0;

    // The singer: its Load button, a voicebank's zip chosen, a voicebank
    // folder or zip dropped on it, a voice knob let go of, and "Get More
    // Singers...".
    virtual void chooseVoicebankForSelected() = 0;
    virtual void chooseVoicebankZipForSelected() = 0;
    virtual void voicebankDroppedOnSelected (const juce::File& folderOrZip) = 0;
    virtual void setVoiceStyleValueForSelected (const juce::Identifier&, double value) = 0;
    virtual void setVoiceColourForSelected (const juce::String& name) = 0;
    virtual void getVoiceForSelected() = 0;
    virtual void openSoundLibrary() = 0;

    // The break slicer: its loop, and every edit of its cuts and tempo.
    virtual void chooseBreakForSelected() = 0;
    virtual void breakDroppedOnSelected (const juce::File& loop) = 0;
    virtual void setBreakCutsForSelected (const std::vector<double>& cuts) = 0;
    virtual void moveBreakCutForSelected (int index, double seconds) = 0;
    virtual void addBreakCutForSelected (double seconds) = 0;
    virtual void removeBreakCutForSelected (int index) = 0;
    virtual void setBreakBarsForSelected (int bars) = 0;
    virtual void setBreakRepitchForSelected (bool repitch) = 0;

    // The slicer's "Send to Drum Kit": how many of the slices found a pad.
    virtual int sendBreakSlicesToKit (const std::vector<int>& slices, const juce::String& kitId) = 0;

    // Every drum kit in the song, as { id, name }, for that menu.
    virtual std::vector<std::pair<juce::String, juce::String>> getDrumKits() const = 0;

    // The song's bar length, which the slicer turns its bars into a tempo
    // with.
    virtual double getBeatsPerBar() const = 0;

    // The history an empty instrument offers, and a click on one of its
    // entries.
    virtual std::vector<RecentMediaList::Item> getRecentMedia (MediaKind) const = 0;
    virtual void recentMediaChosen (MediaKind, const juce::File&) = 0;
};

} // namespace carve::app

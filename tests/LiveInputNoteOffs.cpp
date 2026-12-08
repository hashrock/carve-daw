// Keys played live must end where they started. spec/notes.qnt's `live`
// module is the model of this; these are the scenarios it found, done to the
// real MidiInputController.
//
// The controller is driven through the typing keyboard's MidiKeyboardState,
// the way TypingKeyboard and the on-screen keyboard drive it, and every
// message it sends a generator's track is recorded by listening to the track
// (AudioTrack::injectLiveMidiMessage is where sound() puts them). A pitch
// left on in a track's record at the end is a note its instrument would
// still be sounding with every key up.

#include <memory>
#include <set>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "EngineSetup.h"
#include "app/MidiInputController.h"
#include "model/SongModel.h"
#include "sync/EditSync.h"
#include "sync/EngineIds.h"

namespace carve::test
{
te::Engine& syncTestEngine();   // SyncProperties.cpp, which owns it
}

namespace
{

using namespace carve;

// What one track's instrument has been told is down, pitch by pitch: on adds
// it, off ends it however many times it was started (as every instrument of
// ours does).
struct TrackEar : te::AudioTrack::Listener
{
    explicit TrackEar (te::AudioTrack& t) : track (t)  { track.addListener (this); }
    ~TrackEar() override                               { track.removeListener (this); }

    void injectLiveMidiMessage (te::AudioTrack&, const te::MidiMessageWithSource& m, bool& wasUsed) override
    {
        wasUsed = true;

        if (m.isNoteOn())
            sounding.insert (m.getNoteNumber());
        else if (m.isNoteOff())
            sounding.erase (m.getNoteNumber());
    }

    void recordedMidiMessageSentToPlugins (te::AudioTrack&, const juce::MidiMessage&) override {}

    te::AudioTrack& track;
    std::set<int> sounding;
};

void pump()
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

struct Rig
{
    Rig()
    {
        for (const auto* name : { "A", "B" })
            song.addGenerator (name, model::Generator::synthType, &um).addPattern ("P", 4.0, &um);

        sync::syncSongToEdit (song, *edit);

        for (const auto& generator : song.getGenerators())
            ears.push_back (std::make_unique<TrackEar> (*sync::findGeneratorTrack (*edit, generator.getId())));

        controller.setTarget (idOf (0), patternOf (0));
    }

    juce::String idOf (int i) const       { return song.getGenerators()[(size_t) i].getId(); }
    juce::String patternOf (int i) const  { return song.getGenerators()[(size_t) i].getPatterns()[0].getId(); }

    // Handled at once rather than after a pump: under a sanitizer, the
    // message thread had other work queued ahead of the key, and 20 ms of
    // pumping left a press unhandled when the selection moved.
    void press (int note)    { keyboard().noteOn (1, note, 0.8f); controller.handlePendingEvents(); pump(); }
    void release (int note)  { keyboard().noteOff (1, note, 0.0f); controller.handlePendingEvents(); pump(); }

    juce::MidiKeyboardState& keyboard()  { return controller.getTypingKeyboard().state; }

    model::Song song = model::Song::create ("Live");
    juce::UndoManager um;
    std::unique_ptr<te::Edit> edit = te::Edit::createSingleTrackEdit (test::syncTestEngine());
    app::MidiInputController controller { test::syncTestEngine(), *edit, song, um };
    std::vector<std::unique_ptr<TrackEar>> ears;
};

} // namespace

// The typing keyboard's state is told about a note twice when two keys play
// it -- A, then Z and K an octave up the keyboard, or a typed key and the
// on-screen keyboard -- and, being one bit per note, tells of only one
// release. The controller remembered both presses, and the one left over
// took the next release of that note: after the selection had moved, that
// release went to the old generator and the new one rang on.
TEST_CASE ("A note pressed twice on one keyboard ends on the generator it sounds on", "[live][noteoff]")
{
    Rig rig;

    rig.press (60);
    rig.press (60);     // the second key on the same note
    rig.release (60);   // the state lets go once; the second key's release it swallows
    rig.release (60);

    CHECK (rig.ears[0]->sounding.empty());

    rig.controller.setTarget (rig.idOf (1), rig.patternOf (1));
    rig.press (60);
    rig.release (60);

    CHECK (rig.ears[0]->sounding.empty());
    CHECK (rig.ears[1]->sounding.empty());
}

// The same press twice must not leave the first one to be ended by a later
// press's release on another generator either way round: here the selection
// moves between the two presses of the one key.
TEST_CASE ("A key pressed again after the selection moved ends both notes", "[live][noteoff]")
{
    Rig rig;

    rig.press (64);
    rig.controller.setTarget (rig.idOf (1), rig.patternOf (1));
    rig.press (64);
    rig.release (64);

    CHECK (rig.ears[0]->sounding.empty());
    CHECK (rig.ears[1]->sounding.empty());
}

// A key still in the queue when the selection moves -- pressed, and the
// message thread not yet round to it -- belongs to the generator that was
// selected when it went down: setTarget handles the queue first, so the note
// starts there and its release ends it there.
TEST_CASE ("A key queued before the selection moved sounds and ends where it was played", "[live][noteoff]")
{
    Rig rig;

    rig.keyboard().noteOn (1, 67, 0.8f);   // queued, not handled
    rig.controller.setTarget (rig.idOf (1), rig.patternOf (1));

    CHECK (rig.ears[0]->sounding.count (67) == 1);
    CHECK (rig.ears[1]->sounding.empty());

    rig.release (67);

    CHECK (rig.ears[0]->sounding.empty());
    CHECK (rig.ears[1]->sounding.empty());
}

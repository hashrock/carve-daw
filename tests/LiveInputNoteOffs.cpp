// Keys played live must end where they started. spec/notes.qnt's `live`
// module is the model of this; these are the scenarios it found, done to the
// real MidiInputController.
//
// The controller is driven through the typing keyboard's MidiKeyboardState,
// the way TypingKeyboard and the on-screen keyboard drive it, and every key
// it sends the engine (OtherEngine::playLive, carve-core's playback in the
// app) is recorded. A pitch left on in a generator's record at the end is a
// note its instrument would still be sounding with every key up.

#include <map>
#include <memory>
#include <set>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "app/MidiInputController.h"
#include "model/SongModel.h"

namespace
{

using namespace carve;

// What each generator's instrument has been told is down, pitch by pitch:
// on adds it, off ends it however many times it was started (as every
// instrument of ours does). The engine the controller plays keys through.
struct Ears : app::MidiInputController::OtherEngine
{
    std::optional<double> getPlayheadBeat() override  { return std::nullopt; }

    void playLive (const juce::String& generatorId, int pitch, int velocity) override
    {
        auto& sounding = byGenerator[generatorId];
        if (velocity > 0)
            sounding.insert (pitch);
        else
            sounding.erase (pitch);
    }

    std::map<juce::String, std::set<int>> byGenerator;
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

        controller.setOtherEngine (&heard);
        controller.setTarget (idOf (0), patternOf (0));
    }

    ~Rig()  { controller.setOtherEngine (nullptr); }

    juce::String idOf (int i) const       { return song.getGenerators()[(size_t) i].getId(); }
    juce::String patternOf (int i) const  { return song.getGenerators()[(size_t) i].getPatterns()[0].getId(); }

    // What generator `i` sounds now.
    const std::set<int>& sounding (int i)  { return heard.byGenerator[idOf (i)]; }

    // Handled at once rather than after a pump: under a sanitizer, the
    // message thread had other work queued ahead of the key, and 20 ms of
    // pumping left a press unhandled when the selection moved.
    void press (int note)    { keyboard().noteOn (1, note, 0.8f); controller.handlePendingEvents(); pump(); }
    void release (int note)  { keyboard().noteOff (1, note, 0.0f); controller.handlePendingEvents(); pump(); }

    juce::MidiKeyboardState& keyboard()  { return controller.getTypingKeyboard().state; }

    model::Song song = model::Song::create ("Live");
    juce::UndoManager um;
    app::MidiInputController controller { nullptr, song, um };
    Ears heard;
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

    CHECK (rig.sounding (0).empty());

    rig.controller.setTarget (rig.idOf (1), rig.patternOf (1));
    rig.press (60);
    rig.release (60);

    CHECK (rig.sounding (0).empty());
    CHECK (rig.sounding (1).empty());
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

    CHECK (rig.sounding (0).empty());
    CHECK (rig.sounding (1).empty());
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

    CHECK (rig.sounding (0).count (67) == 1);
    CHECK (rig.sounding (1).empty());

    rig.release (67);

    CHECK (rig.sounding (0).empty());
    CHECK (rig.sounding (1).empty());
}

TEST_CASE ("every key let go at once (Reset Sound) leaves none down, and the next plays", "[live-input]")
{
    Rig rig;
    rig.press (60);
    rig.press (64);
    rig.controller.setTarget (rig.idOf (1), rig.patternOf (1));
    rig.press (67);
    REQUIRE (rig.sounding (0) == std::set<int> { 60, 64 });
    REQUIRE (rig.sounding (1) == std::set<int> { 67 });

    rig.controller.releaseAllKeys();
    CHECK (rig.sounding (0).empty());
    CHECK (rig.sounding (1).empty());
    for (const auto note : { 60, 64, 67 })
        CHECK_FALSE (rig.keyboard().isNoteOn (1, note));

    // The key still down in the player's hand comes up later: nothing.
    rig.release (67);
    CHECK (rig.sounding (1).empty());

    rig.press (67);
    CHECK (rig.sounding (1) == std::set<int> { 67 });
    rig.release (67);
    CHECK (rig.sounding (1).empty());
}

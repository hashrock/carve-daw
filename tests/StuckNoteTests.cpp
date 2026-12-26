// Notes edited while the song plays: whatever a drag does to them under the
// playhead, nothing sounds on once they have ended, or once playback stops.
// The roll's own gestures (the note bar over a selection on iPhone and iPad),
// each step of them loaded into carve-core's playback as MainComponent loads
// an edit, on a device played one block at a time.

#include <catch2/catch_test_macros.hpp>

#include <functional>

#include "ManualAudioDevice.h"
#include "app/PianoRollComponent.h"
#include "sync/CoreRender.h"

using namespace carve;

namespace
{
constexpr double rate = 44100.0;
constexpr int block = 512;

struct App
{
    App()
    {
        REQUIRE (playback != nullptr);
        song.getPlaylist().addClip (synth, pattern, 0.0, nullptr);
        roll.setPattern (pattern);
        // MainComponent::previewNote.
        roll.onPreviewNote = [this] (int pitch, int velocity) { playback->playGuideNote (synth.getId(), pitch, velocity); };
    }

    // An edit reaches the player, and a block plays.
    void load()
    {
        REQUIRE (playback->load (song, error));
        process();
    }

    float process()
    {
        juce::AudioBuffer<float> audio (2, block);
        audio.clear();
        rig.process (audio);
        return audio.getMagnitude (0, block);
    }

    void playTo (double beat)
    {
        for (int i = 0; i < 4000 && playback->getPositionBeat() < beat; ++i)
            process();
    }

    // The timer that ends a previewed note, which here only runs when let.
    // Until it has come round, not for as long as it should take: on CI's Mac
    // it was later than that, and the preview was taken for a stuck note.
    void endPreviews()
    {
        for (int i = 0; i < 2000 && playback->hasGuideNotes(); ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

        REQUIRE_FALSE (playback->hasGuideNotes());
    }

    // The loudest sample at the end of `seconds` more.
    float levelAfter (double seconds)
    {
        float level = 0.0f;
        const auto blocks = (int) (seconds * rate / block);
        for (int i = 0; i < blocks; ++i)
        {
            const auto now = process();
            if (i >= blocks - 20)
                level = std::max (level, now);
        }
        return level;
    }

    void begin (double from)
    {
        load();
        playback->setPositionBeat (from);
        playback->play();
        roll.selectAllNotes();
    }

    test::ManualAudioDevices rig { rate, block };
    juce::String error;
    std::unique_ptr<sync::CorePlayback> playback = sync::CorePlayback::start (rig.getDeviceManager(), error);
    juce::UndoManager undo;
    model::Song song = model::Song::create ("Test");
    model::Generator synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
    model::Pattern pattern = synth.addPattern ("A", 32.0, nullptr);
    app::PianoRollComponent roll { undo };
};

constexpr float silent = 1.0e-4f;
} // namespace

TEST_CASE ("A copy dragged off a note while it plays leaves nothing sounding", "[stuck-note]")
{
    // Where the playhead is when the copy is made (over the note), and when
    // it is dragged away: before, across and after the note's start.
    for (const double copiedAt : { 0.2, 1.3 })
        for (const double movedAt : { 0.5, 1.5, 2.5 })
            for (const bool stops : { false, true })
            {
                if (movedAt < copiedAt)
                    continue;

                App a;
                a.pattern.addNote (1.0, 1.0, 60, 100, nullptr);
                a.begin (0.0);
                a.playTo (copiedAt);
                CHECK ((a.process() > 0.01f) == (copiedAt > 1.0));   // it plays

                // The note bar's Duplicate, dragged (NoteActionBar).
                a.roll.beginHandleGesture();
                a.roll.duplicateSelectionForHandle();
                a.load();
                a.playTo (movedAt);
                a.roll.moveSelectionBy (3.0, 2);
                a.load();
                a.roll.endHandleGesture();

                INFO ("copied at beat " << copiedAt << ", moved at " << movedAt << (stops ? ", stopped" : ", played on"));
                if (stops)
                    a.playback->stop();
                else
                    a.playTo (6.0);
                a.endPreviews();
                CHECK (a.levelAfter (3.0) < silent);
            }
}

TEST_CASE ("Any edit under the playhead leaves nothing sounding", "[stuck-note]")
{
    struct Edit
    {
        const char* name;
        std::function<void (App&)> make;
    };
    const Edit edits[] = {
        { "none", [] (App&) {} },
        { "moved", [] (App& a) { a.roll.beginHandleGesture(); a.roll.moveSelectionBy (3.0, 0); a.roll.endHandleGesture(); } },
        { "other key", [] (App& a) { a.roll.beginHandleGesture(); a.roll.moveSelectionBy (0.0, 5); a.roll.endHandleGesture(); } },
        { "stretched", [] (App& a) { a.roll.beginHandleGesture(); a.roll.stretchSelectionBy (1.0); a.roll.endHandleGesture(); } },
        { "shortened", [] (App& a) { a.roll.beginHandleGesture(); a.roll.stretchSelectionBy (-1.0); a.roll.endHandleGesture(); } },
        { "deleted", [] (App& a) { a.roll.deleteSelectedNotes(); } },
        { "undone", [] (App& a) { a.undo.undo(); } },
    };

    // Two notes on one key, the second struck before the first ends: one
    // release between them (CoreSong.cpp), two voices.
    for (const auto& edit : edits)
        for (const double at : { 0.5, 1.5, 2.5 })
        {
            App a;
            a.pattern.addNote (0.0, 2.0, 60, 100, nullptr);
            a.undo.beginNewTransaction();
            a.pattern.addNote (1.0, 2.0, 60, 100, &a.undo);
            a.begin (0.0);
            a.playTo (at);
            CHECK (a.process() > 0.01f);   // it plays
            edit.make (a);
            a.load();
            a.playTo (10.0);

            INFO (edit.name << " at beat " << at);
            a.endPreviews();
            CHECK (a.levelAfter (3.0) < silent);
        }
}

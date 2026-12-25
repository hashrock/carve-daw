// The tempo a song opens with, written at the head of the tempo lane: a double
// tap on it puts that value right. It used to add a second tempo at the beat
// under the finger, and leave the first bar begun at the old one.

#include <catch2/catch_test_macros.hpp>

#include "MessagePump.h"
#include "app/PlaylistComponent.h"

using namespace carve;

namespace
{
struct Lane
{
    Lane()
    {
        song.setTempo (100.0, nullptr);
        playlist.setSong (song);
        viewport.setViewedComponent (&playlist, false);
        viewport.setSize (390, 600);
        playlist.hostViewportResized();
    }

    ~Lane()  { viewport.setViewedComponent (nullptr, false); }

    void doubleClick (float x)
    {
        const auto now = juce::Time::getCurrentTime();
        const juce::Point<float> at { (float) app::PlaylistComponent::labelWidth + x, laneY };
        playlist.mouseDoubleClick ({ juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                     0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &playlist, &playlist, now, at, now, 2, false });
    }

    // What the box asks from, and the answer given it.
    juce::String answer (const juce::String& bpm)
    {
        auto* box = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
        REQUIRE (box != nullptr);
        const auto was = box->getTextEditorContents ("bpm");
        box->getTextEditor ("bpm")->setText (bpm);
        box->exitModalState (1);
        test::deliverMessages();
        return was;
    }

    static constexpr float laneY = (float) app::toolStrip::height + 10.0f;
    juce::UndoManager undo;
    model::Song song = model::Song::create ("Opening");
    app::PlaylistComponent playlist { undo };
    juce::Viewport viewport;
};
}

TEST_CASE ("A double tap on the opening tempo changes it, wherever on it the finger is", "[opening-tempo]")
{
    for (const auto x : { 3.0f, 25.0f, 45.0f })
    {
        INFO (x << " px in");
        Lane l;
        l.doubleClick (x);
        CHECK (l.answer ("140") == "100");
        CHECK (l.song.getTempo() == 140.0);
        CHECK (l.song.getTempoChanges().empty());
        CHECK (l.song.getTempoAt (0.0) == 140.0);

        REQUIRE (l.undo.undo());
        CHECK (l.song.getTempo() == 100.0);
        CHECK_FALSE (l.undo.canUndo());
    }
}

TEST_CASE ("A double tap further along still adds a tempo there, and on one there changes that", "[opening-tempo]")
{
    Lane l;
    l.doubleClick (208.0f);   // 14 px a beat, so nearest the 15th
    l.answer ("140");
    REQUIRE (l.song.getTempoChanges().size() == 1);
    CHECK (l.song.getTempoChanges()[0].getStartBeat() == 15.0);
    CHECK (l.song.getTempo() == 100.0);

    l.doubleClick (215.0f);
    CHECK (l.answer ("150") == "140");
    REQUIRE (l.song.getTempoChanges().size() == 1);
    CHECK (l.song.getTempoChanges()[0].getBpm() == 150.0);
    CHECK (l.song.getTempo() == 100.0);
}

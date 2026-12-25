#pragma once

#include "model/SongModel.h"
#include "model/VisualSampler.h"

// A song with something to see drawn over a picture: a UTAU singer with
// lyrics and a tuned pitch, chords and a bass under it.
namespace carve::playground
{

struct OverlaySong
{
    model::Song song = model::Song::create ("Overlays");
    model::Generator singer = song.addGenerator ("Vocal", model::Generator::utauType, nullptr);
    model::Generator keys = song.addGenerator ("Keys", model::Generator::synthType, nullptr);
    model::Generator bass = song.addGenerator ("Bass", model::Generator::synthType, nullptr);

    OverlaySong()
    {
        auto tune = singer.addPattern ("Verse", 8.0, nullptr);
        const auto sing = [&] (double start, double length, int pitch, const char* lyric)
        {
            tune.addNote (start, length, pitch, 100, nullptr).setLyric (juce::String::fromUTF8 (lyric), nullptr);
        };
        sing (0.0, 1.0, 64, "き");
        sing (1.0, 0.5, 66, "ら");
        sing (1.5, 1.5, 69, "き");
        sing (3.0, 1.0, 68, "ら");
        sing (4.0, 0.5, 66, "ひ");
        sing (4.5, 1.0, 71, "か");
        sing (5.5, 2.0, 69, "る");

        // As a tuner draws it: scooped into, a fall at the end.
        tune.replaceControllerPoints (model::Pattern::Controller::singPitch, 0.0, 8.0,
                                      { { 0.0, -1.5f }, { 0.3, 0.0f }, { 1.5, 0.0f }, { 1.6, 0.8f }, { 1.8, 0.0f }, { 4.35, 0.0f },
                                        { 4.5, -2.0f }, { 4.75, 0.0f }, { 6.8, 0.0f }, { 7.5, -2.5f } }, nullptr);

        auto chords = keys.addPattern ("Chords", 4.0, nullptr);

        for (int bar = 0; bar < 2; ++bar)
            for (const auto pitch : { 57, 61, 64 })
                chords.addNote (bar * 2.0, 1.75, pitch + bar * 2, 90, nullptr);

        auto line = bass.addPattern ("Line", 4.0, nullptr);

        for (int eighth = 0; eighth < 8; ++eighth)
            line.addNote (eighth * 0.5, 0.45, eighth % 3 == 2 ? 57 : 45, 80 + 20 * (eighth % 2), nullptr);

        auto playlist = song.getPlaylist();
        playlist.addClip (singer, tune, 0.0, nullptr);
        playlist.addClip (keys, chords, 0.0, nullptr).setLength (8.0, nullptr);
        playlist.addClip (bass, line, 0.0, nullptr).setLength (8.0, nullptr);
    }

    // A clip drawn from the song over all of it, its row in front of those
    // there are.
    model::VisualLook addOverlay (const juce::String& type)
    {
        auto row = song.addGenerator ("Overlay", type, nullptr);
        song.moveGenerator (row, 0, nullptr);
        return model::VisualLook (song.getPlaylist().addVisualClip (row, {}, 0.0, 8.0, nullptr).state);
    }
};

} // namespace carve::playground

// The playlist: generators down the side, their pattern clips along time,
// the marker lane and ruler over them. A song is made here, as the Singer
// stories make one; the playlist sits in a viewport, as MainComponent hosts it.

#include "app/PlaylistComponent.h"
#include "playground/Story.h"

using namespace carve;
using app::PlaylistComponent;

namespace
{
    // One step of a gesture played into the playlist, in its own coordinates:
    // a press, a move with the button held, a release, a change of modifier
    // keys with the pointer still, a key, or one step of undo.
    struct Step
    {
        enum Kind { down, drag, up, modifiers, key, undo } kind;
        juce::Point<float> at {};
        juce::ModifierKeys mods {};
        int keyCode = 0;
    };

    // Where the harness's song puts things, from the playlist's private layout
    // constants (the label column, 14 pixels a beat, rows of wideRowHeight
    // under the tool strip, the marker lane and the ruler). Change with
    // PlaylistComponent.h if it moves them.
    constexpr int rowHeight = PlaylistComponent::wideRowHeight;
    float beatX (double beat)  { return (float) PlaylistComponent::labelWidth + (float) beat * 14.0f; }
    float rowTop (int row)     { return (float) PlaylistComponent::fullHeaderHeight + (float) (row * rowHeight); }
    float rowMid (int row)     { return rowTop (row) + (float) rowHeight * 0.5f; }
    float laneY (int row, float down)  { return rowTop (row) + (float) rowHeight + down; }   // in an expanded row's lane
    float rulerMid()           { return (float) PlaylistComponent::fullHeaderHeight - (float) PlaylistComponent::tallRulerHeight * 0.5f; }
    float markerLaneMid()      { return (float) (app::toolStrip::height + 10); }

    const auto leftButton = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
    const auto rightButton = juce::ModifierKeys (juce::ModifierKeys::rightButtonModifier);
    const auto commandLeft = leftButton.withFlags (juce::ModifierKeys::commandModifier);
    const auto shiftLeft = leftButton.withFlags (juce::ModifierKeys::shiftModifier);

    using Gesture = std::vector<Step>;

    // A press at `from`, a drag through each of `via`, and a release at the
    // last of them unless `release` is false (the drag is then shown held).
    Gesture dragGesture (juce::Point<float> from, std::vector<juce::Point<float>> via,
                         juce::ModifierKeys mods, bool release = true)
    {
        Gesture steps { { Step::down, from, mods } };

        for (auto at : via)
            steps.push_back ({ Step::drag, at, mods });

        if (release)
            steps.push_back ({ Step::up, via.empty() ? from : via.back(), mods.withoutMouseButtons() });

        return steps;
    }

    Gesture operator+ (Gesture a, const Gesture& b)
    {
        a.insert (a.end(), b.begin(), b.end());
        return a;
    }

    Gesture releaseAt (juce::Point<float> at)  { return { { Step::up, at, {} } }; }

    const Gesture escape { { Step::key, {}, {}, juce::KeyPress::escapeKey } };
    const Gesture undoOnce { { Step::undo } };

    struct PlaylistOptions
    {
        int generators = 5;          // 0: an empty song
        bool clips = true;
        bool longNames = false;
        bool japanese = false;       // generator and pattern names
        bool muteSolo = false;
        bool levels = false;         // each track at another volume, silent to the top
        bool markers = false;        // tempo and time-signature changes, a loop range
        bool selectClip = false;
        bool hoverClip = false;      // the pointer over a clip on the second row
        bool tapCorner = false;      // touch: a tap on an unselected clip's chevron corner
        bool rack = false;           // Pattern mode
        bool tapRow = false;         // Pattern mode: a tap on the second row's band (touch: its bar)
        bool selectTool = false;
        bool meters = false;         // the rows' tracks heard, each at its own level
        bool recording = false;
        int dragRow = 0;             // the first row's label: 1 held over the gap under the third, 2 dropped there
        bool dragPatternEdge = false; // the second row's first clip's grip held, a bar in: the pattern-length hint
        bool thenEscape = false;     // ...and Esc pressed while it is held: the drag taken back
        bool expandFirstRow = false; // the first row's automation lane shown
        bool visualRow = false;      // a visual sampler's row under the others, for the flipbook range
        bool reference = false;      // a reference track under the others
        bool emptyBacking = false;   // a singer with a clip and an audio track with none
        Gesture gesture;             // played in once the playlist is laid out
        bool volumePopup = app::isTouchUi;   // a knob pressed brings up its fader
        double playhead = -1.0;
        bool zoomedOut = false;      // pinched in by two fifths
        int scrollX = 0;             // the viewport scrolled this far right, as a song is after zooming in
        int width = 1100, height = 420;
    };

    class PlaylistHarness : public juce::Component
    {
    public:
        explicit PlaylistHarness (PlaylistOptions o) : options (o)
        {
            const char* const types[] = { model::Generator::drumKitType, model::Generator::synthType,
                                          model::Generator::samplerType, model::Generator::pianoType,
                                          model::Generator::utauType, model::Generator::wavetableType,
                                          model::Generator::electricBassType, model::Generator::gabberKickType };
            const char* const names[] = { "Drums", "Bass", "Chops", "Keys", "Vocal", "Pad", "Guitar bass", "Kick" };
            const char* const jaNames[] = { "ドラム", "ベース", "サンプル", "ピアノ", "ボーカル", "パッド", "エレキベース", "キック" };
            const char* const longNames[] = { "Drums (live kit, overheads and room mics bussed)",
                                              "Sub bass with sidechain from the kick", "Vocal chops, reversed",
                                              "Rhodes through the tape echo", "Lead vocal (take 3, comped)",
                                              "Ambient pad layer", "Fingered bass, neck pickup", "Gabber kick" };

            std::map<juce::String, juce::String> current;
            double longest = 0.0;

            for (int i = 0; i < options.generators; ++i)
            {
                const auto n = (size_t) i % std::size (types);
                const auto name = options.japanese ? juce::String::fromUTF8 (jaNames[n])
                                : options.longNames ? juce::String (longNames[n]) : juce::String (names[n]);
                auto generator = song.addGenerator (name, types[n], nullptr);

                if (options.muteSolo)
                {
                    if (i == 1) generator.setMuted (true, nullptr);
                    if (i == 2) generator.setSoloed (true);
                }

                if (options.levels)
                {
                    const float volumes[] = { -100.0f, -24.0f, -6.0f, 0.0f, 6.0f };
                    generator.setVolumeDb (volumes[i % 5], nullptr);
                }

                if (! options.clips)
                    continue;

                const auto length = i % 3 == 0 ? 4.0 : 8.0;
                auto verse = generator.addPattern (options.japanese ? juce::String::fromUTF8 ("Aメロ") : juce::String ("Verse"), length, nullptr);
                auto chorus = generator.addPattern (options.japanese ? juce::String::fromUTF8 ("サビ") : juce::String ("Chorus"), 8.0, nullptr);

                for (int step = 0; step < (int) length * 2; ++step)
                    verse.addNote (step * 0.5, 0.25, 48 + (step * 5 + i * 3) % 24, 100, nullptr);

                for (int step = 0; step < 8; ++step)
                    chorus.addNote (step, 0.75, 52 + (step * 7 + i) % 19, 90, nullptr);

                current[generator.getId()] = verse.getId();
                longest = std::max (longest, length);

                // A verse, then the chorus, with a gap here and there.
                for (double beat = (double) (i % 2) * 4.0; beat < 64.0; beat += 16.0)
                {
                    song.getPlaylist().addClip (generator, verse, beat, nullptr);

                    if (i != 3)
                        song.getPlaylist().addClip (generator, chorus, beat + 8.0, nullptr);
                }

                if (i == 0)
                    firstClipGenerator = generator.getId();
            }

            if (options.visualRow)
                song.addGenerator ("Pictures", model::Generator::visualSamplerType, nullptr);

            if (options.reference)
                song.addGenerator ("Reference", model::Generator::referenceType, nullptr);

            if (options.emptyBacking)
            {
                auto singer = song.addGenerator (options.japanese ? juce::String::fromUTF8 ("メイン") : juce::String ("Main"), model::Generator::utauType, nullptr);
                auto part = singer.addPattern (singer.getName(), 32.0, nullptr);

                for (int i = 0; i < 24; ++i)
                    part.addNote (8.0 + i, 0.9, 60 + (i * 5) % 12, 100, nullptr);

                song.getPlaylist().addClip (singer, part, 0.0, nullptr);
                song.addGenerator (options.japanese ? juce::String::fromUTF8 ("伴奏") : juce::String ("Backing"), model::Generator::audioType, nullptr);
                current[singer.getId()] = part.getId();
                playlist.onLoadBacking = [] (const juce::String&) {};
                playlist.onGetVoice = [] (const juce::String&) {};
            }

            if (options.markers)
            {
                song.addTempoChange (32.0, 140.0, nullptr);
                song.addTimeSigChange (48.0, { 3, 4 }, nullptr);
                song.setLoopRange (16.0, 32.0, nullptr);
            }

            playlist.setSong (song);
            playlist.setUsesVolumePopup (options.volumePopup);

            if (options.generators > 0)
            {
                const auto first = song.getGenerator (0);
                playlist.setSelection (first.getId(), first.getNumPatterns() > 0 ? first.getPattern (0).getId() : juce::String());
            }

            if (options.selectTool)
                playlist.setTool (PlaylistComponent::Tool::select);

            if (options.rack)
                playlist.setRack (true, current, longest);

            if (options.recording)
                playlist.setRecording (true);

            if (options.meters)
            {
                std::map<juce::String, float> levels;
                const float db[] = { -4.0f, -18.0f, 2.0f, -30.0f, -10.0f, -100.0f };

                for (int i = 0; i < song.getNumGenerators(); ++i)
                    levels[song.getGenerator (i).getId()] = juce::Decibels::decibelsToGain (db[(size_t) i % std::size (db)]);

                playlist.updateMeters ([levels] (const juce::String& id, const void*)
                {
                    return std::optional (std::pair { levels.at (id) * 0.5f, levels.at (id) });
                });
            }

            if (options.playhead >= 0.0)
                playlist.setPlayheadBeats (options.playhead);

            viewport.setViewedComponent (&playlist, false);
            viewport.setScrollBarsShown (true, true);
            addAndMakeVisible (viewport);
            setSize (options.width, options.height);
        }

        ~PlaylistHarness() override
        {
            viewport.setViewedComponent (nullptr, false);
        }

        void resized() override
        {
            viewport.setBounds (getLocalBounds());
            playlist.setSize (juce::jmax (playlist.getWidth(), viewport.getMaximumVisibleWidth()),
                              juce::jmax (playlist.getHeight(), viewport.getMaximumVisibleHeight()));
            playlist.hostViewportResized();

            if (options.scrollX > 0)
                viewport.setViewPosition (options.scrollX, 0);

            // A click on the first row's first clip: the selection is the
            // playlist's own, reached only through the mouse.
            if (options.selectClip && ! clicked && options.generators > 0)
            {
                clicked = true;
                // The playlist's private layout constants (toolbar, marker
                // lane, ruler, half a row; the label column, two beats in).
                // Change with PlaylistComponent.h if it moves them.
                const auto y = PlaylistComponent::fullHeaderHeight + rowHeight / 2;
                const auto x = PlaylistComponent::labelWidth + (int) (2.0 * 14.0);
                carve::playground::clickAt (playlist, { x, y });
            }

            if (std::exchange (options.zoomedOut, false))
                playlist.mouseMagnify ({ juce::Desktop::getInstance().getMainMouseSource(), {}, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                         &playlist, &playlist, {}, {}, {}, 0, false }, 0.6f);

            // A finger on the top-right corner of the first clip, where a
            // selected clip's chevron is. Not selected, so the chevron is not
            // drawn and must not answer: the tap selects the clip instead.
            // Only in the touch build; a mouse click there opens the pattern
            // menu, which a snapshot cannot show, so the desktop build taps
            // the clip's middle and shows the same selection.
            if (options.tapCorner && ! clicked && options.generators > 0)
            {
                clicked = true;
                const auto y = PlaylistComponent::fullHeaderHeight + (app::isTouchUi ? 8 : rowHeight / 2);
                const auto x = PlaylistComponent::labelWidth + (app::isTouchUi ? 4 * 14 - 3 - 7 : 2 * 14);
                carve::playground::clickAt (playlist, { x, y });
            }

            // A tap on the second row's pattern, well away from its pill: on
            // a touch screen the bar that opens it comes up under the row.
            if (options.tapRow && ! clicked && options.generators > 1)
            {
                clicked = true;
                carve::playground::clickAt (playlist, { PlaylistComponent::labelWidth + 300, PlaylistComponent::fullHeaderHeight - 20 + rowHeight + rowHeight / 2 });
            }

            // The first row's name pressed and carried down: held over the gap
            // under the third row, or let go there.
            if (options.dragRow > 0 && ! clicked && options.generators > 3)
            {
                clicked = true;
                const auto x = 40.0f;
                const auto top = (float) PlaylistComponent::fullHeaderHeight;
                const auto from = juce::Point<float> (x, top + 22.0f);
                const auto to = juce::Point<float> (x, top + 3.0f * (float) rowHeight - 6.0f);
                const auto now = juce::Time::getCurrentTime();
                auto source = juce::Desktop::getInstance().getMainMouseSource();
                const auto button = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);

                auto event = [&] (juce::Point<float> at, juce::ModifierKeys mods, bool dragged)
                {
                    return juce::MouseEvent (source, at, mods, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                             &playlist, &playlist, now, from, now, 1, dragged);
                };

                playlist.mouseDown (event (from, button, false));
                playlist.mouseDrag (event ((from + to) * 0.5f, button, true));
                playlist.mouseDrag (event (to, button, true));

                if (options.dragRow == 2)
                    playlist.mouseUp (event (to, button.withoutMouseButtons(), true));
            }

            // The grip at the right edge of the second row's first clip (its
            // verse, beats 4 to 12) pressed and carried a bar to the left and
            // held there: the drag sets the pattern's length, so every other
            // placement of the verse is outlined and the tag counts them.
            if (options.dragPatternEdge && ! clicked && options.generators > 1)
            {
                clicked = true;
                const auto y = (float) (PlaylistComponent::fullHeaderHeight + rowHeight + rowHeight / 2);
                const auto from = juce::Point<float> ((float) PlaylistComponent::labelWidth + 12.0f * 14.0f - 3.0f, y);
                const auto to = juce::Point<float> ((float) PlaylistComponent::labelWidth + 8.0f * 14.0f, y);
                const auto now = juce::Time::getCurrentTime();
                auto source = juce::Desktop::getInstance().getMainMouseSource();
                const auto button = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);

                auto event = [&] (juce::Point<float> at, juce::ModifierKeys mods, bool dragged)
                {
                    return juce::MouseEvent (source, at, mods, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                             &playlist, &playlist, now, from, now, 1, dragged);
                };

                playlist.mouseDown (event (from, button, false));
                playlist.mouseDrag (event (to, button, true));

                if (options.thenEscape)
                    playlist.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
            }

            // The disclosure at the right of the first row's name: its
            // automation lane opens under it.
            if (options.expandFirstRow && ! expanded && options.generators > 0)
            {
                expanded = true;
                carve::playground::clickAt (playlist, { app::isTouchUi ? 83 : PlaylistComponent::labelWidth - 13, (int) rowMid (0) + (app::isTouchUi ? 11 : 0) });
            }

            if (! options.gesture.empty() && ! played)
            {
                played = true;
                playGesture();
            }

            // The pointer resting on a clip that is not selected: its chevron
            // and grip show only then.
            if (options.hoverClip && ! hovered && options.generators > 1)
            {
                hovered = true;
                const auto at = juce::Point<float> ((float) PlaylistComponent::labelWidth + 6.0f * 14.0f, PlaylistComponent::fullHeaderHeight + rowHeight + rowHeight / 2);
                const auto now = juce::Time::getCurrentTime();
                const juce::MouseEvent move (juce::Desktop::getInstance().getMainMouseSource(), at, {},
                                             juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                             &playlist, &playlist, now, at, now, 0, false);
                playlist.mouseMove (move);
            }
        }

    private:
        void playGesture()
        {
            auto source = juce::Desktop::getInstance().getMainMouseSource();
            const auto now = juce::Time::getCurrentTime();
            juce::Point<float> pressedAt;

            auto event = [&] (juce::Point<float> at, juce::ModifierKeys mods, bool dragged)
            {
                return juce::MouseEvent (source, at, mods, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                         &playlist, &playlist, now, pressedAt, now, 1, dragged);
            };

            for (const auto& step : options.gesture)
            {
                switch (step.kind)
                {
                    case Step::down:
                        pressedAt = step.at;
                        playlist.mouseDown (event (step.at, step.mods, false));
                        break;

                    case Step::drag:      playlist.mouseDrag (event (step.at, step.mods, true)); break;
                    case Step::up:        playlist.mouseUp (event (step.at, step.mods, true)); break;
                    case Step::modifiers: playlist.modifierKeysChanged (step.mods); break;
                    case Step::key:       playlist.keyPressed (juce::KeyPress (step.keyCode)); break;
                    case Step::undo:      undo.undo(); break;
                }
            }
        }

        PlaylistOptions options;
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        PlaylistComponent playlist { undo };
        juce::Viewport viewport;
        juce::String firstClipGenerator;
        bool clicked = false;
        bool hovered = false;
        bool expanded = false;
        bool played = false;
    };

    carve::playground::Factory playlist (PlaylistOptions options)
    {
        return [options] { return std::make_unique<PlaylistHarness> (options); };
    }
}

CARVE_STORY ("Song", "Playlist")
{
    story.add ("Empty song", playlist ({ .generators = 0 }));
    story.add ("Generators, no clips", playlist ({ .clips = false }));
    story.add ("Backing not loaded", playlist ({ .generators = 0, .japanese = true, .emptyBacking = true }));
    story.add ("Backing not loaded, iPad size", playlist ({ .generators = 0, .japanese = true, .emptyBacking = true, .width = 1180, .height = 640 }));
    story.add ("Backing not loaded, Pattern mode", playlist ({ .generators = 0, .japanese = true, .rack = true, .emptyBacking = true }));
    story.add ("Arrangement", playlist ({ .playhead = 10.0 }));
    story.add ("Clip selected", playlist ({ .selectClip = true, .selectTool = true }));
    story.add ("Mute and solo", playlist ({ .muteSolo = true }));
    story.add ("Meters", playlist ({ .muteSolo = true, .meters = true, .expandFirstRow = true, .visualRow = true }));
    story.add ("Meters, recording, iPad size", playlist ({ .generators = 12, .japanese = true, .meters = true, .recording = true, .width = 1180, .height = 640 }));
    story.add ("Meters, scrolled right", playlist ({ .meters = true, .scrollX = 250 }));
    story.add ("Meters, Pattern mode", playlist ({ .rack = true, .meters = true, .recording = true }));

    // The volume knob under a name: at rest at several levels, and held.
    story.add ("Reference track", playlist ({ .generators = 2, .reference = true }));
    story.add ("Volumes", playlist ({ .levels = true, .visualRow = true }));
    const auto knobIn = [] (int row)
    {
        return app::isTouchUi ? juce::Point<float> ((float) PlaylistComponent::labelWidth - 28.0f, rowMid (row))
                              : juce::Point<float> (82.0f, rowTop (row) + (float) rowHeight - 11.0f);
    };
    const auto volumeKnob = knobIn (1);
    const auto turnUp = dragGesture (volumeKnob, { volumeKnob.translated (0.0f, -8.0f), volumeKnob.translated (0.0f, -20.0f) }, leftButton, false);
    story.add ("Volume held", playlist ({ .gesture = turnUp }));
    story.add ("Volume held, iPad size", playlist ({ .generators = 12, .japanese = true, .levels = true, .meters = true, .recording = true, .gesture = turnUp, .width = 1180, .height = 640 }));
    const auto rackKnob = volumeKnob.translated (0.0f, -20.0f);   // no tempo lane there
    story.add ("Volume held, Pattern mode", playlist ({ .rack = true, .gesture = dragGesture (rackKnob, { rackKnob.translated (0.0f, -20.0f) }, leftButton, false) }));
    // The fader a finger brings up: left up after a tap, held, and on the
    // rows at the top and the bottom of the window.
    const auto tapKnob = [&] (int row) { return Gesture { { Step::down, knobIn (row), leftButton }, { Step::up, knobIn (row), {} } }; };
    story.add ("Volume fader", playlist ({ .meters = true, .gesture = tapKnob (3), .volumePopup = true, .height = 480 }));
    story.add ("Volume fader, first row", playlist ({ .generators = 12, .japanese = true, .levels = true, .meters = true, .recording = true, .gesture = tapKnob (0), .volumePopup = true, .width = 1180, .height = 640 }));
    story.add ("Volume fader, iPad size", playlist ({ .generators = 12, .longNames = true, .muteSolo = true, .meters = true, .expandFirstRow = true, .gesture = tapKnob (7), .volumePopup = true, .width = 1180, .height = 640 }));
    story.add ("Volume held, Esc", playlist ({ .gesture = turnUp + escape }));

    story.add ("Row dragged by its name", playlist ({ .dragRow = 1 }));
    story.add ("Row dropped", playlist ({ .dragRow = 2 }));
    story.add ("Clip hovered", playlist ({ .hoverClip = true }));
    story.add ("Pattern length dragged", playlist ({ .dragPatternEdge = true }));
    story.add ("Pattern length drag, Esc", playlist ({ .dragPatternEdge = true, .thenEscape = true }));

    // The drags, each played in with synthesised mouse events and shown let go
    // -- or held, where what it draws while held is the point. The song is
    // made without an undo manager, so a variant ending in undo shows exactly
    // what one step takes back of the gesture: all of it, or the snapshot
    // differs from the plain arrangement.
    //
    // The first row's verse (beats 0-4) carried a bar later, into the gap.
    const auto moveFirstClip = dragGesture ({ beatX (2), rowMid (0) }, { { beatX (4), rowMid (0) }, { beatX (6), rowMid (0) } }, leftButton);
    story.add ("Clip moved", playlist ({ .gesture = moveFirstClip }));
    story.add ("Clip moved, undone", playlist ({ .gesture = moveFirstClip + undoOnce }));
    story.add ("Clip move, Esc", playlist ({ .gesture = dragGesture ({ beatX (2), rowMid (0) }, { { beatX (6), rowMid (0) } }, leftButton, false) + escape }));
    // A sampler's clip is still a pattern clip, so this one keeps to bars too.
    story.add ("Clip moved with the select tool", playlist ({ .selectTool = true, .gesture = dragGesture ({ beatX (5), rowMid (2) }, { { beatX (11), rowMid (2) } }, leftButton) }));

    const auto duplicateFirstClip = dragGesture ({ beatX (2), rowMid (0) }, { { beatX (6), rowMid (0) } }, commandLeft);
    story.add ("Clip duplicated", playlist ({ .gesture = duplicateFirstClip }));
    story.add ("Clip duplicated, undone", playlist ({ .gesture = duplicateFirstClip + undoOnce }));
    story.add ("Duplicate drag, key let go", playlist ({ .gesture = dragGesture ({ beatX (2), rowMid (0) }, { { beatX (6), rowMid (0) } }, commandLeft, false)
                                                                      + Gesture { { Step::modifiers, {}, leftButton } }
                                                                      + releaseAt ({ beatX (6), rowMid (0) }) }));

    // ⌘ on the grip of the second row's verse (beats 4-12): the placement
    // itself, cut to a bar. Without ⌘, the pattern's length.
    const auto trimSecondRow = dragGesture ({ beatX (12) - 3.0f, rowMid (1) }, { { beatX (10), rowMid (1) }, { beatX (8), rowMid (1) } }, commandLeft);
    story.add ("Clip trimmed", playlist ({ .gesture = trimSecondRow }));
    story.add ("Clip trimmed, undone", playlist ({ .gesture = trimSecondRow + undoOnce }));
    const auto patternLength = dragGesture ({ beatX (12) - 3.0f, rowMid (1) }, { { beatX (8), rowMid (1) } }, leftButton);
    story.add ("Pattern length let go", playlist ({ .gesture = patternLength }));
    story.add ("Pattern length let go, undone", playlist ({ .gesture = patternLength + undoOnce }));

    // From the first row's empty bar (beats 4-8) on to the next gap.
    const auto paintAcross = dragGesture ({ beatX (5), rowMid (0) }, { { beatX (12), rowMid (0) }, { beatX (21), rowMid (0) } }, leftButton);
    story.add ("Painted across", playlist ({ .gesture = paintAcross }));
    story.add ("Painted across, undone", playlist ({ .gesture = paintAcross + undoOnce }));
    story.add ("Paint, Esc", playlist ({ .gesture = dragGesture ({ beatX (5), rowMid (0) }, { { beatX (21), rowMid (0) } }, leftButton, false) + escape }));

    const auto eraseAcross = dragGesture ({ beatX (6), rowMid (1) }, { { beatX (18), rowMid (1) }, { beatX (30), rowMid (1) } }, rightButton);
    story.add ("Erased across", playlist ({ .gesture = eraseAcross }));
    story.add ("Erased across, undone", playlist ({ .gesture = eraseAcross + undoOnce }));

    // The select tool from the first row's empty bar down over three rows.
    story.add ("Rubber band held", playlist ({ .selectTool = true, .gesture = dragGesture ({ beatX (5), rowMid (0) }, { { beatX (14), rowMid (1) }, { beatX (30), rowMid (2) } }, leftButton, false) }));
    story.add ("Rubber band let go", playlist ({ .selectTool = true, .gesture = dragGesture ({ beatX (5), rowMid (0) }, { { beatX (30), rowMid (2) } }, leftButton) }));
    story.add ("Rubber band adding, Esc", playlist ({ .selectClip = true, .selectTool = true, .gesture = dragGesture ({ beatX (5), rowMid (0) }, { { beatX (30), rowMid (2) } }, commandLeft, false) + escape }));
    story.add ("Shift-band from a clip", playlist ({ .gesture = dragGesture ({ beatX (2), rowMid (0) }, { { beatX (30), rowMid (1) } }, shiftLeft) }));
    story.add ("Shift-click on a clip", playlist ({ .gesture = dragGesture ({ beatX (2), rowMid (0) }, {}, shiftLeft) }));
    story.add ("Command-click on a selected clip", playlist ({ .selectClip = true, .selectTool = true, .gesture = dragGesture ({ beatX (2), rowMid (0) }, {}, commandLeft) }));

    story.add ("Loop dragged", playlist ({ .gesture = dragGesture ({ beatX (9), rulerMid() }, { { beatX (16), rulerMid() }, { beatX (25), rulerMid() } }, leftButton) }));
    story.add ("Loop end dragged", playlist ({ .markers = true, .gesture = dragGesture ({ beatX (32), rulerMid() }, { { beatX (41), rulerMid() } }, leftButton) }));
    story.add ("Loop dragged, undone", playlist ({ .markers = true, .gesture = dragGesture ({ beatX (9), rulerMid() }, { { beatX (25), rulerMid() } }, leftButton) + undoOnce }));

    story.add ("Tempo change dragged", playlist ({ .markers = true, .gesture = dragGesture ({ beatX (32) + 4.0f, markerLaneMid() }, { { beatX (34) + 4.0f, markerLaneMid() }, { beatX (37) + 4.0f, markerLaneMid() } }, leftButton) }));
    story.add ("Metre change held", playlist ({ .markers = true, .gesture = dragGesture ({ beatX (48) + 4.0f, markerLaneMid() }, { { beatX (57) + 4.0f, markerLaneMid() } }, leftButton, false) }));
    story.add ("Metre change dragged, undone", playlist ({ .markers = true, .gesture = dragGesture ({ beatX (48) + 4.0f, markerLaneMid() }, { { beatX (57) + 4.0f, markerLaneMid() } }, leftButton) + undoOnce }));

    // A press on the first row's empty lane adds a point and picks it up.
    const auto lanePoint = dragGesture ({ beatX (10), laneY (0, 30.0f) }, { { beatX (12), laneY (0, 20.0f) }, { beatX (14), laneY (0, 8.0f) } }, leftButton, false);
    story.add ("Automation point held", playlist ({ .expandFirstRow = true, .gesture = lanePoint }));
    story.add ("Automation point let go", playlist ({ .expandFirstRow = true, .gesture = lanePoint + releaseAt ({ beatX (14), laneY (0, 8.0f) }) }));
    story.add ("Automation point, undone", playlist ({ .expandFirstRow = true, .gesture = lanePoint + releaseAt ({ beatX (14), laneY (0, 8.0f) }) + undoOnce }));
    story.add ("Automation point, Esc", playlist ({ .expandFirstRow = true, .gesture = lanePoint + escape }));

    story.add ("Flipbook range held", playlist ({ .generators = 3, .visualRow = true, .gesture = dragGesture ({ beatX (5), rowMid (3) }, { { beatX (9), rowMid (3) }, { beatX (14.5), rowMid (3) } }, leftButton, false) }));
    story.add ("Flipbook click held", playlist ({ .generators = 3, .visualRow = true, .gesture = dragGesture ({ beatX (5), rowMid (3) }, { { beatX (5.1), rowMid (3) } }, leftButton, false) }));

    const Gesture nudgeRight { { Step::key, {}, {}, juce::KeyPress::rightKey } };
    story.add ("Clip nudged", playlist ({ .selectClip = true, .selectTool = true, .gesture = nudgeRight + nudgeRight }));
    story.add ("Clip nudged, undone", playlist ({ .selectClip = true, .selectTool = true, .gesture = nudgeRight + undoOnce }));
    story.add ("Row dropped, undone", playlist ({ .dragRow = 2, .gesture = undoOnce }));

    story.add ("Zoomed out, narrow clips", playlist ({ .selectClip = true, .selectTool = true, .zoomedOut = true }));
    story.add ("Corner tapped", playlist ({ .tapCorner = true, .selectTool = true }));
    story.add ("Tempo, metre and loop", playlist ({ .markers = true }));
    story.add ("Pattern mode (rack)", playlist ({ .rack = true, .playhead = 2.0 }));
    story.add ("Pattern mode, row tapped", playlist ({ .rack = true, .tapRow = true }));
    story.add ("Many generators", playlist ({ .generators = 16, .height = 600 }));
    story.add ("Long names", playlist ({ .longNames = true }));
    story.add ("Japanese names", playlist ({ .japanese = true }));
    // Scrolled right: the first bars pass under the pinned names, and the
    // marker lane and ruler must pass under the corner above them too.
    story.add ("Scrolled right", playlist ({ .markers = true, .playhead = 10.0, .scrollX = 66 }));
    story.add ("Scrolled right, loop", playlist ({ .markers = true, .scrollX = 250 }));
    // Too short for a tall ruler: the rows get its extra.
    story.add ("Short", playlist ({ .markers = true, .playhead = 10.0, .height = 230 }));
    story.add ("Narrow", playlist ({ .width = 480, .height = 360 }));
    story.add ("Wide", playlist ({ .generators = 8, .width = 1800, .height = 520 }));
}

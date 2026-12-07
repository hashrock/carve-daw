// The playlist: generators down the side, their pattern clips along time,
// the marker lane and ruler over them. A song is made here, as the Singer
// stories make one; the playlist sits in a viewport, as MainComponent hosts it.

#include "app/PlaylistComponent.h"
#include "playground/Story.h"

using namespace carve;
using app::PlaylistComponent;

namespace
{
    struct PlaylistOptions
    {
        int generators = 5;          // 0: an empty song
        bool clips = true;
        bool longNames = false;
        bool japanese = false;       // generator and pattern names
        bool muteSolo = false;
        bool markers = false;        // tempo and time-signature changes, a loop range
        bool selectClip = false;
        bool hoverClip = false;      // the pointer over a clip on the second row
        bool tapCorner = false;      // touch: a tap on an unselected clip's chevron corner
        bool rack = false;           // Pattern mode
        bool tapRow = false;         // Pattern mode: a tap on the second row's band (touch: its bar)
        bool selectTool = false;
        int dragRow = 0;             // the first row's label: 1 held over the gap under the third, 2 dropped there
        bool dragPatternEdge = false; // the second row's first clip's grip held, a bar in: the pattern-length hint
        bool thenEscape = false;     // ...and Esc pressed while it is held: the drag taken back
        double playhead = -1.0;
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
                    if (i == 2) generator.setSoloed (true, nullptr);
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

            if (options.markers)
            {
                song.addTempoChange (32.0, 140.0, nullptr);
                song.addTimeSigChange (48.0, { 3, 4 }, nullptr);
                song.setLoopRange (16.0, 32.0, nullptr);
            }

            playlist.setSong (song);

            if (options.generators > 0)
            {
                const auto first = song.getGenerator (0);
                playlist.setSelection (first.getId(), first.getNumPatterns() > 0 ? first.getPattern (0).getId() : juce::String());
            }

            if (options.selectTool)
                playlist.setTool (PlaylistComponent::Tool::select);

            if (options.rack)
                playlist.setRack (true, current, longest);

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

            // A click on the first row's first clip: the selection is the
            // playlist's own, reached only through the mouse.
            if (options.selectClip && ! clicked && options.generators > 0)
            {
                clicked = true;
                // The playlist's private layout constants (toolbar, marker
                // lane, ruler, half a row; the label column, two beats in).
                // Change with PlaylistComponent.h if it moves them.
                const auto y = app::toolStrip::height + 20 + 20 + 44 / 2;
                const auto x = 120 + (int) (2.0 * 14.0);
                carve::playground::clickAt (playlist, { x, y });
            }

            // A finger on the top-right corner of the first clip, where a
            // selected clip's chevron is. Not selected, so the chevron is not
            // drawn and must not answer: the tap selects the clip instead.
            // Only in the touch build; a mouse click there opens the pattern
            // menu, which a snapshot cannot show, so the desktop build taps
            // the clip's middle and shows the same selection.
            if (options.tapCorner && ! clicked && options.generators > 0)
            {
                clicked = true;
                const auto y = app::toolStrip::height + 20 + 20 + (app::isTouchUi ? 8 : 44 / 2);
                const auto x = 120 + (app::isTouchUi ? 4 * 14 - 3 - 7 : 2 * 14);
                carve::playground::clickAt (playlist, { x, y });
            }

            // A tap on the second row's pattern, well away from its pill: on
            // a touch screen the bar that opens it comes up under the row.
            if (options.tapRow && ! clicked && options.generators > 1)
            {
                clicked = true;
                carve::playground::clickAt (playlist, { 120 + 300, app::toolStrip::height + 20 + 44 + 44 / 2 });
            }

            // The first row's name pressed and carried down: held over the gap
            // under the third row, or let go there.
            if (options.dragRow > 0 && ! clicked && options.generators > 3)
            {
                clicked = true;
                const auto x = 40.0f;
                const auto top = (float) (app::toolStrip::height + 20 + 20);
                const auto from = juce::Point<float> (x, top + 22.0f);
                const auto to = juce::Point<float> (x, top + 3.0f * 44.0f - 6.0f);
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
                const auto y = (float) (app::toolStrip::height + 40 + 44 + 22);
                const auto from = juce::Point<float> (120.0f + 12.0f * 14.0f - 3.0f, y);
                const auto to = juce::Point<float> (120.0f + 8.0f * 14.0f, y);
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

            // The pointer resting on a clip that is not selected: its chevron
            // and grip show only then.
            if (options.hoverClip && ! hovered && options.generators > 1)
            {
                hovered = true;
                const auto at = juce::Point<float> (120.0f + 6.0f * 14.0f, app::toolStrip::height + 40 + 44 + 22);
                const auto now = juce::Time::getCurrentTime();
                const juce::MouseEvent move (juce::Desktop::getInstance().getMainMouseSource(), at, {},
                                             juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                             &playlist, &playlist, now, at, now, 0, false);
                playlist.mouseMove (move);
            }
        }

    private:
        PlaylistOptions options;
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        PlaylistComponent playlist { undo };
        juce::Viewport viewport;
        juce::String firstClipGenerator;
        bool clicked = false;
        bool hovered = false;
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
    story.add ("Arrangement", playlist ({ .playhead = 10.0 }));
    story.add ("Clip selected", playlist ({ .selectTool = true, .selectClip = true }));
    story.add ("Mute and solo", playlist ({ .muteSolo = true }));
    story.add ("Row dragged by its name", playlist ({ .dragRow = 1 }));
    story.add ("Row dropped", playlist ({ .dragRow = 2 }));
    story.add ("Clip hovered", playlist ({ .hoverClip = true }));
    story.add ("Pattern length dragged", playlist ({ .dragPatternEdge = true }));
    story.add ("Pattern length drag, Esc", playlist ({ .dragPatternEdge = true, .thenEscape = true }));
    story.add ("Corner tapped", playlist ({ .tapCorner = true, .selectTool = true }));
    story.add ("Tempo, metre and loop", playlist ({ .markers = true }));
    story.add ("Pattern mode (rack)", playlist ({ .rack = true, .playhead = 2.0 }));
    story.add ("Pattern mode, row tapped", playlist ({ .rack = true, .tapRow = true }));
    story.add ("Many generators", playlist ({ .generators = 16, .height = 600 }));
    story.add ("Long names", playlist ({ .longNames = true }));
    story.add ("Japanese names", playlist ({ .japanese = true }));
    story.add ("Narrow", playlist ({ .width = 480, .height = 360 }));
    story.add ("Wide", playlist ({ .generators = 8, .width = 1800, .height = 520 }));
}

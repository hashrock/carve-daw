// The main window on a phone (PhoneLayout), as MainComponent lays it out
// there: the Playlist, the Piano Roll of a clip opened from it, and the
// details as a sheet.

#include "app/ClipPropertiesPanel.h"
#include "app/DetailsPane.h"
#include "app/PatternPicker.h"
#include "app/PhoneLayout.h"
#include "app/PianoRollRuler.h"
#include "app/PianoRollWindow.h"
#include "app/PlaylistComponent.h"
#include "app/PlaylistEmptyHint.h"
#include "app/TrackPanel.h"
#include "app/TransportBar.h"
#include "playground/Story.h"
#include "playground/StoryData.h"

using namespace carve;
using namespace carve::app;

namespace
{
    struct PhoneOptions
    {
        PhoneView view = PhoneView::playlist;
        bool sheet = false;
        bool lane = false;    // the pitch tool, and the velocity lane under it
        bool empty = false;
        bool pattern = false;    // Pattern mode, so the rack
        bool lyrics = false;     // the lyrics panel open on the roll
        bool length = false;     // scrolled to the pattern's end, the length panel open on its handle
        bool recording = false;  // onto the audio track, and it selected
        bool video = false;      // a video track, and the one selected
        bool modelled = false;   // tracks named as the app names the modelled instruments
        double selectAtZoom = 0.0;   // the first clip selected, at this much of the zoom it opens at
        int width = 362, height = 779;   // an iPhone's 390 x 844 inside the window's margins
        bool load = false;           // the CPU load under the song's name
    };

    class PhoneHarness : public juce::Component
    {
    public:
        explicit PhoneHarness (PhoneOptions o) : options (o), details (o.sheet)
        {
            std::optional<model::Generator> singer;
            std::optional<model::Pattern> verse;

            if (o.modelled)
                for (const auto& [name, type] : { std::pair { "Modelled Piano 1", model::Generator::pianoType },
                                                 std::pair { "Modelled Bass 2", model::Generator::bassModelType },
                                                 std::pair { "Modelled Voice (JP) 3", model::Generator::vocalModelType },
                                                 std::pair { "Modelled Voice (EN) 4", model::Generator::vocalModelEnType } })
                    song.addGenerator (name, type, nullptr);

            if (! o.empty)
            {
                singer = song.addGenerator (juce::String::fromUTF8 ("メイン"), model::Generator::utauType, nullptr);
                verse = singer->addPattern (juce::String::fromUTF8 ("Aメロ"), 16.0, nullptr);

                for (auto& n : carve::playground::sakura)
                    verse->addNote (n.start, n.length, n.pitch, 100, nullptr).setLyric (juce::String::fromUTF8 (n.lyric), nullptr);

                song.getPlaylist().addClip (*singer, *verse, 0.0, nullptr);
                song.getPlaylist().addClip (*singer, *verse, 16.0, nullptr);
                song.addGenerator (juce::String::fromUTF8 ("伴奏"), model::Generator::audioType, nullptr);

                auto bass = song.addGenerator ("Long bass track name", model::Generator::utauType, nullptr);
                auto riff = bass.addPattern ("Riff", 4.0, nullptr);

                for (int i = 0; i < 8; ++i)
                    riff.addNote (i * 0.5, 0.45, i % 4 == 3 ? 47 : 40, 100, nullptr);

                song.getPlaylist().addClip (bass, riff, 0.0, nullptr).setLength (16.0, nullptr);
            }

            auto selected = singer ? singer->getId() : juce::String();

            if (o.video)
                selected = song.addGenerator ("Video", model::Generator::visualSamplerType, nullptr).getId();

            if (o.recording)
                selected = song.getGenerator (1).getId();

            bar.setSong (song);
            bar.setPhoneLayout (true);
            if (o.load)
                bar.setAudioLoadSource ([] { return AudioLoad { 0.42, 0 }; });
            bar.setPatternMode (o.pattern);
            bar.setDocumentState (juce::String::fromUTF8 ("さくら"), true);
            bar.setPropertiesShown (o.sheet);
            bar.setPhoneRollTitle (o.view == PhoneView::pianoRoll ? singer->getName() : juce::String());
            playlist.setCompact (true);

            playlist.setSong (song);
            playlist.setSelection (selected, verse && ! o.video ? verse->getId() : juce::String());
            viewport.setViewedComponent (&playlist, false);

            if (isTouchUi)
                playlist.setToolbarLead (bar.getPlayModeSwitch());

            if (o.pattern && singer)
                playlist.setRack (true, { { singer->getId(), verse->getId() } }, 16.0);

            picker.setFromGenerator (singer, verse ? verse->getId() : juce::String());
            roll.setToolbarLead (&picker, PatternPicker::preferredWidth);
            roll.setCompact (true);
            roll.setSong (song);
            roll.setShowsLyrics (singer.has_value());
            roll.setSingingVoice ([] { return std::optional<PianoRollComponent::SingingVoice> (
                                                  model::singing::LineVoice { 0.3, 5.5, 40.0 }); });
            roll.setPattern (verse);

            if (o.lane)
            {
                roll.setLaneShown (true);
                roll.setTool (PianoRollComponent::Tool::pitch);
            }


            if (o.recording)
            {
                bar.setRecords (TransportBar::Records::audio);
                bar.setRecording (true);
                playlist.setTake ({ selected, 4.0 });
                playlist.setPlayheadBeats (11.0);
            }

            trackPanel.setSong (song);
            trackPanel.setGenerator (selected);
            clipPanel.setSong (song);
            pane.show (singer ? DetailsPane::Shows::track : DetailsPane::Shows::clip);

            addAndMakeVisible (bar);
            addChildComponent (viewport);
            addChildComponent (hint);
            addChildComponent (roll);
            viewport.setVisible (o.view == PhoneView::playlist);
            roll.setVisible (o.view == PhoneView::pianoRoll);
            addChildComponent (pane);
            pane.setVisible (o.sheet);
            addAndMakeVisible (bar.getTransportStrip());
            setSize (o.width, o.height);
        }

        ~PhoneHarness() override  { viewport.setViewedComponent (nullptr, false); }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff1e1e22)); }

        void resized() override
        {
            const auto places = PhoneLayout::layOut ({ .area = getLocalBounds(), .topBarHeight = TransportBar::preferredHeight,
                                                       .details = details });
            bar.setBounds (places.topBar);
            viewport.setBounds (places.view);
            playlist.hostViewportResized();
            roll.setBounds (places.view);
            roll.scrollToContent();
            pane.setBounds (places.sheet);

            if (options.lyrics && ! std::exchange (lyricsShown, true))
                roll.showLyricsPanel();

            if (options.length)
                showEnd();

            if (const auto zoom = std::exchange (options.selectAtZoom, 0.0); zoom > 0.0)
            {
                playlist.mouseMagnify ({ juce::Desktop::getInstance().getMainMouseSource(), {}, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                         &playlist, &playlist, {}, {}, {}, 0, false }, (float) zoom);
                playlist.setTool (PlaylistComponent::Tool::select);
                // Low on the clip, clear of what a selected one has at its corner.
                carve::playground::clickAt (playlist, { 90, 185 });
            }

            bar.getTransportStrip().setBounds (places.transport);

            if (options.empty && options.view == PhoneView::playlist)
            {
                hint.setBounds (places.view.withTrimmedTop (playlist.getContentHeight() + 8));
                hint.setState (PlaylistEmptyHint::State::noGenerators);
            }
        }

    private:
        // A tap on the handle, as a finger's.
        void showEnd()
        {
            juce::Timer::callAfterDelay (50, [safe = juce::Component::SafePointer (this)]
            {
                if (safe == nullptr)
                    return;

                for (auto* child : safe->roll.getChildren())
                    if (auto* view = dynamic_cast<juce::Viewport*> (child); view != nullptr && view->isVisible())
                        view->setViewPosition (view->getViewedComponent()->getWidth(), view->getViewPositionY());

                for (auto* child : safe->roll.getChildren())
                    if (auto* strip = dynamic_cast<PianoRollRuler*> (child))
                        carve::playground::clickAt (*strip, { strip->getWidth() - 30, strip->getHeight() / 2 });
            });
        }

        PhoneOptions options;
        bool lyricsShown = false;
        PaneSlide details;
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        TransportBar bar { song, undo };
        PlaylistComponent playlist { undo };
        juce::Viewport viewport;
        PlaylistEmptyHint hint;
        PatternPicker picker;   // before the roll, whose toolbar it is in
        PianoRollContent roll { undo };
        ClipPropertiesPanel clipPanel { undo };
        TrackPanel trackPanel { undo };
        DetailsPane pane { clipPanel, trackPanel };
    };

    carve::playground::Factory phone (PhoneOptions o)
    {
        return [o] { return std::make_unique<PhoneHarness> (o); };
    }
}

CARVE_STORY ("Song", "Phone")
{
    story.add ("Playlist", phone ({}));
    story.add ("CPU load", phone ({ .width = 320, .height = 600, .load = true }));
    story.add ("Recording", phone ({ .recording = true }));
    story.add ("Piano Roll", phone ({ .view = PhoneView::pianoRoll }));
    story.add ("Pitch and velocity", phone ({ .view = PhoneView::pianoRoll, .lane = true }));
    story.add ("Lyrics panel", phone ({ .view = PhoneView::pianoRoll, .lyrics = true }));
    story.add ("Small phone, Lyrics panel", phone ({ .view = PhoneView::pianoRoll, .lyrics = true, .width = 320, .height = 600 }));
    story.add ("Pattern length", phone ({ .view = PhoneView::pianoRoll, .length = true }));
    story.add ("Details", phone ({ .sheet = true }));
    story.add ("Details of a video track", phone ({ .sheet = true, .video = true }));
    story.add ("Empty song", phone ({ .empty = true }));
    story.add ("Clip selected", phone ({ .selectAtZoom = 1.0 }));
    story.add ("Clip selected, one bar wide", phone ({ .selectAtZoom = 0.25 }));
    story.add ("Clip selected, narrowest", phone ({ .selectAtZoom = 0.15 }));
    story.add ("Pattern mode", phone ({ .pattern = true }));
    story.add ("Modelled instruments", phone ({ .empty = true, .modelled = true }));
    story.add ("Small phone, Playlist", phone ({ .width = 320, .height = 600 }));
    story.add ("Small phone, Piano Roll", phone ({ .view = PhoneView::pianoRoll, .width = 320, .height = 600 }));
}

// The main window on a phone (PhoneLayout), as MainComponent lays it out
// there: the Playlist, the Piano Roll of a clip opened from it, and the
// details as a sheet.

#include "app/ClipPropertiesPanel.h"
#include "app/DetailsPane.h"
#include "app/PatternPicker.h"
#include "app/PhoneLayout.h"
#include "app/PianoRollWindow.h"
#include "app/PlaylistComponent.h"
#include "app/PlaylistEmptyHint.h"
#include "app/TrackPanel.h"
#include "app/TransportBar.h"
#include "app/WindowTabs.h"
#include "playground/Story.h"
#include "playground/StoryData.h"
#include "playground/WindowPlace.h"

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
        bool window = false;     // one is up: its place, and a blank for its tabs
        int width = 362, height = 779;   // an iPhone's 390 x 844 inside the window's margins
    };

    class PhoneHarness : public juce::Component
    {
    public:
        explicit PhoneHarness (PhoneOptions o) : options (o), details (o.sheet)
        {
            std::optional<model::Generator> singer;
            std::optional<model::Pattern> verse;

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

            bar.setSong (song);
            bar.setPhoneLayout (true);
            bar.setPatternMode (o.pattern);
            bar.setDocumentState (juce::String::fromUTF8 ("さくら"), true);
            bar.setPropertiesShown (o.sheet);
            bar.setPhoneRollTitle (o.view == PhoneView::pianoRoll ? singer->getName() : juce::String());
            playlist.setCompact (true);

            playlist.setSong (song);
            playlist.setSelection (singer ? singer->getId() : juce::String(), verse ? verse->getId() : juce::String());
            viewport.setViewedComponent (&playlist, false);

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


            trackPanel.setSong (song);
            trackPanel.setGenerator (singer ? singer->getId() : juce::String());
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
            addAndMakeVisible (bar.getModeRow());
            addChildComponent (window);
            window.setVisible (o.window);
            setSize (o.width, o.height);
        }

        ~PhoneHarness() override  { viewport.setViewedComponent (nullptr, false); }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff1e1e22)); }

        void resized() override
        {
            const auto places = PhoneLayout::layOut ({ .area = getLocalBounds(), .topBarHeight = TransportBar::preferredHeight,
                                                       .tabsHeight = options.window ? WindowTabs::preferredHeight : 0,
                                                       .modeRowHeight = TransportBar::modeRowHeight,
                                                       .windowUp = options.window, .details = details });
            bar.setBounds (places.topBar);
            bar.getModeRow().setBounds (places.modeRow);
            window.setBounds (places.window);
            viewport.setBounds (places.view);
            playlist.hostViewportResized();
            roll.setBounds (places.view);
            roll.scrollToContent();
            pane.setBounds (places.sheet);
            bar.getTransportStrip().setBounds (places.transport);

            if (options.empty && options.view == PhoneView::playlist)
            {
                hint.setBounds (places.view.withTrimmedTop (playlist.getContentHeight() + 8));
                hint.setState (PlaylistEmptyHint::State::noGenerators);
            }
        }

    private:
        PhoneOptions options;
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
        carve::playground::WindowPlace window;
    };

    carve::playground::Factory phone (PhoneOptions o)
    {
        return [o] { return std::make_unique<PhoneHarness> (o); };
    }
}

CARVE_STORY ("Song", "Phone")
{
    story.add ("Playlist", phone ({}));
    story.add ("Piano Roll", phone ({ .view = PhoneView::pianoRoll }));
    story.add ("Pitch and velocity", phone ({ .view = PhoneView::pianoRoll, .lane = true }));
    story.add ("Details", phone ({ .sheet = true }));
    story.add ("Empty song", phone ({ .empty = true }));
    story.add ("Pattern mode", phone ({ .pattern = true }));
    story.add ("A window up", phone ({ .window = true }));
    story.add ("Small phone, Playlist", phone ({ .width = 320, .height = 600 }));
    story.add ("Small phone, Piano Roll", phone ({ .view = PhoneView::pianoRoll, .width = 320, .height = 600 }));
}

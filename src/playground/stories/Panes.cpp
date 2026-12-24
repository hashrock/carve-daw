// The main window under its transport bar, as MainComponent lays it out
// (SongPanes): the browser, the playlist and the details, out, away and on
// their way.

#include "app/AppSettings.h"
#include "app/ClipPropertiesPanel.h"
#include "app/DetailsPane.h"
#include "app/PlaylistComponent.h"
#include "app/SampleBrowser.h"
#include "app/SongPanes.h"
#include "app/TrackPanel.h"
#include "app/TransportBar.h"
#include "playground/Story.h"
#include "playground/WindowPlace.h"

using namespace carve;
using namespace carve::app;

namespace
{
    struct PaneOptions
    {
        int width = 1320, height = 640;
        bool browser = true, details = true;
        double openedMsAgo = PaneSlide::fullMs;   // both, or on their way there
        bool clip = false;
        bool window = false;   // one is up, in the playlist's place
    };

    class PanesHarness : public juce::Component
    {
    public:
        explicit PanesHarness (PaneOptions o)
        {
            for (auto [slide, out] : { std::pair { &browserSlide, o.browser }, std::pair { &detailsSlide, o.details } })
            {
                slide->setOpen (out, true, 0.0);
                slide->advance (o.openedMsAgo);
            }

            const char* names[] { "Drums", "Bass", "Keys", "Lead" };
            for (int i = 0; i < 4; ++i)
            {
                auto track = song.addGenerator (names[i], model::Generator::synthType, nullptr);
                auto verse = track.addPattern ("Verse", 8.0, nullptr);
                for (int step = 0; step < 16; ++step)
                    verse.addNote (step * 0.5, 0.25, 48 + (step * 5 + i * 3) % 24, 100, nullptr);
                for (int at = i % 2; at < 8; at += 2)
                    song.getPlaylist().addClip (track, verse, at * 8.0, nullptr);
            }
            auto vocals = song.addGenerator ("Vocals", model::Generator::audioType, nullptr);
            const auto placed = song.getPlaylist().addAudioClip (vocals, juce::File ("/Volumes/Old Drive/take 3.wav"), 8.0, 16.0, nullptr);

            playlist.setSong (song);
            playlist.setSelection (vocals.getId(), {});
            viewport.setViewedComponent (&playlist, false);
            trackPanel.setSong (song);
            trackPanel.setGenerator (vocals.getId());
            clipPanel.setSong (song);

            if (o.clip)
                clipPanel.setSelection ({ model::PlaylistItem (placed.state) });

            details.show (o.clip ? DetailsPane::Shows::clip : DetailsPane::Shows::track);
            bar.setBrowserShown (o.browser);
            bar.setPropertiesShown (o.details);

            addAndMakeVisible (bar);
            addAndMakeVisible (viewport);
            addAndMakeVisible (bar.getTransportStrip());

            if (isTouchUi)
                addAndMakeVisible (bar.getModeRow());

            addChildComponent (window);
            window.setVisible (o.window);
            addChildComponent (browser);
            addChildComponent (details);
            browser.setVisible (browserSlide.isPresent());
            details.setVisible (detailsSlide.isPresent());
            setSize (o.width, o.height);
        }

        ~PanesHarness() override  { viewport.setViewedComponent (nullptr, false); }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff1e1e22)); }

        void resized() override
        {
            auto area = getLocalBounds();
            bar.setBounds (area.removeFromTop (bar.getHeightForWidth (area.getWidth())));

            const auto panes = SongPanes::layOut ({ .area = area, .browser = browserSlide, .details = detailsSlide,
                                                    .stripWidth = bar.getTransportStripWidth(),
                                                    .stripHeight = bar.getTransportStripHeight (area.getWidth()),
                                                    .modeRowHeight = TransportBar::modeRowHeight });
            browser.setBounds (panes.browser);
            details.setBounds (panes.details);
            bar.getTransportStrip().setBounds (panes.stripInToolbar && window.isVisible() ? panes.strip.withWidth (panes.playlist.getWidth()) : panes.strip);
            bar.getModeRow().setBounds (panes.modeRow);
            window.setBounds (panes.window);
            playlist.setToolbarInset (panes.stripInToolbar ? panes.strip.getWidth() : 0);
            playlist.setGapUnderToolbar (panes.stripInToolbar ? TransportBar::modeRowHeight : 0);
            viewport.setBounds (panes.playlist);
            playlist.hostViewportResized();
        }

    private:
        PaneSlide browserSlide { false }, detailsSlide { false };
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        juce::AudioDeviceManager devices;
        TransportBar bar { song, undo };
        PlaylistComponent playlist { undo };
        juce::Viewport viewport;
        SampleBrowser browser { devices };
        ClipPropertiesPanel clipPanel { undo };
        TrackPanel trackPanel { undo };
        DetailsPane details { clipPanel, trackPanel };
        carve::playground::WindowPlace window;
    };

    carve::playground::Factory panes (PaneOptions o)
    {
        return [o] { return std::make_unique<PanesHarness> (o); };
    }
}

CARVE_STORY ("Song", "Panes")
{
    story.add ("Both out", panes ({}));
    story.add ("Both away", panes ({ .browser = false, .details = false }));
    story.add ("On their way", panes ({ .openedMsAgo = 40.0 }));
    story.add ("Clip selected", panes ({ .browser = false, .clip = true }));
    story.add ("Small window, both out", panes ({ .width = 900, .height = 500 }));
    story.add ("iPad, both out", panes ({ .width = 1180, .height = 780 }));
    story.add ("iPad, both away", panes ({ .width = 1180, .height = 780, .browser = false, .details = false }));
    story.add ("iPad, on their way", panes ({ .width = 1180, .height = 780, .openedMsAgo = 40.0 }));
    story.add ("iPad upright, details out", panes ({ .width = 820, .height = 1100, .browser = false }));
    story.add ("iPad upright, both out", panes ({ .width = 820, .height = 1100, .clip = true }));

    if (isTouchUi)
    {
        story.add ("iPad 13, both away", panes ({ .width = 1348, .height = 960, .browser = false, .details = false }));
        story.add ("iPad, a window up", panes ({ .width = 1180, .height = 780, .window = true }));
        story.add ("iPad 13, a window up", panes ({ .width = 1348, .height = 960, .browser = false, .details = false, .window = true }));
        story.add ("iPad mini upright", panes ({ .width = 716, .height = 1080, .browser = false, .details = false }));
    }
}

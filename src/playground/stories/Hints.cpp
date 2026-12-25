// The playlist's empty-state hint and the transient message, the two things
// MainComponent lays over the playlist's viewport. Each on the playlist's
// background, at the size the viewport's empty space would give it.

#include "app/ActivityIndicator.h"
#include "app/PlaylistEmptyHint.h"
#include "app/TransientMessage.h"
#include "app/ShortcutHelpBar.h"
#include "playground/Story.h"

using namespace carve::app;

namespace
{
    class HintHarness : public juce::Component
    {
    public:
        HintHarness (PlaylistEmptyHint::State state, int w, int h)
        {
            addAndMakeVisible (hint);
            hint.setState (state);
            setSize (w, h);
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }
        void resized() override  { hint.setBounds (getLocalBounds()); }

        PlaylistEmptyHint hint;
    };

    class MessageHarness : public juce::Component
    {
    public:
        MessageHarness (juce::String text, juce::String button, int w)
        {
            addAndMakeVisible (message);
            setSize (w, w < 480 ? 240 : 120);
            message.setArea (getLocalBounds());
            message.show (text, button, [] {});
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }

        TransientMessage message;
    };

    // The indicator in the bottom right of a playlist-sized space, showing
    // whatever lines it is handed.
    class ActivityHarness : public juce::Component
    {
    public:
        ActivityHarness (std::vector<ActivityIndicator::Activity> lines, int w, int rightInset = 0)
        {
            addChildComponent (indicator);

            for (auto& line : lines)
                indicator.addSource ([line] { return std::optional<ActivityIndicator::Activity> (line); }, 0.0);

            setSize (w, 200);
            indicator.setArea (getLocalBounds(), rightInset);
            indicator.update();
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }

        ActivityIndicator indicator;
    };

    class HelpListHarness : public juce::Component
    {
    public:
        explicit HelpListHarness (std::vector<ShortcutHelpBar::Entry> entries)
            : list (std::move (entries))
        {
            addAndMakeVisible (list);
            setSize (list.getWidth() + 20, list.getHeight() + 20);
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff2a2a30)); }
        void resized() override  { list.setTopLeftPosition (10, 10); }

        ShortcutHelpBar::HelpList list;
    };
}

CARVE_STORY ("Song", "PlaylistEmptyHint")
{
    using S = PlaylistEmptyHint::State;
    story.add ("No generators", [] { return std::make_unique<HintHarness> (S::noGenerators, 1000, 400); });
    story.add ("No generators, short", [] { return std::make_unique<HintHarness> (S::noGenerators, 1000, 160); });
    story.add ("No generators, narrow", [] { return std::make_unique<HintHarness> (S::noGenerators, 420, 300); });
    story.add ("No clips (Song mode)", [] { return std::make_unique<HintHarness> (S::noClips, 1000, 200); });
    story.add ("No clips, narrow", [] { return std::make_unique<HintHarness> (S::noClips, 420, 200); });
}

CARVE_STORY ("Song", "TransientMessage")
{
    story.add ("Text", [] { return std::make_unique<MessageHarness> (TRANS ("No reference track: add one with + Generator > Reference track"), "", 1000); });
    story.add ("With button", [] { return std::make_unique<MessageHarness> (TRANS ("No audio output device, so nothing can be heard"), TRANS ("Settings..."), 1000); });
    const auto refused = []
    {
        return TRANS ("The latest changes are not heard: <error>")
            .replace ("<error>", "track 'Vocals': /Users/someone/Music/Carve/Samples/take 3.wav: No such file or directory (os error 2)");
    };
    const auto leftOut = []
    {
        return TRANS ("Not heard: <tracks>").replace ("<tracks>", "Vocals: " + TRANS ("an audio clip whose file cannot be read"));
    };
    story.add ("Load refused", [refused] { return std::make_unique<MessageHarness> (refused(), TRANS ("Retry"), 1000); });
    story.add ("Load refused, narrow", [refused] { return std::make_unique<MessageHarness> (refused(), TRANS ("Retry"), 480); });
    story.add ("Left out", [leftOut] { return std::make_unique<MessageHarness> (leftOut(), "", 1000); });
    story.add ("Another voicebank, iPhone", []
    {
        return std::make_unique<MessageHarness> (TRANS ("<parts>: <singer> not found, so <voicebank> was loaded instead")
                                                     .replace ("<parts>", "sakura").replace ("<singer>", "Koharune Ami")
                                                     .replace ("<voicebank>", "Koharune Ami VCV Ver.1.10") + "\n" + TRANS ("Backing"),
                                                 TRANS ("Choose Voicebank..."), 362);
    });
    story.add ("Long, narrow", [] { return std::make_unique<MessageHarness> (TRANS ("Nothing to capture: play something on a MIDI keyboard or the computer keyboard (Cmd+K) first"), "", 480); });
}

CARVE_STORY ("Song", "ActivityIndicator")
{
    using A = ActivityIndicator::Activity;
    const auto notes = [] (int done, int total)
    {
        return A { TRANS ("Synthesising notes <done> of <total>").replace ("<done>", juce::String (done))
                                                                   .replace ("<total>", juce::String (total)),
                   (float) done / (float) total };
    };

    story.add ("Singing", [=] { return std::make_unique<ActivityHarness> (std::vector<A> { notes (12, 54) }, 1000); });
    story.add ("Several", [=] { return std::make_unique<ActivityHarness> (std::vector<A> {
        { TRANS ("Importing <file>...").replace ("<file>", "song.mid"), 0.4f },
        notes (40, 54) }, 1000); });
    story.add ("Opening (no progress)", [] { return std::make_unique<ActivityHarness> (std::vector<A> {
        { TRANS ("Opening <file>...").replace ("<file>", ActivityIndicator::shortName ("My Long Song Name With Many Words.carve")), -1.0f } }, 1000); });
    story.add ("Narrow, beside gesture help", [=] { return std::make_unique<ActivityHarness> (std::vector<A> { notes (3, 9) }, 360, 56); });
}

CARVE_STORY ("Bars", "GestureHelpCallout")
{
    story.add ("Playlist", [] { return std::make_unique<HelpListHarness> (std::vector<ShortcutHelpBar::Entry> {
        { "drag", "paint the row's pattern" }, { "double tap", "a clip to edit its pattern" },
        { "long press", "a clip to delete it" }, { "pinch", "zoom" } }); });
    story.add ("Empty", [] { return std::make_unique<HelpListHarness> (std::vector<ShortcutHelpBar::Entry> {}); });
}

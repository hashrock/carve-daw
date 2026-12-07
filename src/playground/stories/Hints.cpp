// The playlist's empty-state hint and the transient message, the two things
// MainComponent lays over the playlist's viewport. Each on the playlist's
// background, at the size the viewport's empty space would give it.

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
            setSize (w, 120);
            message.setArea (getLocalBounds());
            message.show (text, button, [] {});
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }

        TransientMessage message;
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
    story.add ("Long, narrow", [] { return std::make_unique<MessageHarness> (TRANS ("Nothing to capture: play something on a MIDI keyboard or the computer keyboard (Cmd+K) first"), "", 480); });
}

CARVE_STORY ("Bars", "GestureHelpCallout")
{
    story.add ("Playlist", [] { return std::make_unique<HelpListHarness> (std::vector<ShortcutHelpBar::Entry> {
        { "drag", "paint the row's pattern" }, { "double tap", "a clip to edit its pattern" },
        { "long press", "a clip to delete it" }, { "pinch", "zoom" } }); });
    story.add ("Empty", [] { return std::make_unique<HelpListHarness> (std::vector<ShortcutHelpBar::Entry> {}); });
}

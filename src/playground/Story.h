#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

// The UI playground's stories: one component of the app, shown on its own
// with made-up data, in a few states ("variants"). See docs/ui-playground.md.
//
// A story is a function in src/playground/stories/*.cpp. Every .cpp there is
// picked up by the build, so adding one is a file and nothing else:
//
//   #include "playground/Story.h"
//   #include "app/IconButton.h"
//
//   CARVE_STORY ("Controls", "IconButton")
//   {
//       story.add ("Default", []
//       {
//           auto b = std::make_unique<carve::app::IconButton> ("Play", carve::app::Icon::play);
//           b->setSize (40, 32);
//           return b;
//       });
//   }
//
// A variant's factory returns the component at the size it should be shown
// at. A component that has to own something else (an UndoManager, a song, the
// roll a band draws under) is wrapped with `owning`, or in a small component
// of the story's own.
namespace carve::playground
{

using Factory = std::function<std::unique_ptr<juce::Component>()>;

struct Variant
{
    juce::String name;
    Factory make;

    // How long a snapshot waits after making the component before it is
    // drawn: for one that animates into its state (a progress bar eases
    // towards its value) or posts its first layout.
    int settleMs = defaultSettleMs;

    static constexpr int defaultSettleMs = 150;
};

struct Story
{
    juce::String group, name;
    std::vector<Variant> variants;

    // "Group/Name": what --story matches (either the whole or the name alone).
    juce::String getPath() const  { return group + "/" + name; }

    void add (const juce::String& variantName, Factory factory, int settleMs = Variant::defaultSettleMs)
    {
        variants.push_back ({ variantName, std::move (factory), settleMs });
    }
};

// Every story, sorted by group and name.
const std::vector<Story>& allStories();

// Registers a story; returns its index for the static initialiser below.
int registerStory (const juce::String& group, const juce::String& name, std::function<void (Story&)> build);

// A component that keeps `owned` (anything movable) alive as long as itself,
// with `content` filling it. For a component that edits something it does
// not own.
template <typename Owned>
class Owning : public juce::Component
{
public:
    Owned owned;

    template <typename... Args>
    explicit Owning (Args&&... args) : owned (std::forward<Args> (args)...) {}

    void setContent (std::unique_ptr<juce::Component> c)
    {
        content = std::move (c);
        addAndMakeVisible (*content);
        setSize (content->getWidth(), content->getHeight());
    }

    void resized() override
    {
        if (content != nullptr)
            content->setBounds (getLocalBounds());
    }

private:
    std::unique_ptr<juce::Component> content;
};

// A component that lays its children out top to bottom (or left to right) at
// their own sizes, with a gap and a label above each: for a gallery of small
// parts (every icon, every knob size) in one variant.
class Gallery : public juce::Component
{
public:
    explicit Gallery (int columns = 0, int gap = 12) : numColumns (columns), spacing (gap) {}

    juce::Component& add (std::unique_ptr<juce::Component> item, const juce::String& caption = {})
    {
        auto& added = *item;
        addAndMakeVisible (added);
        items.push_back ({ std::move (item), caption, {} });
        layout();
        return added;
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (juce::Colour (0xff8a8a94));
        g.setFont (captionFont());

        for (auto& item : items)
            if (item.caption.isNotEmpty())
                g.drawText (item.caption, item.captionArea, juce::Justification::centredBottom, true);
    }

private:
    struct Item
    {
        std::unique_ptr<juce::Component> component;
        juce::String caption;
        juce::Rectangle<int> captionArea;
    };

    static constexpr int captionHeight = 16;
    static juce::FontOptions captionFont()  { return juce::FontOptions (12.0f); }

    void layout()
    {
        const auto columns = numColumns > 0 ? numColumns : (int) items.size();
        int x = spacing, y = spacing, rowHeight = 0, width = 0;

        for (size_t i = 0; i < items.size(); ++i)
        {
            if (i > 0 && (int) i % columns == 0)
            {
                x = spacing;
                y += rowHeight + spacing;
                rowHeight = 0;
            }

            auto& c = *items[i].component;
            const auto top = items[i].caption.isNotEmpty() ? captionHeight : 0;
            const auto captionWidth = items[i].caption.isEmpty() ? 0
                                    : juce::GlyphArrangement::getStringWidthInt (juce::Font (captionFont()), items[i].caption) + 4;
            const auto cellWidth = juce::jmax (c.getWidth(), captionWidth);
            c.setTopLeftPosition (x + (cellWidth - c.getWidth()) / 2, y + top);
            items[i].captionArea = { x, y, cellWidth, top };
            x += cellWidth + spacing;
            rowHeight = juce::jmax (rowHeight, c.getHeight() + top);
            width = juce::jmax (width, x);
        }

        setSize (width, y + rowHeight + spacing);
    }

    std::vector<Item> items;
    int numColumns, spacing;
};

// A click on a component, as if the mouse had pressed and let go at `at`
// (in its own coordinates): for a variant that shows a state only a click
// gets to -- a tool chosen, a row selected. Goes to whatever child is under
// the point, as a real click would.
inline void clickAt (juce::Component& component, juce::Point<int> at,
                     juce::ModifierKeys modifiers = juce::ModifierKeys::leftButtonModifier)
{
    auto* target = component.getComponentAt (at);

    if (target == nullptr)
        target = &component;

    const auto local = target->getLocalPoint (&component, at).toFloat();
    const auto now = juce::Time::getCurrentTime();
    auto source = juce::Desktop::getInstance().getMainMouseSource();

    const juce::MouseEvent down (source, local, modifiers, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                 target, target, now, local, now, 1, false);
    const juce::MouseEvent up (source, local, modifiers.withoutMouseButtons(), juce::MouseInputSource::defaultPressure,
                               0.0f, 0.0f, 0.0f, 0.0f, target, target, now, local, now, 1, false);
    target->mouseDown (down);
    target->mouseUp (up);
}

} // namespace carve::playground

#define CARVE_STORY_JOIN2(a, b) a##b
#define CARVE_STORY_JOIN(a, b) CARVE_STORY_JOIN2 (a, b)

// Declares a story. The block after it fills `story` (a carve::playground::Story&)
// with variants through story.add (name, factory).
#define CARVE_STORY(groupName, storyName)                                                              \
    static void CARVE_STORY_JOIN (carveStoryBuild_, __LINE__) (carve::playground::Story & story);   \
    [[maybe_unused]] static const int CARVE_STORY_JOIN (carveStoryIndex_, __LINE__) =               \
        carve::playground::registerStory (groupName, storyName, &CARVE_STORY_JOIN (carveStoryBuild_, __LINE__)); \
    static void CARVE_STORY_JOIN (carveStoryBuild_, __LINE__) (carve::playground::Story & story)

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "IconButton.h"
#include "SoundLibrary.h"

namespace carve::app
{

// Text to read and scroll, never to edit: an author's terms. Not a read-only
// TextEditor, whose wrapping measures a line again for every character it
// tries -- a paragraph of Japanese has no spaces to break at, so it is one
// long word to it, and a few kilobytes of terms took over ten seconds on an
// iPad (forty on a Mac) every time a pack was picked. TextLayout wraps it in
// one pass.
class ReadOnlyText : public juce::Component
{
public:
    ReadOnlyText()
    {
        viewport.setViewedComponent (&body, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
    }

    void setText (const juce::String& newText)
    {
        text = newText;
        laidOutWidth = -1;
        relayout();
        viewport.setViewPosition (0, 0);
    }

    void setFont (juce::Font newFont)                 { font = newFont; laidOutWidth = -1; relayout(); }
    void setColours (juce::Colour fill, juce::Colour ink, juce::Colour edge)
    {
        background = fill;
        textColour = ink;
        outline = edge;
        laidOutWidth = -1;
        relayout();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (background);
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        g.setColour (outline);
        g.drawRect (getLocalBounds());
    }

    void resized() override
    {
        viewport.setBounds (getLocalBounds().reduced (1));
        relayout();
    }

private:
    static constexpr int indent = 8;

    // Laid out at the width there is beside a scroll bar, whether one shows
    // or not, so the text does not rewrap as it appears.
    void relayout()
    {
        const auto width = viewport.getWidth() - viewport.getScrollBarThickness() - 2 * indent;

        if (width <= 0 || width == laidOutWidth)
            return;

        laidOutWidth = width;

        juce::AttributedString attributed;
        attributed.setWordWrap (juce::AttributedString::byWord);
        attributed.append (text, font, textColour);

        layout.createLayout (attributed, (float) width);
        body.setSize (viewport.getWidth() - viewport.getScrollBarThickness(),
                      juce::roundToInt (layout.getHeight()) + 2 * indent);
        body.repaint();
    }

    struct Body : juce::Component
    {
        explicit Body (ReadOnlyText& o) : owner (o)  { setInterceptsMouseClicks (false, false); }

        void paint (juce::Graphics& g) override
        {
            owner.layout.draw (g, getLocalBounds().toFloat().reduced ((float) indent));
        }

        ReadOnlyText& owner;
    };

    juce::String text;
    juce::Font font { juce::FontOptions() };
    juce::Colour background, textColour { juce::Colours::white }, outline;
    juce::TextLayout layout;
    int laidOutWidth = -1;
    Body body { *this };
    juce::Viewport viewport;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReadOnlyText)
};

// The sound library: what can be downloaded, what is installed, and each
// pack's credits and terms. A list on the left, grouped by category, with a
// button for each category the list has above it (and All) that shows only
// that one; on the right the selected
// pack, its buttons, and the author's own terms in full, which are on screen
// before the Download button is pressed.
//
// Too narrow for the two side by side, as on a phone, it shows one at a time:
// the list, then the pack tapped, with a button back.
//
//   Download / Update / Retry / Cancel   by state
//   Use                                  a new generator with it, once installed,
//                                        or the singers it was opened for
//   Re-download, Delete                  for an installed copy
class SoundLibraryComponent : public juce::Component,
                              private juce::ListBoxModel,
                              private juce::ChangeListener
{
public:
    SoundLibraryComponent (SoundLibrary&, std::function<void (SoundLibrary::Kind, const juce::File&)> onUse);
    ~SoundLibraryComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // Opens on this pack, or on the first one.
    void select (const juce::String& id);

    // Only the voicebanks, with no categories to pick from: what it is
    // opened for is a voice.
    void setVoicebanksOnly (bool);

    // What Use does with a voicebank, asked each time the button is drawn up;
    // empty for a new generator. refreshUse when the answer may have changed.
    std::function<juce::String()> describeVoicebankUse;
    void refreshUse()  { updateNotice(); updateDetail(); }

    // Why it was opened, over the list and the pack both, asked at the same
    // times; empty for nothing to say.
    std::function<juce::String()> describeWhyOpen;

private:
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void selectedRowsChanged (int lastRowSelected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    void rebuild();
    void rebuildCategoryButtons();
    void showCategory (std::optional<LibraryCategory>);
    void updateDetail();
    void updateNotice();
    bool isOnePane() const;
    void showDetail (bool);
    void loadTerms();
    void primaryClicked();
    void confirmDelete();
    juce::String describeStatus (const SoundLibrary::Pack&, const SoundLibrary::Status&) const;

    SoundLibrary& library;
    std::function<void (SoundLibrary::Kind, const juce::File&)> onUse;

    // Every pack the library lists, in category order, and those shown (the
    // category chosen, or all).
    std::vector<SoundLibrary::Pack> allPacks, packs;
    std::optional<LibraryCategory> shownCategory;
    bool voicebanksOnly = false;
    std::vector<LibraryCategory> listedCategories;
    std::vector<std::unique_ptr<juce::TextButton>> categoryButtons;   // All, then each listed category
    juce::String selectedId, termsShownFor;

    // Both as large as the whole, so either's contents are laid out in the
    // same coordinates whether one shows or both.
    juce::Component listPane, detailPane;
    bool detailShown = false;   // of the two, when there is room for one
    IconButton backButton { TRANS ("Back"), Icon::back };

    juce::Label noticeLabel, listStateLabel;
    juce::TextButton refreshButton { TRANS ("Refresh") };
    juce::ListBox list;

    juce::Label nameLabel, authorLabel, statusLabel, noteLabel;
    juce::HyperlinkButton homepageLink;
    double progressValue = 0.0;
    juce::ProgressBar progressBar { progressValue };
    juce::TextButton primaryButton, useButton { TRANS ("Use in New Generator") },
                     redownloadButton { TRANS ("Re-download") }, deleteButton { TRANS ("Delete") }, revealButton;
    ReadOnlyText terms;

    std::shared_ptr<bool> alive = std::make_shared<bool> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SoundLibraryComponent)
};

class SoundLibraryWindow : public juce::DocumentWindow
{
public:
    SoundLibraryWindow (SoundLibrary&, std::function<void (SoundLibrary::Kind, const juce::File&)> onUse,
                        std::function<void()> onClose);

    void closeButtonPressed() override;
    void select (const juce::String& id)  { content.select (id); }
    void setVoicebanksOnly (bool only)    { content.setVoicebanksOnly (only); }
    void refreshUse()                     { content.refreshUse(); }

    void setDescribeVoicebankUse (std::function<juce::String()> describe, std::function<juce::String()> whyOpen)
    {
        content.describeVoicebankUse = std::move (describe);
        content.describeWhyOpen = std::move (whyOpen);
        content.refreshUse();
    }

private:
    std::function<void()> onClose;
    SoundLibraryComponent content;
};

} // namespace carve::app

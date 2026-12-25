#include "SoundLibraryWindow.h"
#include "MessageBoxes.h"
#include "base/PerfProbe.h"

#include "Fonts.h"
#include "TextFit.h"
#include "TouchUi.h"

namespace carve::app
{

namespace
{
    const juce::Colour background { 0xff232327 };
    const juce::Colour panel { 0xff1c1c20 };
    const juce::Colour outline { 0xff3a3a40 };
    const juce::Colour text { 0xffd8d8dc };
    const juce::Colour dimText { 0xff9a9aa4 };
    const juce::Colour accent { 0xff5fa8e8 };
    const juce::Colour good { 0xff7cc48a };
    const juce::Colour bad { 0xffe07a6a };

    // Two lines a row, each in a box of its own a little taller than its
    // font: a kana or kanji line stands taller than a Latin one of the same
    // size, and two halves of a 48-pixel row left the name and the line
    // under it touching.
    constexpr int rowHeight = 56;
    constexpr int nameLineTop = 7, nameLineHeight = 20, detailLineHeight = 17, lineGap = 2;
    constexpr int listWidth = 290;

    void style (juce::Label& label, juce::Colour colour, float height)
    {
        label.setFont (uiFont (height));
        label.setColour (juce::Label::textColourId, colour);
        label.setJustificationType (juce::Justification::centredLeft);
        label.setMinimumHorizontalScale (1.0f);
    }

    void style (juce::TextButton& b, ButtonRole role = ButtonRole::normal)
    {
        setButtonRole (b, role);
    }

    bool isBusy (SoundLibrary::State s)
    {
        return s == SoundLibrary::State::downloading || s == SoundLibrary::State::verifying
               || s == SoundLibrary::State::installing;
    }

    bool isInstalled (SoundLibrary::State s)
    {
        return s == SoundLibrary::State::installed || s == SoundLibrary::State::updateAvailable;
    }

    juce::String categoryLabel (LibraryCategory category)
    {
        switch (category)
        {
            case LibraryCategory::voice:   return TRANS ("Voice");
            case LibraryCategory::keys:    return TRANS ("Keys");
            case LibraryCategory::guitar:  return TRANS ("Guitar");
            case LibraryCategory::bass:    return TRANS ("Bass");
            case LibraryCategory::drums:   return TRANS ("Drums");
            case LibraryCategory::multi:   return TRANS ("Multi-instrument");
            case LibraryCategory::other:   return TRANS ("Other");
        }
        return TRANS ("Other");
    }

    constexpr int categoryGap = 4;

    // Below this a pane of the two is too narrow to read. No window on a
    // computer gets here (setResizeLimits).
    constexpr int leastWidthForTwoPanes = 600;

   #if JUCE_MAC
    const char* revealName = NEEDS_TRANS ("Show in Finder");
   #elif JUCE_WINDOWS
    const char* revealName = NEEDS_TRANS ("Show in Explorer");
   #else
    const char* revealName = NEEDS_TRANS ("Show Folder");
   #endif
} // namespace

SoundLibraryComponent::SoundLibraryComponent (SoundLibrary& libraryIn,
                                              std::function<void (SoundLibrary::Kind, const juce::File&)> onUseIn)
    : library (libraryIn), onUse (std::move (onUseIn))
{
    carve::perf::Scope perfProbe ("lib.component.ctor");
    style (listStateLabel, dimText, fonts::small);
    style (noticeLabel, text, fonts::normal);
    noticeLabel.setMinimumHorizontalScale (0.8f);
    addChildComponent (noticeLabel);
    style (refreshButton);
    refreshButton.onClick = [this] { library.refreshList(); };

    list.setModel (this);
    list.setRowHeight (rowHeight);
    list.setColour (juce::ListBox::backgroundColourId, panel);
    list.setColour (juce::ListBox::outlineColourId, outline);
    list.setOutlineThickness (1);

    style (nameLabel, text, fonts::title);
    style (authorLabel, dimText, fonts::normal);
    style (statusLabel, text, fonts::normal);
    style (noteLabel, dimText, fonts::small);
    noteLabel.setText (TRANS ("Downloading means accepting the author's terms, shown below. "
                              "Each pack is credited here and in its README-Carve.txt."),
                       juce::dontSendNotification);
    noteLabel.setJustificationType (juce::Justification::topLeft);

    homepageLink.setFont (uiFont (fonts::normal), false, juce::Justification::centredLeft);
    homepageLink.setColour (juce::HyperlinkButton::textColourId, accent);

    progressBar.setColour (juce::ProgressBar::backgroundColourId, panel);
    progressBar.setColour (juce::ProgressBar::foregroundColourId, accent);

    style (primaryButton, ButtonRole::primary);
    style (useButton, ButtonRole::primary);
    style (redownloadButton);
    style (deleteButton, ButtonRole::destructive);
    style (revealButton);
    revealButton.setButtonText (TRANS (revealName));

    primaryButton.onClick = [this] { primaryClicked(); };
    redownloadButton.onClick = [this] { library.download (selectedId); };
    deleteButton.onClick = [this] { confirmDelete(); };
    revealButton.onClick = [this]
    {
        const auto entry = library.getInstalledEntry (selectedId);
        if (entry != juce::File())
            entry.revealToUser();
    };
    useButton.onClick = [this]
    {
        const auto pack = library.getInstalledPack (selectedId);
        const auto entry = library.getInstalledEntry (selectedId);

        if (pack && entry.exists() && onUse)
            onUse (pack->kind, entry);
    };

    terms.setFont (juce::Font (uiFont (fonts::normal)));
    terms.setColours (panel, text, outline);

    for (auto* c : std::initializer_list<juce::Component*> {
             &listStateLabel, &refreshButton, &list })
        listPane.addAndMakeVisible (c);

    backButton.setFlat (true);
    backButton.onClick = [this] { showDetail (false); };
    detailPane.addChildComponent (backButton);

    for (auto* c : std::initializer_list<juce::Component*> {
             &nameLabel, &authorLabel, &homepageLink, &statusLabel,
             &progressBar, &primaryButton, &useButton, &redownloadButton, &deleteButton, &noteLabel, &terms })
        detailPane.addAndMakeVisible (c);

    if (! isTouchUi)
        detailPane.addAndMakeVisible (revealButton);

    for (auto* pane : { &listPane, &detailPane })
    {
        pane->setInterceptsMouseClicks (false, true);
        addAndMakeVisible (*pane);
    }

    library.addChangeListener (this);
    rebuild();
    library.refreshList();

    // Wide enough for the row of buttons at their words' widths in Japanese,
    // the longest of the translations.
    setSize (920, 600);
}

SoundLibraryComponent::~SoundLibraryComponent()
{
    *alive = false;
    library.removeChangeListener (this);
    list.setModel (nullptr);
}

void SoundLibraryComponent::rebuildCategoryButtons()
{
    for (auto& b : categoryButtons)
        listPane.removeChildComponent (b.get());
    categoryButtons.clear();

    // One category is no choice: no buttons then.
    if (listedCategories.size() < 2)
    {
        resized();
        return;
    }

    auto add = [this] (const juce::String& label, std::optional<LibraryCategory> category)
    {
        auto b = std::make_unique<juce::TextButton> (label);
        style (*b);
        b->setClickingTogglesState (true);
        b->setRadioGroupId (0x5ca7);
        b->setToggleState (shownCategory == category, juce::dontSendNotification);
        b->onClick = [this, category] { showCategory (category); };
        listPane.addAndMakeVisible (*b);
        categoryButtons.push_back (std::move (b));
    };

    add (TRANS ("All"), std::nullopt);
    for (const auto category : listedCategories)
        add (categoryLabel (category), category);

    resized();
}

void SoundLibraryComponent::showCategory (std::optional<LibraryCategory> category)
{
    if (shownCategory == category)
        return;

    shownCategory = category;
    rebuild();
}

void SoundLibraryComponent::setVoicebanksOnly (bool only)
{
    if (voicebanksOnly != only)
    {
        voicebanksOnly = only;
        shownCategory.reset();
        rebuild();
    }

    refreshUse();
}

void SoundLibraryComponent::select (const juce::String& id)
{
    // A pack of a category not shown: everything, so it is in the list.
    if (shownCategory.has_value())
        for (const auto& pack : allPacks)
            if (pack.id == id && pack.category != *shownCategory)
            {
                shownCategory.reset();
                if (! categoryButtons.empty())
                    categoryButtons.front()->setToggleState (true, juce::dontSendNotification);
                rebuild();
                break;
            }

    for (int i = 0; i < (int) packs.size(); ++i)
        if (packs[(size_t) i].id == id)
        {
            list.selectRow (i);
            showDetail (true);
        }
}

//==============================================================================
void SoundLibraryComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    rebuild();
}

void SoundLibraryComponent::rebuild()
{
    carve::perf::Scope perfProbe ("lib.rebuild");
    allPacks = library.getPacks();

    if (voicebanksOnly)
        std::erase_if (allPacks, [] (const SoundLibrary::Pack& p) { return p.kind != SoundLibrary::Kind::voicebank; });

    std::stable_sort (allPacks.begin(), allPacks.end(),
                      [] (const SoundLibrary::Pack& a, const SoundLibrary::Pack& b) { return a.category < b.category; });

    std::vector<LibraryCategory> listed;
    for (const auto category : library::allCategories)
        if (std::any_of (allPacks.begin(), allPacks.end(), [category] (const auto& p) { return p.category == category; }))
            listed.push_back (category);
    if (listed != listedCategories)
    {
        listedCategories = std::move (listed);
        rebuildCategoryButtons();
    }

    // A category the list no longer has shows everything again.
    if (shownCategory.has_value()
        && std::find (listedCategories.begin(), listedCategories.end(), *shownCategory) == listedCategories.end())
        shownCategory.reset();

    packs.clear();
    for (const auto& pack : allPacks)
        if (! shownCategory.has_value() || pack.category == *shownCategory)
            packs.push_back (pack);

    switch (library.getListState())
    {
        case SoundLibrary::ListState::loading:
            listStateLabel.setText (TRANS ("Checking the library..."), juce::dontSendNotification);
            break;
        case SoundLibrary::ListState::online:
            listStateLabel.setText (TRANS ("<n> packs").replace ("<n>", juce::String (allPacks.size())), juce::dontSendNotification);
            break;
        case SoundLibrary::ListState::offline:
            listStateLabel.setText (TRANS ("Offline: <error>").replace ("<error>", library.getListError()), juce::dontSendNotification);
            break;
    }

    list.updateContent();

    int row = -1;

    for (int i = 0; i < (int) packs.size(); ++i)
        if (packs[(size_t) i].id == selectedId)
            row = i;

    if (row < 0 && ! packs.empty())
        row = 0;

    if (row >= 0 && list.getSelectedRow() != row)
        list.selectRow (row);   // calls selectedRowsChanged

    list.repaint();
    updateDetail();
}

int SoundLibraryComponent::getNumRows()
{
    return (int) packs.size();
}

void SoundLibraryComponent::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    carve::perf::Scope perfProbe ("lib.paintRow");
    if (row < 0 || row >= (int) packs.size())
        return;

    const auto& pack = packs[(size_t) row];
    const auto status = library.getStatus (pack.id);

    // Alone on screen, the list has nothing beside it for a selection to be of.
    g.fillAll (selected && ! isOnePane() ? juce::Colour (0xff2c3a4e) : row % 2 == 1 ? juce::Colour (0xff202024) : panel);

    auto line = (pack.kind == SoundLibrary::Kind::soundFont ? juce::String ("SoundFont")
                 : pack.kind == SoundLibrary::Kind::sfz     ? juce::String ("SFZ")
                                                            : TRANS ("Voicebank"))
                + "  ·  v" + pack.version + "  ·  " + SoundLibrary::describeSize (pack.size);

    juce::Colour lineColour = dimText;

    // The state, in its colour, at the end of the name's line rather than
    // the end of the second: "インストール済み" after the version and the size
    // ran off the row.
    juce::String tag;
    juce::Colour tagColour;

    if (isBusy (status.state))
    {
        const auto bar = juce::Rectangle<float> (10.0f, (float) height - 7.0f, (float) (width - 20), 3.0f);
        g.setColour (outline);
        g.fillRoundedRectangle (bar, 1.5f);
        g.setColour (accent);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * (float) juce::jlimit (0.0, 1.0, status.progress)), 1.5f);
        line = describeStatus (pack, status);
        lineColour = accent;
    }
    else if (status.state == SoundLibrary::State::installed)
    {
        tag = TRANS ("Installed");
        tagColour = good;
    }
    else if (status.state == SoundLibrary::State::updateAvailable)
    {
        tag = TRANS ("Update");
        tagColour = accent;
    }
    else if (status.state == SoundLibrary::State::failed)
    {
        tag = TRANS ("Failed");
        tagColour = bad;
    }

    auto nameArea = juce::Rectangle<int> (10, nameLineTop, width - 20, nameLineHeight);

    if (tag.isNotEmpty())
    {
        const auto tagFont = juce::Font (uiFont (fonts::small));
        const auto tagWidth = juce::GlyphArrangement::getStringWidthInt (tagFont, tag) + 2;
        g.setColour (tagColour);
        g.setFont (tagFont);
        g.drawText (tag, nameArea.removeFromRight (tagWidth), juce::Justification::centredRight, false);
        nameArea.removeFromRight (8);
    }

    g.setColour (text);
    g.setFont (uiFont (fonts::normal));
    g.drawText (pack.displayName(), nameArea, juce::Justification::centredLeft, true);

    g.setColour (lineColour);
    g.setFont (uiFont (fonts::small));
    g.drawText (line, 10, nameLineTop + nameLineHeight + lineGap, width - 20, detailLineHeight,
                juce::Justification::centredLeft, true);
}

void SoundLibraryComponent::selectedRowsChanged (int lastRowSelected)
{
    if (lastRowSelected >= 0 && lastRowSelected < (int) packs.size())
        selectedId = packs[(size_t) lastRowSelected].id;

    updateDetail();
}

void SoundLibraryComponent::listBoxItemClicked (int, const juce::MouseEvent&)
{
    showDetail (true);
}

bool SoundLibraryComponent::isOnePane() const
{
    return getWidth() < leastWidthForTwoPanes;
}

void SoundLibraryComponent::showDetail (bool shouldShow)
{
    if (std::exchange (detailShown, shouldShow) != shouldShow)
        resized();
}

//==============================================================================
juce::String SoundLibraryComponent::describeStatus (const SoundLibrary::Pack& pack,
                                                    const SoundLibrary::Status& status) const
{
    switch (status.state)
    {
        case SoundLibrary::State::notInstalled:
            return TRANS ("Not installed. Download <size>, <installed> installed.")
                       .replace ("<size>", SoundLibrary::describeSize (pack.size))
                       .replace ("<installed>", SoundLibrary::describeSize (pack.installedSize));
        case SoundLibrary::State::downloading:
            return TRANS ("Downloading... <done> of <size>")
                       .replace ("<done>", SoundLibrary::describeSize (status.bytesDone))
                       .replace ("<size>", SoundLibrary::describeSize (pack.size));
        case SoundLibrary::State::verifying:
            return TRANS ("Checking the download...");
        case SoundLibrary::State::installing:
            return TRANS ("Installing... <n>%").replace ("<n>", juce::String (juce::roundToInt (status.progress * 100.0)));
        case SoundLibrary::State::installed:
            return TRANS ("Installed, version <version>.").replace ("<version>", status.installedVersion);
        case SoundLibrary::State::updateAvailable:
            return TRANS ("Version <installed> is installed. Version <version> is available.")
                       .replace ("<installed>", status.installedVersion)
                       .replace ("<version>", pack.version);
        case SoundLibrary::State::failed:
            return TRANS ("Failed: <error>").replace ("<error>", status.error);
    }

    return {};
}

void SoundLibraryComponent::updateNotice()
{
    const auto notice = describeWhyOpen ? describeWhyOpen() : juce::String();

    if (notice == noticeLabel.getText())
        return;

    noticeLabel.setText (notice, juce::dontSendNotification);
    noticeLabel.setVisible (notice.isNotEmpty());
    resized();
}

void SoundLibraryComponent::updateDetail()
{
    carve::perf::Scope perfProbe ("lib.updateDetail");
    const auto it = std::find_if (packs.begin(), packs.end(),
                                  [this] (const SoundLibrary::Pack& p) { return p.id == selectedId; });

    const bool has = it != packs.end();

    for (auto* c : std::initializer_list<juce::Component*> {
             &nameLabel, &authorLabel, &homepageLink, &statusLabel, &primaryButton, &terms, &noteLabel })
        c->setVisible (has);

    if (! has)
    {
        progressBar.setVisible (false);
        useButton.setVisible (false);
        redownloadButton.setVisible (false);
        deleteButton.setVisible (false);
        revealButton.setVisible (false);
        return;
    }

    const auto& pack = *it;
    const auto status = library.getStatus (pack.id);
    const bool busy = isBusy (status.state);
    const bool installed = isInstalled (status.state)
                           || (busy && status.installedVersion.isNotEmpty())
                           || (status.state == SoundLibrary::State::failed && status.installedVersion.isNotEmpty());
    const bool listedNow = library.getListState() != SoundLibrary::ListState::loading
                           || ! pack.url.isEmpty();

    nameLabel.setText (pack.displayName(), juce::dontSendNotification);
    authorLabel.setText (TRANS ("by <name>").replace ("<name>", pack.author), juce::dontSendNotification);
    homepageLink.setButtonText (pack.homepage);
    homepageLink.setURL (juce::URL (pack.homepage));

    statusLabel.setText (describeStatus (pack, status), juce::dontSendNotification);
    statusLabel.setColour (juce::Label::textColourId, status.state == SoundLibrary::State::failed ? bad : text);

    progressValue = status.state == SoundLibrary::State::verifying ? -1.0 : status.progress;
    progressBar.setVisible (busy);

    switch (status.state)
    {
        case SoundLibrary::State::notInstalled:     primaryButton.setButtonText (TRANS ("Accept Terms & Download")); break;
        case SoundLibrary::State::updateAvailable:  primaryButton.setButtonText (TRANS ("Update to <version>").replace ("<version>", pack.version)); break;
        case SoundLibrary::State::failed:           primaryButton.setButtonText (TRANS ("Retry")); break;
        case SoundLibrary::State::downloading:
        case SoundLibrary::State::verifying:
        case SoundLibrary::State::installing:       primaryButton.setButtonText (TRANS ("Cancel")); break;
        case SoundLibrary::State::installed:        break;
    }

    primaryButton.setVisible (status.state != SoundLibrary::State::installed);
    primaryButton.setEnabled (busy || listedNow);

    // One amber button at a time: Download / Update / Retry, or Use once
    // there is nothing to fetch. Cancel is an ordinary button.
    style (primaryButton, busy ? ButtonRole::normal : ButtonRole::primary);
    style (useButton, status.state == SoundLibrary::State::installed ? ButtonRole::primary : ButtonRole::normal);

    const auto use = pack.kind == SoundLibrary::Kind::voicebank && describeVoicebankUse ? describeVoicebankUse() : juce::String();
    useButton.setButtonText (use.isNotEmpty() ? use : TRANS ("Use in New Generator"));
    useButton.setVisible (installed && ! busy);
    redownloadButton.setVisible (installed && ! busy && status.state == SoundLibrary::State::installed);
    deleteButton.setVisible (installed && ! busy);
    revealButton.setVisible (! isTouchUi && installed && ! busy);

    if (termsShownFor != pack.id + "/" + status.installedVersion)
    {
        termsShownFor = pack.id + "/" + status.installedVersion;
        loadTerms();
    }

    resized();
}

void SoundLibraryComponent::loadTerms()
{
    const auto pack = library.findPack (selectedId);

    if (! pack)
        return;

    const auto header = TRANS ("Credit") + "\n  " + pack->credit + "\n\n"
                        + TRANS ("Terms in short") + "\n  " + pack->licenseSummary + "\n\n"
                        + pack->description + "\n\n";

    {
        carve::perf::Scope textProbe ("lib.setTermsHeader");
        terms.setText (header + TRANS ("Loading the author's full terms..."));
    }

    library.fetchReadme (selectedId, [this, weak = std::weak_ptr<bool> (alive), id = selectedId, header] (const juce::String& readme)
    {
        if (auto a = weak.lock(); a == nullptr || ! *a || id != selectedId)
            return;

        carve::perf::Scope perfProbe ("lib.setReadme");
        terms.setText (readme.isNotEmpty() ? readme
                                           : header + TRANS ("The full terms could not be loaded. They are at the "
                                                             "author's site, and in README-Carve.txt once installed."));
    });
}

void SoundLibraryComponent::primaryClicked()
{
    const auto status = library.getStatus (selectedId);

    if (isBusy (status.state))
        library.cancel (selectedId);
    else
        library.download (selectedId);
}

void SoundLibraryComponent::confirmDelete()
{
    const auto pack = library.getInstalledPack (selectedId);

    if (! pack)
        return;

    juce::AlertWindow::showOkCancelBox (
        juce::MessageBoxIconType::QuestionIcon,
        TRANS ("Delete <name>?").replace ("<name>", pack->displayName()),
        TRANS ("Songs that use it will be missing it until it is downloaded again."),
        TRANS ("Delete"), TRANS ("Cancel"), this,
        juce::ModalCallbackFunction::create ([this, weak = std::weak_ptr<bool> (alive), id = pack->id] (int result)
        {
            if (auto a = weak.lock(); a == nullptr || ! *a || result == 0)
                return;

            if (! library.remove (id))
                showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Could not delete"),
                             TRANS ("Part of the pack could not be deleted. Is a file in it open?"));
        }));
}

//==============================================================================
void SoundLibraryComponent::paint (juce::Graphics& g)
{
    carve::perf::Scope perfProbe ("lib.paint");
    g.fillAll (background);
}

void SoundLibraryComponent::resized()
{
    carve::perf::Scope perfProbe ("lib.resized");
    const bool onePane = isOnePane();
    auto whole = getLocalBounds();

    if (noticeLabel.isVisible())
        noticeLabel.setBounds (whole.removeFromTop (onePane ? 52 : 36).withTrimmedTop (8).reduced (12, 0));

    listPane.setBounds (whole);
    detailPane.setBounds (whole);
    listPane.setVisible (! onePane || ! detailShown);
    detailPane.setVisible (! onePane || detailShown);
    backButton.setVisible (onePane);

    auto area = whole.withZeroOrigin().reduced (12);
    auto left = area;

    // With the width to itself, each has the room for buttons a finger can hit.
    const int categoryRowHeight = onePane ? 36 : 24;
    const int actionRowHeight = onePane ? touchTarget::minimum : 30;

    if (onePane)
    {
        backButton.setBounds (area.removeFromTop (touchTarget::minimum)
                                  .removeFromLeft (backButton.getWidthForText (touchTarget::minimum, 8)));
        area.removeFromTop (4);
    }
    else
    {
        left = area.removeFromLeft (juce::jmin (listWidth, area.getWidth() / 2));
        area.removeFromLeft (14);
    }

    auto top = left.removeFromTop (onePane ? 40 : 28);
    refreshButton.setBounds (top.removeFromRight (textFit::widthFor (refreshButton, 80, top.getHeight() - 4)).reduced (0, 2));
    listStateLabel.setBounds (top);
    left.removeFromTop (6);

    // The category buttons, at their words' widths, onto a second row when
    // they do not fit one.
    if (! categoryButtons.empty())
    {
        auto row = left.removeFromTop (categoryRowHeight);
        for (auto& b : categoryButtons)
        {
            const auto width = textFit::widthFor (*b, 0, categoryRowHeight);
            if (width > row.getWidth() && row.getX() != left.getX())
            {
                left.removeFromTop (categoryGap);
                row = left.removeFromTop (categoryRowHeight);
            }
            b->setBounds (row.removeFromLeft (juce::jmin (width, row.getWidth())));
            row.removeFromLeft (categoryGap);
        }
        left.removeFromTop (6);
    }

    list.setBounds (left);

    nameLabel.setBounds (area.removeFromTop (30));
    auto byline = area.removeFromTop (22);
    authorLabel.setBounds (byline.removeFromLeft (juce::jmin (byline.getWidth() / 2,
        juce::GlyphArrangement::getStringWidthInt (uiFont (fonts::normal), authorLabel.getText()) + 16)));
    homepageLink.setBounds (byline);
    area.removeFromTop (6);
    statusLabel.setBounds (area.removeFromTop (22));

    if (progressBar.isVisible())
        progressBar.setBounds (area.removeFromTop (10).reduced (0, 2));

    area.removeFromTop (6);

    auto buttons = area.removeFromTop (actionRowHeight);
    const auto place = [&buttons, &area, actionRowHeight] (juce::Component& c, int width)
    {
        if (c.isVisible())
        {
            // What the voicebank is used for can be long: then the rest goes
            // on a row of its own.
            if (width > buttons.getWidth() && buttons.getX() != area.getX())
            {
                area.removeFromTop (6);
                buttons = area.removeFromTop (actionRowHeight);
            }

            c.setBounds (buttons.removeFromLeft (width));
            buttons.removeFromLeft (8);
        }
    };

    // Each as wide as its words and the usual padding, no less than 80: fixed
    // widths sized for the English squeezed the Japanese, and widening only
    // those ran the row off the panel.
    const auto buttonHeight = buttons.getHeight();
    const auto fit = [buttonHeight] (juce::TextButton& b) { return juce::jmax (80, textFit::widthFor (b, 0, buttonHeight)); };
    place (primaryButton, fit (primaryButton));
    place (useButton, fit (useButton));
    place (redownloadButton, fit (redownloadButton));
    place (deleteButton, fit (deleteButton));
    place (revealButton, fit (revealButton));

    area.removeFromTop (8);
    noteLabel.setBounds (area.removeFromTop (34));
    area.removeFromTop (4);
    terms.setBounds (area);
}

//==============================================================================
SoundLibraryWindow::SoundLibraryWindow (SoundLibrary& library,
                                        std::function<void (SoundLibrary::Kind, const juce::File&)> onUse,
                                        std::function<void()> onCloseIn)
    : juce::DocumentWindow (TRANS ("Sound Library"), background, juce::DocumentWindow::closeButton),
      onClose (std::move (onCloseIn)),
      content (library, std::move (onUse))
{
    setContentNonOwned (&content, true);
    useSystemTitleBar (*this);
    setResizable (true, false);
    setResizeLimits (640, 420, 1600, 1400);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
    toFront (true);
}

void SoundLibraryWindow::closeButtonPressed()
{
    if (onClose)
        onClose();
}

} // namespace carve::app

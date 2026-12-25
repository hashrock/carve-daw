#include "SoundFontEditor.h"
#include "HelpLink.h"
#include "TouchMetrics.h"

namespace carve::app
{

namespace
{
    // Outside the editor's own scope: inside it, Timer's name is reached
    // through InstrumentEditorBase's private Timer base, and MSVC refuses
    // the static call there even spelled juce::Timer::callAfterDelay.
    void runAfterDelay (int milliseconds, std::function<void()> function)
    {
        juce::Timer::callAfterDelay (milliseconds, std::move (function));
    }
}

SoundFontEditor::SoundFontEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::none)
{
    setSize (560, 480);   // getPreferredSize, until the window lays it out

    fontButton.onClick = [this] { showFontMenu(); };
    addAndMakeVisible (fontButton);

    helpButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff3d3d46));
    helpButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xffd8d8dc));
    helpButton.setTooltip (TRANS ("How this works, with the sound to try, in the interactive help (opens the browser)"));
    helpButton.onClick = [] { helpPageFor (plugins::SoundFontTarget::xmlTypeName).launchInDefaultBrowser(); };
    addAndMakeVisible (helpButton);

    fileLabel.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8de));
    fileLabel.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (fileLabel);

    filter.setTextToShowWhenEmpty (TRANS ("Filter presets"), juce::Colour (0xff5e5e68));
    filter.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff1c1c20));
    filter.setColour (juce::TextEditor::outlineColourId, juce::Colour (0xff3a3a40));
    filter.onTextChange = [this] { rebuildRows(); };
    filter.onReturnKey = [this] { list.grabKeyboardFocus(); };
    addAndMakeVisible (filter);

    list.setModel (this);
    list.setRowHeight (22);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colour (0xff1c1c20));
    list.setColour (juce::ListBox::outlineColourId, juce::Colour (0xff3a3a40));
    list.setOutlineThickness (1);
    addAndMakeVisible (list);

    hint.setText (isTouchUi ? TRANS ("Tap a preset to hear it.")
                            : TRANS ("Click a preset to hear it.  Drop an .sf2 anywhere here to load it."),
                  juce::dontSendNotification);
    hint.setColour (juce::Label::textColourId, juce::Colour (0xff5e5e68));
    hint.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (hint);

    recent.onChosen = [this] (const juce::File& file) { if (onRecentChosen) onRecentChosen (file); };
    addChildComponent (recent);

    poll();
    startPolling (8);
}

SoundFontEditor::~SoundFontEditor()
{
    list.setModel (nullptr);
}

void SoundFontEditor::paint (juce::Graphics& g)
{
    InstrumentEditorBase::paint (g);

    if (dragOver)
    {
        g.setColour (juce::Colours::white);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (2.0f), 6.0f, 2.0f);
    }
}

void SoundFontEditor::resized()
{
    auto area = getLocalBounds().reduced (12);

    auto top = area.removeFromTop (44);
    helpButton.setBounds (top.removeFromRight (26).withSizeKeepingCentre (26, 26));
    top.removeFromRight (8);
    fontButton.setBounds (top);
    area.removeFromTop (4);
    fileLabel.setBounds (area.removeFromTop (18));

    area.removeFromTop (8);
    filter.setBounds (area.removeFromTop (24));
    area.removeFromTop (6);

    hint.setBounds (area.removeFromBottom (20));
    area.removeFromBottom (4);
    list.setBounds (area);

    // In the filter's and the list's place while there is no font.
    recent.setBounds (list.getBounds().withTop (filter.getY()));
}

bool SoundFontEditor::isSoundFontFile (const juce::File& file)
{
    return file.hasFileExtension ("sf2");
}

bool SoundFontEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
        if (isSoundFontFile (juce::File (path)))
            return true;

    return false;
}

void SoundFontEditor::filesDropped (const juce::StringArray& files, int, int)
{
    setDragOver (false);

    for (const auto& path : files)
        if (const juce::File file (path); isSoundFontFile (file))
        {
            if (onSoundFontDropped)
                onSoundFontDropped (file);

            return;
        }
}

void SoundFontEditor::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (row < 0 || row >= (int) rows.size())
        return;

    const auto& preset = rows[(size_t) row];

    if (selected)
        g.fillAll (juce::Colour (0xff3d5a80));
    else if (row % 2 == 1)
        g.fillAll (juce::Colour (0xff202024));

    g.setFont (juce::FontOptions (12.0f));
    g.setColour (juce::Colour (selected ? 0xffe8eef6 : 0xff7a7a84));
    g.drawText (juce::String::formatted ("%03d:%03d", preset.bank, preset.program),
                8, 0, 64, height, juce::Justification::centredLeft);

    g.setFont (juce::FontOptions (13.0f));
    g.setColour (juce::Colour (selected ? 0xffffffff : 0xffd0d0d6));
    g.drawText (preset.name.isNotEmpty() ? preset.name : juce::String ("(unnamed)"),
                76, 0, width - 84, height, juce::Justification::centredLeft);
}

void SoundFontEditor::selectedRowsChanged (int row)
{
    if (updatingSelection || row < 0 || row >= (int) rows.size())
        return;

    choose (rows[(size_t) row]);
}

void SoundFontEditor::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    // A click on the row already playing selects nothing new, so
    // selectedRowsChanged stays quiet; it should still sound.
    if (row >= 0 && row < (int) rows.size())
        if (rows[(size_t) row].bank == shownBank && rows[(size_t) row].program == shownProgram)
            preview (rows[(size_t) row]);
}

void SoundFontEditor::choose (const plugins::SoundFontTarget::Preset& preset)
{
    if (onPresetChosen)
        onPresetChosen (preset.bank, preset.program);

    preview (preset);
}

void SoundFontEditor::preview (const plugins::SoundFontTarget::Preset& preset)
{
    const int note = preset.bank == 128 ? 38 : 60;   // a kit's snare, or middle C

    runAfterDelay (120, [safe = juce::Component::SafePointer<SoundFontEditor> (this), note]
    {
        if (safe != nullptr && safe->onPreviewNote)
            safe->onPreviewNote (note, 100);
    });
}

void SoundFontEditor::refreshFromPlugin (plugins::SoundFontTarget& sf)
{
    const auto file = sf.getLoadedFile();
    const auto error = sf.getLoadError();

    if (! shownOnce || file != shownFile || error != shownError)
    {
        shownOnce = true;   // an empty player has to be shown empty once, too
        shownFile = file;
        shownError = error;

        if (error.isNotEmpty())
            fileLabel.setText (error, juce::dontSendNotification);
        else if (file == juce::File())
            fileLabel.setText (TRANS ("No SF2 loaded"), juce::dontSendNotification);
        else
            fileLabel.setText (TRANS ("<count> presets").replace ("<count>", juce::String ((int) sf.getPresets().size())),
                               juce::dontSendNotification);

        showFontName();

        fileLabel.setColour (juce::Label::textColourId,
                             juce::Colour (error.isNotEmpty() ? 0xffe0a060 : 0xff9a9aa4));

        // Nothing to pick presets from: what to load instead.
        const bool empty = file == juce::File();
        recent.setVisible (empty);
        filter.setVisible (! empty);
        list.setVisible (! empty);

        rebuildRows();
    }

    if (sf.getPlayingBank() != shownBank || sf.getPlayingProgram() != shownProgram)
    {
        shownBank = sf.getPlayingBank();
        shownProgram = sf.getPlayingProgram();
        syncSelection (true);
    }
}

void SoundFontEditor::rebuildRows()
{
    rows.clear();

    if (auto* sf = getPlugin())
    {
        const auto words = juce::StringArray::fromTokens (filter.getText(), true);

        for (const auto& preset : sf->getPresets())
        {
            bool matches = true;

            for (const auto& word : words)
                if (! preset.name.containsIgnoreCase (word))
                    matches = false;

            if (matches)
                rows.push_back (preset);
        }
    }

    list.updateContent();
    syncSelection (false);
    list.repaint();
}

void SoundFontEditor::syncSelection (bool scroll)
{
    const juce::ScopedValueSetter<bool> guard (updatingSelection, true);

    for (int i = 0; i < (int) rows.size(); ++i)
        if (rows[(size_t) i].bank == shownBank && rows[(size_t) i].program == shownProgram)
        {
            list.selectRow (i, ! scroll, true);
            return;
        }

    list.deselectAllRows();
}

void SoundFontEditor::showRecentMedia (const EditorHost& host)
{
    setRecentItems (host.getRecentMedia (MediaKind::soundFont));
    showFontName();   // the first poll was before getSoundFonts was set
}

void SoundFontEditor::showFontName()
{
    fontButton.setSoundName (SoundButton::nameFor (shownFile, getSoundFonts ? getSoundFonts()
                                                                            : std::vector<RecentMediaList::Item>()));
}

void SoundFontEditor::showFontMenu()
{
    fontButton.showMenu (getSoundFonts ? getSoundFonts() : std::vector<RecentMediaList::Item>(), shownFile,
                         { { TRANS ("Choose File..."),         [this] { if (onLoadSoundFont) onLoadSoundFont(); } },
                           { TRANS ("Get More SoundFonts..."), [this] { if (onOpenSoundLibrary) onOpenSoundLibrary(); } } },
                         [this] (const juce::File& file) { if (onRecentChosen) onRecentChosen (file); });
}

void SoundFontEditor::setDragOver (bool over)
{
    if (dragOver != over)
    {
        dragOver = over;
        repaint();
    }
}

} // namespace carve::app

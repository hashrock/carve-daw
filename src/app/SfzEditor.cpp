#include "SfzEditor.h"
#include "AppFiles.h"

#include "KnobPanel.h"
#include "TouchMetrics.h"

namespace carve::app
{

namespace
{
    // Outside the editor's scope, as in SoundFontEditor.cpp: Timer is a
    // private base of InstrumentEditorBase, and MSVC refuses the static call
    // through it.
    void runAfterDelay (int milliseconds, std::function<void()> function)
    {
        juce::Timer::callAfterDelay (milliseconds, std::move (function));
    }

    juce::String noteName (int key)
    {
        return juce::MidiMessage::getMidiNoteName (key, true, true, 4);
    }
}

SfzEditor::SfzEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::none)
{
    setSize (560, 556);   // getPreferredSize, until the window lays it out

    instrumentButton.onClick = [this] { showInstrumentMenu(); };
    addAndMakeVisible (instrumentButton);

    fileLabel.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8de));
    fileLabel.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (fileLabel);

    const auto alive = [this] { return isPluginAlive(); };
    for (const auto& [parameter, name] : { std::pair { edited().attack, "Attack" }, std::pair { edited().release, "Release" },
                                           std::pair { edited().velocity, "Velocity" }, std::pair { edited().tune, "Tune" } })
        playKnobs.addKnob (std::make_unique<ParameterKnob> (*parameter, name, KnobSize::medium, alive));
    outKnobs.addKnob (std::make_unique<ParameterKnob> (*edited().level, "Level", KnobSize::medium, alive));
    addAndMakeVisible (playKnobs);
    addAndMakeVisible (outKnobs);
    addChildComponent (controls);

    articulationTitle.setText (TRANS ("Articulations"), juce::dontSendNotification);
    articulationTitle.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
    addAndMakeVisible (articulationTitle);

    list.setModel (this);
    list.setRowHeight (24);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colour (0xff1c1c20));
    list.setColour (juce::ListBox::outlineColourId, juce::Colour (0xff3a3a40));
    list.setOutlineThickness (1);
    addAndMakeVisible (list);

    hint.setColour (juce::Label::textColourId, juce::Colour (0xff5e5e68));
    hint.setJustificationType (juce::Justification::centred);
    hint.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (hint);

    recent.onChosen = [this] (const juce::File& file) { if (onRecentChosen) onRecentChosen (file); };
    addChildComponent (recent);

    poll();
    startPolling (8);
}

SfzEditor::~SfzEditor()
{
    list.setModel (nullptr);
}

void SfzEditor::paint (juce::Graphics& g)
{
    InstrumentEditorBase::paint (g);

    if (dragOver)
    {
        g.setColour (juce::Colours::white);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (2.0f), 6.0f, 2.0f);
    }
}

void SfzEditor::resized()
{
    auto area = getLocalBounds().reduced (12);

    instrumentButton.setBounds (area.removeFromTop (44));
    area.removeFromTop (4);
    fileLabel.setBounds (area.removeFromTop (18));

    area.removeFromTop (8);
    hint.setBounds (area.removeFromBottom (20));
    area.removeFromBottom (4);

    // In the place of all that follows while there is no instrument.
    recent.setBounds (area);

    if (playKnobs.getPreferredWidth() + 6 + outKnobs.getPreferredWidth() <= area.getWidth())
    {
        auto knobRow = area.removeFromTop (juce::jmax (playKnobs.getPreferredHeight(), outKnobs.getPreferredHeight()));
        playKnobs.setBounds (knobRow.removeFromLeft (playKnobs.getPreferredWidth()));
        knobRow.removeFromLeft (6);
        outKnobs.setBounds (knobRow.removeFromLeft (outKnobs.getPreferredWidth()));
    }
    else   // a phone: one under the other
    {
        playKnobs.setBounds (area.removeFromTop (playKnobs.getHeightFor (area.getWidth())));
        area.removeFromTop (6);
        outKnobs.setBounds (area.removeFromTop (outKnobs.getHeightFor (area.getWidth())));
    }
    area.removeFromTop (8);

    // The author's controls take the height they need, up to all of it, or
    // to what leaves the articulations a few rows.
    if (controls.isVisible())
    {
        const auto forList = articulations.empty() ? 0 : juce::jmin (area.getHeight() / 2, 20 + 24 * juce::jmin (5, (int) articulations.size()));
        controls.setBounds (area.removeFromTop (juce::jmin (controls.getHeightFor (area.getWidth()), area.getHeight() - forList)));
        area.removeFromTop (6);
    }

    articulationTitle.setBounds (area.removeFromTop (20));
    list.setBounds (area);
}

void SfzEditor::showControls (const kernels::sfz::Instrument* instrument)
{
    std::vector<std::pair<juce::String, std::shared_ptr<KnobParameter>>> knobs;
    if (instrument != nullptr)
        for (const auto& control : instrument->controls)
            knobs.emplace_back (control.label, std::make_shared<EngineKnobParameter> (*edited().makeControl (control),
                                                                                    [this] { return isPluginAlive(); }));
    controls.setKnobs (knobs);
}

bool SfzEditor::isSfzFile (const juce::File& file)
{
    return file.hasFileExtension ("sfz");
}

bool SfzEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
        if (isSfzFile (juce::File (path)))
            return true;

    return false;
}

void SfzEditor::filesDropped (const juce::StringArray& files, int, int)
{
    setDragOver (false);

    for (const auto& path : files)
        if (const juce::File file (path); isSfzFile (file))
        {
            if (onSfzDropped)
                onSfzDropped (file);
            return;
        }
}

void SfzEditor::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool)
{
    if (row < 0 || row >= (int) articulations.size())
        return;

    const auto& a = articulations[(size_t) row];
    const bool playing = a.key == shownSwitch;

    if (playing)
        g.fillAll (juce::Colour (0xff3d5a80));
    else if (row % 2 == 1)
        g.fillAll (juce::Colour (0xff202024));

    g.setFont (juce::FontOptions (12.0f));
    g.setColour (juce::Colour (playing ? 0xffe8eef6 : 0xff7a7a84));
    g.drawText (noteName (a.key), 8, 0, 48, height, juce::Justification::centredLeft);

    g.setFont (juce::FontOptions (13.0f));
    g.setColour (juce::Colour (playing ? 0xffffffff : 0xffd0d0d6));
    g.drawText (a.label.isNotEmpty() ? a.label : TRANS ("Keyswitch") + " " + noteName (a.key),
                60, 0, width - 68, height, juce::Justification::centredLeft);
}

void SfzEditor::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    if (row < 0 || row >= (int) articulations.size() || onPreviewNote == nullptr)
        return;

    // The switch, then a note in its articulation a moment later.
    onPreviewNote (articulations[(size_t) row].key, 100);

    runAfterDelay (60, [safe = juce::Component::SafePointer<SfzEditor> (this)]
    {
        if (safe != nullptr && safe->onPreviewNote)
            safe->onPreviewNote (safe->previewKey(), 100);
    });
}

int SfzEditor::previewKey() const
{
    int low = 127, high = 0;
    for (const auto& [lo, hi] : playedRanges)
    {
        low = juce::jmin (low, lo);
        high = juce::jmax (high, hi);
    }

    if (low > high)
        return 60;

    // Middle C when the instrument plays it; else the middle of its range.
    return 60 >= low && 60 <= high ? 60 : (low + high) / 2;
}

void SfzEditor::refreshFromPlugin (plugins::SfzTarget& sfz)
{
    const auto file = sfz.getLoadedFile();
    const auto error = sfz.getLoadError();

    if (! shownOnce || file != shownFile || error != shownError)
    {
        shownOnce = true;
        shownFile = file;
        shownError = error;

        articulations.clear();
        playedRanges.clear();
        juce::StringArray unsupported;
        int regions = 0, samples = 0;

        const auto* load = sfz.getLoad();
        showControls (load != nullptr ? load->instrument.get() : nullptr);

        if (load != nullptr && load->instrument != nullptr)
        {
            const auto& instrument = *load->instrument;
            articulations = instrument.articulations;
            regions = (int) instrument.regions.size();
            samples = instrument.samplePaths().size();
            unsupported = instrument.unsupported;

            for (const auto& r : instrument.regions)
                if (! r.isSilence() && (! instrument.isSwitchKey (r.loKey) || r.loKey != r.hiKey))
                    playedRanges.emplace_back (r.loKey, r.hiKey);
        }

        if (error.isNotEmpty())
            fileLabel.setText (error, juce::dontSendNotification);
        else if (file == juce::File())
            fileLabel.setText (TRANS ("No SFZ loaded"), juce::dontSendNotification);
        else
            fileLabel.setText (TRANS ("<regions> regions, <samples> samples")
                                   .replace ("<regions>", juce::String (regions))
                                   .replace ("<samples>", juce::String (samples)),
                               juce::dontSendNotification);

        showInstrumentName();

        fileLabel.setColour (juce::Label::textColourId, juce::Colour (error.isNotEmpty() ? 0xffe0a060 : 0xff9a9aa4));

        if (! unsupported.isEmpty())
            hint.setText (TRANS ("Not supported here, ignored:") + " " + unsupported.joinIntoString (", "),
                          juce::dontSendNotification);
        else if (file != juce::File() && articulations.empty())
            hint.setText (isTouchUi ? juce::String() : TRANS ("Drop an .sfz anywhere here to load another."),
                          juce::dontSendNotification);
        else
            hint.setText (isTouchUi ? TRANS ("Tap an articulation to hear it.")
                                    : TRANS ("Click an articulation to hear it.  Drop an .sfz anywhere here to load it."),
                          juce::dontSendNotification);

        const bool empty = file == juce::File();
        recent.setVisible (empty);
        list.setVisible (! articulations.empty());
        articulationTitle.setVisible (! articulations.empty());
        playKnobs.setVisible (! empty);
        outKnobs.setVisible (! empty);
        controls.setVisible (! controls.isEmpty());
        list.updateContent();
        list.repaint();
        resized();
    }

    playKnobs.refresh();
    outKnobs.refresh();
    controls.refresh();

    if (const auto now = sfz.getCurrentSwitch(); now != shownSwitch)
    {
        shownSwitch = now;
        list.repaint();
    }
}

void SfzEditor::showRecentMedia (const EditorHost& host)
{
    setRecentItems (host.getRecentMedia (MediaKind::sfz));
    showInstrumentName();   // the first poll was before getInstruments was set
}

void SfzEditor::showInstrumentName()
{
    instrumentButton.setSoundName (SoundButton::nameFor (shownFile, getInstruments ? getInstruments()
                                                                                   : std::vector<RecentMediaList::Item>()));
}

void SfzEditor::showInstrumentMenu()
{
    std::vector<SoundButton::Action> actions;

    // An .sfz is nothing without the folder of recordings beside it, which a
    // system that hands over single files does not bring along.
    if (appfiles::canChooseFolders)
        actions.push_back ({ TRANS ("Choose File..."), [this] { if (onLoadSfz) onLoadSfz(); } });

    actions.push_back ({ TRANS ("Get More Instruments..."), [this] { if (onOpenSoundLibrary) onOpenSoundLibrary(); } });

    instrumentButton.showMenu (getInstruments ? getInstruments() : std::vector<RecentMediaList::Item>(), shownFile, std::move (actions),
                               [this] (const juce::File& file) { if (onRecentChosen) onRecentChosen (file); });
}

void SfzEditor::setDragOver (bool over)
{
    if (dragOver != over)
    {
        dragOver = over;
        repaint();
    }
}

} // namespace carve::app

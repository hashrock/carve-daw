#include <cmath>

#include "ClipPropertiesPanel.h"
#include "VisualClipNames.h"
#include "Fonts.h"
#include "ChosenFile.h"
#include "SandboxAccess.h"
#include "TimelineView.h"
#include "visual/Flipbook.h"

namespace carve::app
{

namespace
{
    void styleHeader (juce::Label& label, const juce::String& text)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (uiFont (fonts::small));
        label.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    }

    void styleField (juce::Label& label, const juce::String& text)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (uiFont (fonts::normal));
        label.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
    }

    // A stepper clamps what it is told to show, so a length past its ceiling
    // (an import too long to cut up; the model has none) would read as the
    // ceiling -- and the first step would then write that, shortening the
    // pattern. The ceiling moves out to the value instead, for this value
    // only: the next clip shown sets it again.
    void showLength (juce::Slider& slider, double bars)
    {
        slider.setRange (slider.getMinimum(), juce::jmax (maxEditableBars, bars), slider.getInterval());
        slider.setValue (bars, juce::dontSendNotification);
    }

    void styleStepper (juce::Slider& slider, double minimum, double maximum, double interval)
    {
        slider.setSliderStyle (juce::Slider::IncDecButtons);
        slider.setRange (minimum, maximum, interval);
        slider.setIncDecButtonsMode (juce::Slider::incDecButtonsDraggable_Vertical);
        slider.setViewportIgnoreDragFlag (true);   // a finger dragging it scrolls nothing
        // Wide enough for a bar count with its unit spelled out: a number of
        // bars with no unit beside it is exactly the ambiguity this panel had.
        slider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 76, 20);
    }

    // The colour of something the user should act on: a file that is not
    // where the song says it is.
    const juce::Colour warningColour (0xffe0a060);
} // namespace

ClipPropertiesPanel::ClipPropertiesPanel (juce::UndoManager& um)
    : undoManager (um)
{
    styleHeader (clipHeader, TRANS ("This clip"));
    styleHeader (patternHeader, TRANS ("Pattern"));
    styleHeader (audioHeader, TRANS ("Audio clip"));
    styleField (lengthLabel, TRANS ("Length"));
    styleField (transposeLabel, TRANS ("Transpose"));
    styleField (patternLengthLabel, TRANS ("Length"));
    styleField (startLabel, TRANS ("Start"));
    styleField (audioLengthLabel, TRANS ("Length"));
    styleField (offsetLabel, TRANS ("Offset"));

    titleLabel.setFont (uiFont (fonts::title, juce::Font::bold));
    titleLabel.setColour (juce::Label::textColourId, juce::Colours::white);

    for (auto* l : { &loopLabel, &patternLengthNote, &audioLengthNote, &offsetNote })
    {
        l->setFont (uiFont (fonts::small));
        l->setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    }

    missingLabel.setFont (uiFont (fonts::small));
    missingLabel.setColour (juce::Label::textColourId, warningColour);

    // Bars, because the playlist grid and its snapping are bar-based. A quarter
    // of a bar is the finest step the playlist can show usefully -- one beat in
    // 4/4, and whatever a quarter of the bar is in anything else.
    styleStepper (lengthSlider, 0.25, maxEditableBars, 0.25);
    styleStepper (patternLengthSlider, 0.25, maxEditableBars, 0.25);
    styleStepper (transposeSlider, -48.0, 48.0, 1.0);

    // An audio placement's start is in beats and its length in seconds, the
    // units the model stores (see AudioClip for why they differ), so what the
    // user types is what gets written. The floor on the length is the model's
    // own; the ceilings are just wide enough never to be hit.
    styleStepper (startSlider, 0.0, 100000.0, 0.25);
    styleStepper (audioLengthSlider, model::AudioClip::minLengthSeconds, 36000.0, 0.01);

    // A millisecond: a vocal is lined up by ear, finer than any grid. An hour
    // before the song, which a head left out never comes to.
    styleStepper (offsetSlider, -3600.0, 36000.0, 0.001);
    offsetNote.setText (TRANS ("From the song's start: more is later, below 0 leaves its beginning out"), juce::dontSendNotification);

    lengthSlider.setTextValueSuffix (" " + TRANS ("bars"));
    patternLengthSlider.setTextValueSuffix (" " + TRANS ("bars"));
    startSlider.setTextValueSuffix (" " + TRANS ("beats"));
    audioLengthSlider.setTextValueSuffix (" " + juce::translate ("seconds (unit)", "s"));

    offsetSlider.setTextValueSuffix (" " + juce::translate ("seconds (unit)", "s"));
    offsetSlider.setTooltip (TRANS ("Where its beginning falls, in seconds from the song's start; below 0 leaves that much of it out"));

    lengthSlider.onValueChange = [this] { applyClipLength(); };
    transposeSlider.onValueChange = [this] { applyTranspose(); };
    patternLengthSlider.onValueChange = [this] { applyPatternLength(); };
    startSlider.onValueChange = [this] { applyAudioStart(); };
    audioLengthSlider.onValueChange = [this] { applyAudioLength(); };
    offsetSlider.onValueChange = [this] { applyOffset(); };

    resetLengthButton.onClick = [this]
    {
        if (isRefreshing)
            return;

        undoManager.beginNewTransaction();

        for (auto& clip : liveSelection())
            clip.clearLength (&undoManager);
    };

    reloadButton.onClick = [this] { reloadAudioFile(); };
    relocateButton.onClick = [this] { relocateAudioFile(); };

    // Every selected picture clip takes the change, in one undo step per
    // pick or per knob drag.
    visualPanel.onEdit = [this] (VisualClipPanel::Edit change, bool newTransaction)
    {
        if (isRefreshing)
            return;

        if (newTransaction)
            undoManager.beginNewTransaction();

        // Those that show the same kind of thing: words are no setting of a
        // spectrum selected with them.
        const auto clips = liveVisualSelection();
        const auto contentOf = [this] (const model::VisualClip& clip)
        {
            const auto generator = song.findGenerator (clip.getGeneratorId());
            return generator ? generator->getVisualContent() : model::VisualContent::none;
        };

        for (const auto& clip : clips)
        {
            if (contentOf (clip) != contentOf (clips.front()))
                continue;

            model::VisualLook look (clip.state);
            change (look, &undoManager);
        }
    };

    editFlipbookButton.onClick = [this]
    {
        if (const auto clips = liveVisualSelection(); ! clips.empty() && onEditFlipbook)
            onEditFlipbook (clips.front().getFile());
    };

    reloadButton.setTooltip (TRANS ("Read the file from disk again"));
    relocateButton.setTooltip (TRANS ("Point this clip at another file"));

    for (auto* c : std::initializer_list<juce::Component*> {
             &titleLabel, &clipHeader, &lengthLabel, &lengthSlider, &loopLabel,
             &transposeLabel, &transposeSlider, &resetLengthButton,
             &patternHeader, &patternLengthLabel, &patternLengthSlider,
             &patternLengthNote,
             &audioHeader, &missingLabel, &startLabel, &startSlider,
             &audioLengthLabel, &audioLengthSlider, &audioLengthNote,
             &reloadButton, &relocateButton, &visualPanel, &editFlipbookButton,
             &offsetLabel, &offsetSlider, &offsetNote })
        content.addAndMakeVisible (c);

    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);

    song.state.addListener (this);
    portraits->addListener (this);
    refresh();
}

ClipPropertiesPanel::~ClipPropertiesPanel()
{
    portraits->removeListener (this);
    cancelPendingUpdate();
    song.state.removeListener (this);
}

void ClipPropertiesPanel::setSong (model::Song newSong)
{
    song.state.removeListener (this);
    song = std::move (newSong);
    song.state.addListener (this);

    selection.clear();
    refresh();
}

void ClipPropertiesPanel::setSelection (const std::vector<model::PlaylistItem>& items)
{
    selection = items;
    refresh();
}

template <typename Clip>
std::vector<Clip> ClipPropertiesPanel::selected (model::PlaylistItem::Kind kind) const
{
    std::vector<Clip> result;

    for (const auto& item : selection)
        if (item.getKind() == kind)
            result.emplace_back (item.state);

    return result;
}

double ClipPropertiesPanel::barPositionOf (double beat) const
{
    const auto position = song.toBarsAndBeats (beat);
    const auto beatsPerBar = song.getTimeSigAt (beat).getBeatsPerBar();

    return (double) position.bar + position.beat / juce::jmax (0.0625, beatsPerBar);
}

double ClipPropertiesPanel::beatAtBarPosition (double barPosition) const
{
    const auto bar = (int) std::floor (barPosition);
    const auto barStart = song.beatOfBar (bar);

    // The signature is read at the bar's own start rather than at barPosition,
    // because a change lands on a bar line: asking mid-bar would step into the
    // next signature for a position that is still inside this bar.
    return barStart + (barPosition - (double) bar) * song.getTimeSigAt (barStart).getBeatsPerBar();
}

model::TimeSignature ClipPropertiesPanel::selectedTimeSig() const
{
    const auto clips = liveSelection();

    return clips.empty() ? model::TimeSignature() : song.getTimeSigAt (clips.front().getStart());
}

bool ClipPropertiesPanel::selectedPatternSpansSignatures() const
{
    const auto clips = liveSelection();

    if (clips.empty() || ! songSignatureVaries (song))
        return false;

    const auto patternId = clips.front().getPatternId();
    const auto sig = selectedTimeSig();

    for (const auto& clip : song.getPlaylist().getClips())
        if (clip.getPatternId() == patternId && song.getTimeSigAt (clip.getStart()) != sig)
            return true;

    return false;
}

std::vector<model::PlaylistClip> ClipPropertiesPanel::liveSelection() const
{
    std::vector<model::PlaylistClip> result;

    // A clip removed from the playlist keeps a valid ValueTree, just an orphaned
    // one, so a stale selection would otherwise write into nothing.
    for (const auto& clip : selected<model::PlaylistClip> (model::PlaylistItem::Kind::pattern))
        if (clip.state.getParent().isValid() && patternFor (clip))
            result.push_back (clip);

    return result;
}

std::vector<model::AudioClip> ClipPropertiesPanel::liveAudioSelection() const
{
    std::vector<model::AudioClip> result;

    for (const auto& clip : selected<model::AudioClip> (model::PlaylistItem::Kind::audio))
        if (clip.state.getParent().isValid())
            result.push_back (clip);

    return result;
}

std::vector<model::VisualClip> ClipPropertiesPanel::liveVisualSelection() const
{
    std::vector<model::VisualClip> result;

    for (const auto& clip : selected<model::VisualClip> (model::PlaylistItem::Kind::visual))
        if (clip.state.getParent().isValid())
            result.push_back (clip);

    return result;
}

std::optional<model::Pattern> ClipPropertiesPanel::patternFor (const model::PlaylistClip& clip) const
{
    if (auto generator = song.findGenerator (clip.getGeneratorId()))
        return generator->findPattern (clip.getPatternId());

    return std::nullopt;
}

int ClipPropertiesPanel::countPlacementsOfSelectedPattern() const
{
    const auto clips = liveSelection();
    if (clips.empty())
        return 0;

    const auto patternId = clips.front().getPatternId();
    int count = 0;

    for (const auto& clip : song.getPlaylist().getClips())
        if (clip.getPatternId() == patternId)
            ++count;

    return count;
}

double ClipPropertiesPanel::fileLengthSeconds (const juce::File& file)
{
    // Keyed on the modification time as well as the path, so a Reload after
    // re-exporting the file shows the new length rather than the remembered
    // one.
    const auto stamp = file.getLastModificationTime();

    if (file != cachedLengthFile || stamp != cachedLengthStamp)
    {
        cachedLengthFile = file;
        cachedLengthStamp = stamp;
        cachedLengthSeconds = model::readAudioFileLengthSeconds (file);
    }

    return cachedLengthSeconds;
}

void ClipPropertiesPanel::refresh()
{
    cancelPendingUpdate();

    const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
    const auto clips = liveSelection();
    const auto audioClips = liveAudioSelection();

    // Pattern clips win a mixed selection: they are what the panel was built
    // for, and an audio placement selected alongside still moves, copies and
    // deletes with them.
    const auto visualClips = liveVisualSelection();
    const bool showPattern = ! clips.empty();
    const bool showAudio = ! showPattern && ! audioClips.empty();
    const bool showVisual = ! showPattern && ! showAudio && ! visualClips.empty();

    visualPanel.setVisible (showVisual);

    // Any other GIF is made a flipbook first, in a file of its own.
    const auto picture = showVisual ? visualClips.front().getFile() : juce::File();
    const bool isFlipbook = showVisual && visual::Flipbook::isFlipbookFile (picture);
    editFlipbookButton.setButtonText (isFlipbook ? TRANS ("Edit Flipbook...") : TRANS ("Edit as Flipbook..."));
    editFlipbookButton.setVisible (isFlipbook || (picture.existsAsFile() && picture.hasFileExtension ("gif")));

    for (auto* c : std::initializer_list<juce::Component*> {
             &clipHeader, &lengthLabel, &lengthSlider, &loopLabel, &transposeLabel,
             &transposeSlider, &resetLengthButton, &patternHeader,
             &patternLengthLabel, &patternLengthSlider, &patternLengthNote })
        c->setVisible (showPattern);

    for (auto* c : std::initializer_list<juce::Component*> {
             &audioHeader, &missingLabel, &startLabel, &startSlider,
             &audioLengthLabel, &audioLengthSlider, &audioLengthNote,
             &reloadButton, &relocateButton })
        c->setVisible (showAudio);

    for (auto* c : std::initializer_list<juce::Component*> { &offsetLabel, &offsetSlider, &offsetNote })
        c->setVisible (showPattern || showAudio);

    titleLabel.setTooltip ({});

    if (showVisual)
        refreshVisualClip (visualClips);

    // Which controls show decides how tall the content is.
    resized();

    if (showPattern)
        refreshPatternClip (clips);
    else if (showAudio)
        refreshAudioClip (audioClips);
    else if (! showVisual)
    {
        titleLabel.setText (TRANS ("No clip selected"), juce::dontSendNotification);
        titleLabel.setColour (juce::Label::textColourId, juce::Colour (0xff707078));
    }
}

void ClipPropertiesPanel::refreshOffset (const juce::ValueTree& clip, bool single)
{
    offsetSlider.setValue (model::PlaylistItem (clip).getHeadSeconds (song), juce::dontSendNotification);
    offsetSlider.setEnabled (single);   // as with the start: several would be stacked
}

void ClipPropertiesPanel::editOffset()
{
    refresh();

    if (! offsetSlider.isVisible() || ! offsetSlider.isEnabled())
        return;

    viewport.setViewPosition (0, juce::jmax (0, offsetNote.getBottom() - viewport.getHeight()));
    offsetSlider.showTextBox();
}

void ClipPropertiesPanel::refreshVisualClip (const std::vector<model::VisualClip>& clips)
{
    const auto& first = clips.front();
    const auto file = first.getFile();
    const auto generator = song.findGenerator (first.getGeneratorId());
    const auto shows = generator ? generator->getVisualContent() : model::VisualContent::pictures;
    const bool overlay = shows != model::VisualContent::pictures;

    titleLabel.setColour (juce::Label::textColourId,
                          overlay || file.existsAsFile() ? juce::Colours::white : warningColour);
    titleLabel.setText (clips.size() == 1 ? (generator ? visualClipName (song, *generator, first) : first.getName())
                                          : (overlay ? TRANS ("<n> clips selected") : TRANS ("<n> pictures selected")).replace ("<n>", juce::String ((int) clips.size())),
                        juce::dontSendNotification);
    titleLabel.setTooltip (overlay ? juce::String() : file.getFullPathName());

    if (const auto* kept = portraits->find (model::VisualLook (first.state).getPortrait()))
        portraits->want (juce::String (kept->id));

    // The first one's look; a change goes to all of them.
    visualPanel.setLook (model::VisualLook (first.state), shows, song, { first.getStart(), first.getEnd() });
}

void ClipPropertiesPanel::refreshPatternClip (const std::vector<model::PlaylistClip>& clips)
{
    titleLabel.setColour (juce::Label::textColourId, juce::Colours::white);

    const auto& first = clips.front();
    const auto pattern = *patternFor (first);
    const auto patternLength = pattern.getLengthBeats();

    titleLabel.setText (clips.size() == 1
                            ? pattern.getName()
                            : TRANS ("<n> clips selected").replace ("<n>", juce::String ((int) clips.size())),
                        juce::dontSendNotification);

    const auto clipStart = first.getStart();
    const auto clipLength = first.getLength (patternLength);

    // The clip sits at a known beat, so its length is measured along the song's
    // bars: four bars reads as four even if the signature changes inside it.
    showLength (lengthSlider, barPositionOf (clipStart + clipLength) - barPositionOf (clipStart));
    transposeSlider.setValue (first.getTranspose(), juce::dontSendNotification);

    refreshOffset (first.state, clips.size() == 1);

    // The pattern does not sit anywhere, so there is no bar map to measure it
    // along -- only the signature wherever the selected clip happens to be.
    const auto sig = selectedTimeSig();
    showLength (patternLengthSlider, patternLength / sig.getBeatsPerBar());

    // ... which is why the beats the model actually stores are printed beside
    // it, and why a pattern also placed under another signature says so: its
    // bar count here is not the one the user would read at that other clip.
    patternLengthNote.setText ((selectedPatternSpansSignatures() ? TRANS ("bars of <sig> here, <n> beats")
                                                                 : TRANS ("bars of <sig>, <n> beats"))
                                   .replace ("<sig>", timeSigText (sig))
                                   .replace ("<n>", trimmedNumber (patternLength)),
                               juce::dontSendNotification);

    const auto repeats = clipLength / juce::jmax (model::Pattern::minLengthBeats, first.getPlayedLength (patternLength));
    loopLabel.setText (repeats > 1.001 ? TRANS ("plays <n>x through").replace ("<n>", trimmedNumber (repeats))
                                       : repeats < 0.999 ? TRANS ("cut short") : juce::String(),
                       juce::dontSendNotification);

    const auto placements = countPlacementsOfSelectedPattern();
    styleHeader (patternHeader, placements > 1
                                    ? TRANS ("Pattern - affects all <n> placements").replace ("<n>", juce::String (placements))
                                    : TRANS ("Pattern"));
}

void ClipPropertiesPanel::refreshAudioClip (const std::vector<model::AudioClip>& clips)
{
    const auto& first = clips.front();
    const auto file = first.getFile();
    const bool single = clips.size() == 1;
    const bool missing = ! file.existsAsFile();

    // The file's name is the clip's name; the whole path is a tooltip away.
    titleLabel.setColour (juce::Label::textColourId, missing ? warningColour : juce::Colours::white);
    titleLabel.setText (single ? (model::FileRef::hasFile (first.state) ? model::FileRef::getFileName (first.state)
                                                                        : TRANS ("(no file)"))
                               : TRANS ("<n> audio clips selected").replace ("<n>", juce::String ((int) clips.size())),
                        juce::dontSendNotification);
    titleLabel.setTooltip (single ? file.getFullPathName() : juce::String());

    missingLabel.setText (missing ? TRANS ("File not found") : juce::String(), juce::dontSendNotification);

    startSlider.setValue (first.getStart(), juce::dontSendNotification);
    audioLengthSlider.setValue (first.getLengthSeconds(), juce::dontSendNotification);

    // Several clips can be trimmed to one length or re-read together, but
    // moving them all to one beat would stack them, and pointing them all at
    // one file is not a thing anyone means.
    startSlider.setEnabled (single);
    refreshOffset (first.state, single);
    relocateButton.setEnabled (single);

    // How much of the file there is to play, so a trimmed clip reads as such.
    const auto fileLength = missing ? 0.0 : fileLengthSeconds (file);
    audioLengthNote.setText (fileLength > 0.0 ? TRANS ("of <n> s in file").replace ("<n>", trimmedNumber (std::round (fileLength * 100.0) / 100.0))
                                              : juce::String(),
                             juce::dontSendNotification);
}

void ClipPropertiesPanel::applyClipLength()
{
    if (isRefreshing)
        return;

    undoManager.beginNewTransaction();
    const auto bars = lengthSlider.getValue();

    // Converted per clip rather than once: the bar count is what the user asked
    // for, and with several clips selected across a signature change the same
    // number of bars is a different number of beats at each of them.
    for (auto& clip : liveSelection())
    {
        const auto start = clip.getStart();
        clip.setLength (beatAtBarPosition (barPositionOf (start) + bars) - start, &undoManager);
    }
}

void ClipPropertiesPanel::applyTranspose()
{
    if (isRefreshing)
        return;

    undoManager.beginNewTransaction();
    const auto semitones = (int) transposeSlider.getValue();

    for (auto& clip : liveSelection())
        clip.setTranspose (semitones, &undoManager);
}

void ClipPropertiesPanel::applyPatternLength()
{
    if (isRefreshing)
        return;

    undoManager.beginNewTransaction();

    // The signature of the clip the user is looking at, which is the one the
    // spinner beside it is labelled with.
    const auto beats = patternLengthSlider.getValue() * selectedTimeSig().getBeatsPerBar();

    // Deliberately only the first selection's pattern: a multi-clip selection
    // can span several patterns, and quietly resizing all of them is exactly
    // the surprise this panel replaced. It is also the pattern the spinner was
    // filled in from, and whose signature the bars above were counted in.
    const auto clips = liveSelection();

    if (clips.empty())
        return;

    if (auto pattern = patternFor (clips.front()))
        pattern->setLengthBeats (beats, &undoManager);
}

void ClipPropertiesPanel::applyAudioStart()
{
    if (isRefreshing)
        return;

    // Only ever one clip: the spinner is disabled for more (see refresh).
    const auto clips = liveAudioSelection();

    if (clips.size() != 1)
        return;

    undoManager.beginNewTransaction();
    model::AudioClip (clips.front()).setStart (startSlider.getValue(), &undoManager);
}

void ClipPropertiesPanel::applyOffset()
{
    if (isRefreshing)
        return;

    // The clip the spinner was filled in from, and only when it is alone.
    const auto patterns = liveSelection();
    const auto audio = liveAudioSelection();

    if (patterns.empty() ? audio.size() != 1 : patterns.size() != 1)
        return;

    undoManager.beginNewTransaction();
    model::PlaylistItem (patterns.empty() ? audio.front().state : patterns.front().state)
        .moveHeadTo (offsetSlider.getValue(), song, &undoManager);

    // One that would have left nothing of the clip is held back, perhaps to
    // where it already was: then nothing in the song says to show it.
    triggerAsyncUpdate();
}

void ClipPropertiesPanel::applyAudioLength()
{
    if (isRefreshing)
        return;

    undoManager.beginNewTransaction();
    const auto seconds = audioLengthSlider.getValue();

    // The model clamps to its own floor; the spinner's range already matches
    // it, so what is shown afterwards is what was written.
    for (auto& clip : liveAudioSelection())
        clip.setLengthSeconds (seconds, &undoManager);
}

void ClipPropertiesPanel::reloadAudioFile()
{
    if (isRefreshing || ! onReloadAudioClip)
        return;

    for (const auto& clip : liveAudioSelection())
        onReloadAudioClip (clip.getId());

    // The file may have come back, or changed length; nothing in the model
    // moved, so no listener will ask for this.
    cachedLengthFile = juce::File();
    refresh();
}

void ClipPropertiesPanel::relocateAudioFile()
{
    const auto clips = liveAudioSelection();

    if (isRefreshing || clips.size() != 1)
        return;

    // Same shape as the missing-media dialog's Locate: the chooser opens where
    // the file was and filters on the extension it had, and the placement is
    // repointed through FileRef so the next save stores a fresh relative path.
    const auto node = clips.front().state;
    const auto name = model::FileRef::getFileName (node);
    const auto extension = name.fromLastOccurrenceOf (".", true, false);

    chooser = std::make_shared<juce::FileChooser> (name.isNotEmpty() ? TRANS ("Relocate <name>").replace ("<name>", name)
                                                                      : TRANS ("Relocate audio clip"),
                                                   model::FileRef::getFile (node).getParentDirectory(),
                                                   extension.isNotEmpty() ? "*" + extension : "*");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer (this), node] (const juce::FileChooser& fc)
    {
        const auto file = takeChosenFile (fc.getURLResult());

        // The clip can have been deleted while the dialog was up.
        if (safe == nullptr || file == juce::File() || ! node.isAChildOf (safe->song.state))
            return;

        // Undoable, unlike the load-time relink: the song was playing a file
        // and the user chose to make it play another.
        safe->undoManager.beginNewTransaction();
        model::AudioClip (node).setFile (file, &safe->undoManager);
    });
}

void ClipPropertiesPanel::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff2b2b30));
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawVerticalLine (0, 0.0f, (float) getHeight());
}

void ClipPropertiesPanel::resized()
{
    viewport.setBounds (getLocalBounds());

    // Laid out at the full width first; only if that does not fit is the
    // scroll bar's width given up for it.
    auto width = viewport.getWidth();

    if (layOutContent (width) > viewport.getHeight())
        width -= viewport.getScrollBarThickness();

    content.setSize (width, juce::jmax (viewport.getHeight(), layOutContent (width)));
}

int ClipPropertiesPanel::layOutContent (int width)
{
    auto area = juce::Rectangle<int> (width, 100000).reduced (8, 6);

    titleLabel.setBounds (area.removeFromTop (20));
    area.removeFromTop (8);

    auto row = [&area] (juce::Component& label, juce::Component& control)
    {
        auto line = area.removeFromTop (22);
        label.setBounds (line.removeFromLeft (66));
        control.setBounds (line);
        area.removeFromTop (4);
    };

    // The two layouts share the top of the panel; only one set is visible at
    // a time, so they are laid out over each other from a copy of the same
    // starting area.
    auto audioArea = area;

    auto offsetRow = [&]
    {
        row (offsetLabel, offsetSlider);
        offsetNote.setBounds (area.removeFromTop (30));
        area.removeFromTop (6);
    };

    const bool audioShows = audioHeader.isVisible();

    clipHeader.setBounds (area.removeFromTop (16));
    area.removeFromTop (2);

    if (! audioShows)
        offsetRow();

    row (lengthLabel, lengthSlider);

    // "Match pattern" sets the length, so it sits under the length it sets,
    // the length's note under both, and a gap before the transpose: under the
    // transpose it read as one of its buttons. The note keeps its line when
    // empty, so the button does not move while the length is stepped.
    resetLengthButton.setBounds (area.removeFromTop (22).withTrimmedLeft (66));
    loopLabel.setBounds (area.removeFromTop (14).withTrimmedLeft (66));
    area.removeFromTop (10);
    row (transposeLabel, transposeSlider);

    area.removeFromTop (14);
    patternHeader.setBounds (area.removeFromTop (16));
    area.removeFromTop (2);
    row (patternLengthLabel, patternLengthSlider);
    patternLengthNote.setBounds (area.removeFromTop (14));

    // The picture layout, over the same area again.
    {
        auto visualArea = audioArea;
        visualPanel.setBounds (visualArea.removeFromTop (visualPanel.getPreferredHeight (visualArea.getWidth())));
        visualArea.removeFromTop (6);
        editFlipbookButton.setBounds (visualArea.removeFromTop (22));
    }

    std::swap (area, audioArea);

    missingLabel.setBounds (area.removeFromTop (14));
    area.removeFromTop (4);
    audioHeader.setBounds (area.removeFromTop (16));
    area.removeFromTop (2);

    if (audioShows)
        offsetRow();

    row (startLabel, startSlider);
    row (audioLengthLabel, audioLengthSlider);
    audioLengthNote.setBounds (area.removeFromTop (14).withTrimmedLeft (66));
    area.removeFromTop (10);

    auto buttons = area.removeFromTop (22);
    reloadButton.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).withTrimmedRight (3));
    relocateButton.setBounds (buttons.withTrimmedLeft (3));

    // As tall as the lowest control showing: the three layouts differ.
    int bottom = 0;

    for (auto* c : content.getChildren())
        if (c->isVisible())
            bottom = juce::jmax (bottom, c->getBottom());

    return bottom + 6;
}

} // namespace carve::app

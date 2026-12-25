#include "BreakEditor.h"
#include "AccentColour.h"
#include "HelpLink.h"
#include "KeyNames.h"
#include "model/SongModel.h"

namespace carve::app
{

BreakSliceView::BreakSliceView()
{
    scrollBar.setAutoHide (false);
    scrollBar.addListener (this);
    addAndMakeVisible (scrollBar);
}

BreakSliceView::~BreakSliceView()
{
    scrollBar.removeListener (this);
}

void BreakSliceView::setAudio (std::shared_ptr<const plugins::BreakTarget::Audio> newAudio)
{
    if (newAudio == audio)
        return;

    audio = std::move (newAudio);
    peaksWidth = -1;
    setView (0.0, getLengthSeconds());
}

void BreakSliceView::setCuts (std::vector<double> newCuts)
{
    if (newCuts == cuts)
        return;

    // A cut added or removed renumbers the slices; the selection was a
    // number, so it would now light some other slice.
    if (newCuts.size() != cuts.size())
        selectedSlice = -1;

    cuts = std::move (newCuts);
    repaint();
}

void BreakSliceView::setPlaying (int slice, double seconds)
{
    if (slice == playingSlice && std::abs (seconds - playingSeconds) < 1.0e-4)
        return;

    playingSlice = slice;
    playingSeconds = seconds;
    repaint();
}

void BreakSliceView::paint (juce::Graphics& g)
{
    const auto bounds = contentArea();
    g.setColour (juce::Colour (0xff1c1c20));
    g.fillRect (getLocalBounds());

    if (audio == nullptr || getLengthSeconds() <= 0.0)
        return;

    g.reduceClipRegion (bounds);

    const auto shown = shownCuts();
    const auto waveArea = bounds.withTrimmedTop (numberRowHeight);

    // The slices, alternately shaded so each reads as one block, the
    // sounding one lit.
    for (int i = 0; i < (int) shown.size(); ++i)
    {
        const auto x0 = xFor (shown[(size_t) i]);
        const auto x1 = i + 1 < (int) shown.size() ? xFor (shown[(size_t) i + 1]) : xFor (getLengthSeconds());

        if (x1 < 0.0f || x0 > (float) getWidth())
            continue;

        auto block = juce::Rectangle<float> (x0, (float) waveArea.getY(), x1 - x0, (float) waveArea.getHeight());

        if (i == playingSlice)
            g.setColour (juce::Colour (0xff3a3020));
        else if (i == selectedSlice)
            g.setColour (juce::Colour (0xff2a3240));
        else
            g.setColour (i % 2 == 0 ? juce::Colour (0xff222228) : juce::Colour (0xff1c1c20));

        g.fillRect (block);

        g.setColour (juce::Colour (i == playingSlice ? 0xffffc070 : 0xff8a8a94));
        g.setFont (juce::FontOptions (11.0f));
        // Kept on screen while the slice's start is scrolled off it.
        const auto labelX = juce::jmax (x0, 0.0f);
        g.drawText (juce::String (i + 1), juce::Rectangle<float> (labelX + 3.0f, 0.0f, juce::jmax (0.0f, x1 - labelX - 4.0f),
                                                                (float) numberRowHeight),
                    juce::Justification::centredLeft, false);
    }

    // The audio before the first cut is not part of any slice.
    if (! shown.empty() && shown.front() > 0.0)
    {
        g.setColour (juce::Colour (0xaa101012));
        g.fillRect (juce::Rectangle<float> (0.0f, (float) waveArea.getY(), xFor (shown.front()),
                                            (float) waveArea.getHeight()));
    }

    drawWaveform (g, waveArea);

    // The cuts.
    for (int i = 0; i < (int) shown.size(); ++i)
    {
        const auto x = xFor (shown[(size_t) i]);
        const bool active = i == draggingCut || i == hoverCut;
        g.setColour (active ? juce::Colours::white : palette::accent());
        g.drawLine (x, 0.0f, x, (float) bounds.getBottom(), active ? 2.0f : 1.0f);

        // A handle at the top, so a cut reads as something to grab.
        juce::Path handle;
        handle.addTriangle (x - 5.0f, (float) numberRowHeight - 8.0f, x + 5.0f, (float) numberRowHeight - 8.0f,
                            x, (float) numberRowHeight);
        g.fillPath (handle);
    }

    if (playingSlice >= 0)
    {
        const auto x = xFor (playingSeconds);
        g.setColour (juce::Colour (0xccffffff));
        g.drawLine (x, (float) waveArea.getY(), x, (float) waveArea.getBottom(), 1.0f);
    }
}

void BreakSliceView::resized()
{
    peaksWidth = -1;
    scrollBar.setBounds (getLocalBounds().removeFromBottom (scrollBarHeight));
    updateScrollBar();
}

void BreakSliceView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (audio == nullptr)
        return;

    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        zoomAbout (std::pow (2.0, wheel.deltaY * (wheel.isReversed ? -2.0 : 2.0)), e.position.x);
        return;
    }

    // Sideways on a trackpad, or the plain wheel turned into sideways.
    const auto delta = std::abs (wheel.deltaX) > std::abs (wheel.deltaY) ? wheel.deltaX : wheel.deltaY;
    setView (viewStart - (wheel.isReversed ? -delta : delta) * visibleLength() * 0.5, visibleLength());
}

void BreakSliceView::mouseMagnify (const juce::MouseEvent& e, float scale)
{
    zoomAbout (scale, e.position.x);
}

void BreakSliceView::mouseMove (const juce::MouseEvent& e)
{
    const auto cut = cutAt (e.position.x);

    if (cut != hoverCut)
    {
        hoverCut = cut;
        setMouseCursor (cut >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void BreakSliceView::mouseExit (const juce::MouseEvent&)
{
    if (hoverCut >= 0)
    {
        hoverCut = -1;
        repaint();
    }
}

void BreakSliceView::mouseDown (const juce::MouseEvent& e)
{
    if (audio == nullptr)
        return;

    const auto cut = cutAt (e.position.x);

    if (e.mods.isPopupMenu())
    {
        if (cut < 0)
        {
            showSliceMenu (sliceAt (secondsFor (e.position.x)));
            return;
        }

        if (cut >= 0 && cuts.size() > 1)
        {
            juce::PopupMenu menu;
            menu.addItem (1, TRANS ("Remove cut <n>").replace ("<n>", juce::String (cut + 1)));
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                                          .withMousePosition(),
                                [safe = juce::Component::SafePointer<BreakSliceView> (this), cut] (int result)
            {
                if (result == 1 && safe != nullptr && safe->onCutRemoved)
                    safe->onCutRemoved (cut);
            });
        }

        return;
    }

    if (cut >= 0)
    {
        draggingCut = cut;
        dragSeconds = cuts[(size_t) cut];
        dragMoved = false;
        repaint();
        return;
    }

    if (const auto slice = sliceAt (secondsFor (e.position.x)); slice >= 0)
    {
        selectedSlice = slice;
        repaint();

        if (onSliceClicked)
            onSliceClicked (slice);
    }
}

void BreakSliceView::mouseDrag (const juce::MouseEvent& e)
{
    if (draggingCut < 0)
        return;

    // Kept between its neighbours here as the model will keep it, so
    // what is drawn is where it lands.
    const auto low = draggingCut > 0 ? cuts[(size_t) draggingCut - 1] + minGap : 0.0;
    const auto high = draggingCut + 1 < (int) cuts.size() ? cuts[(size_t) draggingCut + 1] - minGap
                                                          : getLengthSeconds() - minGap;

    dragSeconds = juce::jlimit (low, juce::jmax (low, high), snap (secondsFor (e.position.x), e.mods));
    dragMoved = true;
    repaint();
}

void BreakSliceView::mouseUp (const juce::MouseEvent&)
{
    if (draggingCut < 0)
        return;

    const auto index = draggingCut;
    draggingCut = -1;
    repaint();

    if (dragMoved && onCutMoved)
        onCutMoved (index, dragSeconds);
}

void BreakSliceView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (audio == nullptr || cutAt (e.position.x) >= 0)
        return;

    if (onCutAdded)
        onCutAdded (snap (secondsFor (e.position.x), e.mods));
}

void BreakSliceView::showSliceMenu (int slice)
{
    if (! onSendSlicesToKit || cuts.empty())
        return;

    const auto kits = getDrumKits ? getDrumKits() : std::vector<std::pair<juce::String, juce::String>>();

    // Item ids: 1 + kit index (0 = a new kit), offset by which slices.
    constexpr int allOffset = 1000;

    auto kitMenu = [&kits] (int offset)
    {
        juce::PopupMenu menu;
        menu.addItem (offset + 1, TRANS ("New Drum Kit"));

        if (! kits.empty())
            menu.addSeparator();

        for (int i = 0; i < (int) kits.size(); ++i)
            menu.addItem (offset + 2 + i, kits[(size_t) i].second);

        return menu;
    };

    juce::PopupMenu menu;

    if (slice >= 0)
        menu.addSubMenu (TRANS ("Send Slice <n> to").replace ("<n>", juce::String (slice + 1)), kitMenu (0));

    menu.addSubMenu (TRANS ("Send All Slices to"), kitMenu (allOffset));

    showMenuForThisPlatform (menu, juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(),
                        [safe = juce::Component::SafePointer<BreakSliceView> (this), slice, kits,
                         count = (int) cuts.size()] (int result)
    {
        if (result <= 0 || safe == nullptr || ! safe->onSendSlicesToKit)
            return;

        const bool all = result > allOffset;
        const int kit = (all ? result - allOffset : result) - 2;
        const auto kitId = kit >= 0 && kit < (int) kits.size() ? kits[(size_t) kit].first : juce::String();

        std::vector<int> slices;

        if (all)
            for (int i = 0; i < count; ++i)
                slices.push_back (i);
        else
            slices.push_back (slice);

        safe->onSendSlicesToKit (slices, kitId);
    });
}

void BreakSliceView::setView (double start, double length)
{
    const auto total = getLengthSeconds();
    length = total > 0.0 ? juce::jlimit (juce::jmin (minVisibleSeconds, total), total, length) : 0.0;
    start = juce::jlimit (0.0, juce::jmax (0.0, total - length), start);

    if (std::abs (start - viewStart) < 1.0e-12 && std::abs (length - viewLength) < 1.0e-12)
    {
        updateScrollBar();
        return;
    }

    viewStart = start;
    viewLength = length;
    updateScrollBar();
    repaint();

    if (onViewChanged)
        onViewChanged();
}

void BreakSliceView::zoomAbout (double factor, float x)
{
    if (audio == nullptr || factor <= 0.0)
        return;

    const auto anchor = secondsFor (x);
    const auto length = visibleLength() / factor;
    const auto fraction = (double) x / juce::jmax (1, getWidth());
    setView (anchor - fraction * length, length);
}

void BreakSliceView::updateScrollBar()
{
    scrollBar.setRangeLimits (0.0, juce::jmax (1.0e-6, getLengthSeconds()), juce::dontSendNotification);
    scrollBar.setCurrentRange (viewStart, juce::jmax (1.0e-6, visibleLength()), juce::dontSendNotification);
}

void BreakSliceView::scrollBarMoved (juce::ScrollBar*, double newRangeStart)
{
    setView (newRangeStart, visibleLength());
}

std::vector<double> BreakSliceView::shownCuts() const
{
    auto shown = cuts;

    if (draggingCut >= 0 && draggingCut < (int) shown.size())
        shown[(size_t) draggingCut] = dragSeconds;

    return shown;
}

float BreakSliceView::xFor (double seconds) const
{
    const auto length = visibleLength();
    return length > 0.0 ? (float) ((seconds - viewStart) / length * getWidth()) : 0.0f;
}

double BreakSliceView::secondsFor (float x) const
{
    return juce::jlimit (0.0, getLengthSeconds(),
                         viewStart + (double) x / juce::jmax (1, getWidth()) * visibleLength());
}

double BreakSliceView::snap (double seconds, const juce::ModifierKeys& mods) const
{
    if (audio == nullptr || mods.isAltDown())
        return seconds;

    return plugins::breakanalysis::snapToZeroCrossing (audio->buffer, audio->sampleRate, seconds);
}

int BreakSliceView::cutAt (float x) const
{
    int best = -1;
    float bestDistance = 5.0f;

    for (int i = 0; i < (int) cuts.size(); ++i)
        if (const auto distance = std::abs (xFor (cuts[(size_t) i]) - x); distance <= bestDistance)
        {
            best = i;
            bestDistance = distance;
        }

    return best;
}

int BreakSliceView::sliceAt (double seconds) const
{
    int slice = -1;

    for (int i = 0; i < (int) cuts.size(); ++i)
        if (seconds >= cuts[(size_t) i])
            slice = i;

    return slice;
}

void BreakSliceView::drawWaveform (juce::Graphics& g, juce::Rectangle<int> area)
{
    const int width = area.getWidth();

    if (width <= 0)
        return;

    // The peaks per column, computed again only when the width, the view
    // or the loop changes: a few hundred columns of a few frames each.
    if (peaksWidth != width || std::abs (peaksStart - viewStart) > 1.0e-12
         || std::abs (peaksLength - visibleLength()) > 1.0e-12)
    {
        peaksWidth = width;
        peaksStart = viewStart;
        peaksLength = visibleLength();
        peaks.assign ((size_t) width, { 0.0f, 0.0f });

        const auto& buffer = audio->buffer;
        const int frames = buffer.getNumSamples();
        const double firstFrame = viewStart * audio->sampleRate;
        const double framesPerColumn = visibleLength() * audio->sampleRate / width;

        for (int x = 0; x < width; ++x)
        {
            const int from = juce::jlimit (0, juce::jmax (0, frames - 1), (int) (firstFrame + x * framesPerColumn));
            const int to = juce::jlimit (from + 1, frames, (int) (firstFrame + (x + 1) * framesPerColumn));
            float low = 0.0f, high = 0.0f;

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                const auto range = buffer.findMinMax (ch, from, juce::jmin (frames, to) - from);
                low = juce::jmin (low, range.getStart());
                high = juce::jmax (high, range.getEnd());
            }

            peaks[(size_t) x] = { low, high };
        }
    }

    const auto centre = (float) area.getCentreY();
    const auto half = (float) area.getHeight() * 0.48f;

    g.setColour (juce::Colour (0xff7fb3d5));

    for (int x = 0; x < width; ++x)
    {
        const auto [low, high] = peaks[(size_t) x];
        g.drawVerticalLine (area.getX() + x, centre - high * half, centre - low * half + 1.0f);
    }
}

BreakEditor::BreakEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::none)
{
    setNaturalSize (760, 340);

    loadButton.onClick = [this] { if (onLoadBreak) onLoadBreak(); };
    addAndMakeVisible (loadButton);

    helpButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff3d3d46));
    helpButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xffd8d8dc));
    helpButton.setTooltip (TRANS ("How this works, with the sound to try, in the interactive help (opens the browser)"));
    helpButton.onClick = [] { helpPageFor (plugins::BreakTarget::Slicer::info.xmlTypeName).launchInDefaultBrowser(); };
    addAndMakeVisible (helpButton);

    fileLabel.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8de));
    fileLabel.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (fileLabel);

    barsLabel.setText (TRANS ("Bars"), juce::dontSendNotification);
    barsLabel.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
    addAndMakeVisible (barsLabel);

    for (int bars : { 1, 2, 4, 8, 16 })
        barsBox.addItem (juce::String (bars), bars);

    barsBox.onChange = [this]
    {
        if (const int bars = barsBox.getSelectedId(); bars > 0 && bars != shownBars && onBarsChanged)
            onBarsChanged (bars);
    };
    addAndMakeVisible (barsBox);

    bpmLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
    addAndMakeVisible (bpmLabel);

    repitchToggle.setTooltip (TRANS ("Play the whole loop faster or slower with the song's tempo, pitch and all. "
                                    "Off, each slice plays as recorded and only its start follows the beat."));
    repitchToggle.onClick = [this]
    {
        if (onRepitchChanged)
            onRepitchChanged (repitchToggle.getToggleState());
    };
    addAndMakeVisible (repitchToggle);

    slicesLabel.setText (TRANS ("Slice"), juce::dontSendNotification);
    slicesLabel.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
    addAndMakeVisible (slicesLabel);

    for (int i = 0; i < (int) divideButtons.size(); ++i)
    {
        const int count = 4 << i;   // 4, 8, 16, 32
        auto& button = divideButtons[(size_t) i];
        button.setButtonText (juce::String (count));
        button.setTooltip (TRANS ("Cut the loop into <n> equal slices").replace ("<n>", juce::String (count)));
        button.onClick = [this, count] { divideEvenly (count); };
        addAndMakeVisible (button);
    }

    detectButton.setTooltip (TRANS ("Cut at the hits: wherever the loop gets suddenly louder"));
    detectButton.onClick = [this] { detect(); };
    addAndMakeVisible (detectButton);

    sensitivity.setSliderStyle (juce::Slider::LinearHorizontal);
    sensitivity.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    sensitivity.setRange (0.0, 1.0, 0.01);
    sensitivity.setValue (0.5, juce::dontSendNotification);
    sensitivity.setTooltip (TRANS ("How quiet a hit Detect still cuts at: left for only the big hits, right for every ghost note"));
    setAccentColour (sensitivity, juce::Slider::trackColourId, palette::accent);
    addAndMakeVisible (sensitivity);

    zoomOutButton.setTooltip (keynames::forPlatform (TRANS ("Zoom out (cmd-scroll or pinch on the waveform)")));
    zoomInButton.setTooltip (keynames::forPlatform (TRANS ("Zoom in (cmd-scroll or pinch on the waveform)")));
    fitButton.setTooltip (TRANS ("Show the whole loop"));
    zoomOutButton.onClick = [this] { slices.zoomBy (0.5); };
    zoomInButton.onClick = [this] { slices.zoomBy (2.0); };
    fitButton.onClick = [this] { slices.zoomToFit(); };
    zoomOutButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    zoomInButton.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    fitButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    for (auto* button : { &zoomOutButton, &zoomInButton, &fitButton })
        addAndMakeVisible (button);

    slices.onViewChanged = [this] { fitButton.setEnabled (slices.isZoomedIn()); };
    fitButton.setEnabled (false);

    countLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
    countLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (countLabel);

    slices.onCutMoved = [this] (int index, double seconds) { if (onCutMoved) onCutMoved (index, seconds); };
    slices.onCutAdded = [this] (double seconds) { if (onCutAdded) onCutAdded (seconds); };
    slices.onCutRemoved = [this] (int index) { if (onCutRemoved) onCutRemoved (index); };
    slices.getDrumKits = [this]
    {
        return getDrumKits ? getDrumKits() : std::vector<std::pair<juce::String, juce::String>>();
    };
    slices.onSendSlicesToKit = [this] (const std::vector<int>& chosen, const juce::String& kitId)
    {
        if (onSendSlicesToKit)
            onSendSlicesToKit (chosen, kitId);
    };
    slices.onSliceClicked = [this] (int slice)
    {
        if (onPreviewNote)
            onPreviewNote (plugins::BreakTarget::firstNote + slice, 100);
    };
    addAndMakeVisible (slices);

    hint.setText (isTouchUi ? TRANS ("Tap a slice to hear it. Double tap to cut, drag a cut to move it, pinch to zoom.")
                            : keynames::forPlatform (TRANS ("Click a slice to hear it.  Double-click to cut, drag a cut to move it (Alt: no snap), "
                        "right-click to remove.  Cmd-scroll or pinch to zoom, scroll to move.")),
                  juce::dontSendNotification);
    hint.setColour (juce::Label::textColourId, juce::Colour (0xff5e5e68));
    hint.setJustificationType (juce::Justification::centred);
    hint.setMinimumHorizontalScale (0.6f);
    addAndMakeVisible (hint);

    recent.onChosen = [this] (const juce::File& file) { if (onRecentChosen) onRecentChosen (file); };
    addChildComponent (recent);

    dropHint.setText (isTouchUi ? TRANS ("Load a drum loop") : TRANS ("Load a drum loop, or drop one here"), juce::dontSendNotification);
    dropHint.setColour (juce::Label::textColourId, juce::Colour (0xff5e5e68));
    dropHint.setJustificationType (juce::Justification::centred);
    addChildComponent (dropHint);

    poll();
    startPolling (30);
}

void BreakEditor::setModel (const std::vector<double>& cuts, int bars, bool repitch, double beatsPerBar)
{
    slices.setCuts (cuts);
    shownBars = bars;
    shownBeatsPerBar = beatsPerBar;

    if (barsBox.indexOfItemId (bars) < 0)
        barsBox.addItem (juce::String (bars), bars);

    barsBox.setSelectedId (bars, juce::dontSendNotification);
    repitchToggle.setToggleState (repitch, juce::dontSendNotification);
    updateLabels();
}

void BreakEditor::refreshFromModel (const model::Generator* generator, const juce::String&, const EditorHost& host)
{
    if (generator != nullptr)
        setModel (generator->getBreakSlices(), generator->getBreakBars(),
                  generator->isBreakRepitched(), host.getBeatsPerBar());
}

void BreakEditor::paint (juce::Graphics& g)
{
    InstrumentEditorBase::paint (g);

    if (dragOver)
    {
        g.setColour (juce::Colours::white);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (2.0f), 6.0f, 2.0f);
    }
}

int BreakEditor::getFoldedHeight (int) const
{
    return 420;
}

void BreakEditor::resized()
{
    auto area = getLocalBounds().reduced (12);

    if (isFolded())
    {
        auto nextRow = [&area]
        {
            auto next = area.removeFromTop (26);
            area.removeFromTop (6);
            return next;
        };

        auto row = nextRow();
        loadButton.setBounds (row.removeFromLeft (110));
        helpButton.setBounds (row.removeFromRight (26));
        fileLabel.setBounds (row.reduced (6, 0));

        row = nextRow();
        barsLabel.setBounds (row.removeFromLeft (36));
        barsBox.setBounds (row.removeFromLeft (56));
        bpmLabel.setBounds (row.removeFromLeft (84));
        repitchToggle.setBounds (row.removeFromRight (90));

        row = nextRow();
        slicesLabel.setBounds (row.removeFromLeft (40));
        for (auto& button : divideButtons)
        {
            button.setBounds (row.removeFromLeft (40));
            row.removeFromLeft (4);
        }
        countLabel.setBounds (row);

        row = nextRow();
        detectButton.setBounds (row.removeFromLeft (64));
        row.removeFromLeft (4);
        fitButton.setBounds (row.removeFromRight (40));
        zoomInButton.setBounds (row.removeFromRight (28));
        zoomOutButton.setBounds (row.removeFromRight (28));
        row.removeFromRight (4);
        sensitivity.setBounds (row);
    }
    else
    {
        auto top = area.removeFromTop (26);
        loadButton.setBounds (top.removeFromLeft (110));
        top.removeFromLeft (10);
        helpButton.setBounds (top.removeFromRight (26));
        top.removeFromRight (8);
        repitchToggle.setBounds (top.removeFromRight (90));
        top.removeFromRight (8);
        bpmLabel.setBounds (top.removeFromRight (84));
        barsBox.setBounds (top.removeFromRight (56));
        barsLabel.setBounds (top.removeFromRight (36));
        top.removeFromRight (8);
        fileLabel.setBounds (top);

        area.removeFromTop (8);
        auto row = area.removeFromTop (24);
        slicesLabel.setBounds (row.removeFromLeft (40));

        for (auto& button : divideButtons)
        {
            button.setBounds (row.removeFromLeft (40));
            row.removeFromLeft (4);
        }

        row.removeFromLeft (12);
        detectButton.setBounds (row.removeFromLeft (64));
        row.removeFromLeft (6);
        sensitivity.setBounds (row.removeFromLeft (110));
        fitButton.setBounds (row.removeFromRight (40));
        zoomInButton.setBounds (row.removeFromRight (28));
        zoomOutButton.setBounds (row.removeFromRight (28));
        row.removeFromRight (10);
        countLabel.setBounds (row);
    }

    area.removeFromTop (8);
    hint.setBounds (area.removeFromBottom (isFolded() ? 52 : 20));
    area.removeFromBottom (4);
    slices.setBounds (area);

    // In the waveform's place while there is no loop.
    auto empty = area;
    dropHint.setBounds (empty.removeFromBottom (24));
    recent.setBounds (empty.withSizeKeepingCentre (juce::jmin (empty.getWidth(), 360), empty.getHeight()));
}

bool BreakEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    return isInterestedInAudioFiles && isInterestedInAudioFiles (files);
}

void BreakEditor::filesDropped (const juce::StringArray& files, int, int)
{
    setDragOver (false);

    for (const auto& path : files)
        if (isInterestedInAudioFiles && isInterestedInAudioFiles (juce::StringArray (path)))
        {
            if (onBreakDropped)
                onBreakDropped (juce::File (path));

            return;
        }
}

void BreakEditor::refreshFromPlugin (plugins::BreakTarget& slicer)
{
    auto audio = slicer.getAudio();
    const auto error = slicer.getLoadError();

    if (! shownOnce || audio != shownAudio || error != shownError)
    {
        shownOnce = true;
        shownAudio = audio;
        shownError = error;
        slices.setAudio (audio);

        const bool empty = audio == nullptr;
        slices.setVisible (! empty);
        recent.setVisible (empty);
        dropHint.setVisible (empty);

        for (auto& button : divideButtons)
            button.setEnabled (! empty);

        detectButton.setEnabled (! empty);
        sensitivity.setEnabled (! empty);
        zoomOutButton.setEnabled (! empty);
        zoomInButton.setEnabled (! empty);
        fitButton.setEnabled (slices.isZoomedIn());
        updateLabels();
    }

    slices.setPlaying (slicer.getPlayingSlice(), slicer.getPlayingSeconds());
}

void BreakEditor::updateLabels()
{
    const auto length = shownAudio != nullptr ? shownAudio->getLengthSeconds() : 0.0;

    if (shownError.isNotEmpty())
        fileLabel.setText (shownError, juce::dontSendNotification);
    else if (shownAudio == nullptr)
        fileLabel.setText (TRANS ("No loop loaded"), juce::dontSendNotification);
    else
        fileLabel.setText (shownAudio->file.getFileName() + "   (" + juce::String (length, 2) + " s)",
                           juce::dontSendNotification);

    fileLabel.setColour (juce::Label::textColourId,
                         juce::Colour (shownError.isNotEmpty() ? 0xffe0a060 : 0xffd8d8de));

    bpmLabel.setText (length > 0.0 ? juce::String (shownBars * shownBeatsPerBar * 60.0 / length, 1) + " BPM"
                                   : juce::String(),
                      juce::dontSendNotification);

    const auto count = (int) slices.getCuts().size();
    countLabel.setText (shownAudio != nullptr ? juce::String (count) + (count == 1 ? " slice" : " slices")
                                              : juce::String(),
                        juce::dontSendNotification);
}

void BreakEditor::divideEvenly (int count)
{
    const auto length = slices.getLengthSeconds();

    if (length <= 0.0 || ! onCutsReplaced)
        return;

    std::vector<double> cuts;

    for (int i = 0; i < count; ++i)
        cuts.push_back (length * i / count);

    onCutsReplaced (cuts);
}

void BreakEditor::detect()
{
    if (shownAudio == nullptr || ! onCutsReplaced)
        return;

    onCutsReplaced (plugins::breakanalysis::detectTransients (shownAudio->buffer, shownAudio->sampleRate,
                                                              sensitivity.getValue(), 64));
}

void BreakEditor::setDragOver (bool over)
{
    if (dragOver != over)
    {
        dragOver = over;
        repaint();
    }
}

} // namespace carve::app

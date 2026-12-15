#include "UtauEditor.h"
#include "HelpLink.h"

namespace carve::app
{

UtauEditor::UtauEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::none)
{
    const model::Generator::VoiceStyle defaults;

    addKnob (voice, model::ids::voiceGender, "Gender", -100.0, 100.0, 1.0, defaults.gender, {},
             "Formants: + a deeper, older voice, - a lighter, younger one. The pitch stays where it is.");
    addKnob (voice, model::ids::voiceBreath, "Breath", 0.0, 100.0, 1.0, defaults.breath, {},
             "How much breath is in the voice. 50 is as recorded.");
    addKnob (voice, model::ids::voiceBrightness, "Brightness", -100.0, 100.0, 1.0, defaults.brightness, {},
             "Tilts the tone: + brighter and more forward, - darker and softer.");
    addKnob (voice, model::ids::voiceModulation, "Modulation", 0.0, 100.0, 1.0, defaults.modulation, {},
             "How much of the recording's own pitch wobble is kept. 0 sings dead on the note.");
    addKnob (voice, model::ids::voiceNormalize, "Normalize", 0.0, 100.0, 1.0, defaults.normalize, {},
             "Evens out the recordings' levels, as UTAU's resamplers do: each is brought this far to one level. 0 sings them as recorded.");
    addKnob (voice, model::ids::voiceGain, "Gain", -24.0, 24.0, 0.1, defaults.gain, " dB",
             "The singer's level, for a voicebank recorded quiet or loud. Changes nothing but the volume, at once.");

    addKnob (expression, model::ids::voiceVibrato, "Vibrato", 0.0, 100.0, 1.0, defaults.vibrato, {},
             "A vibrato that grows in once a note is held. 100 is half a semitone either way.");
    addKnob (expression, model::ids::voiceVibratoRate, "Rate", 3.0, 8.0, 0.1, defaults.vibratoRate, " Hz",
             "How fast the vibrato goes.");
    addKnob (expression, model::ids::voicePortamento, "Portamento", 0.0, 200.0, 1.0, defaults.portamento, " ms",
             "How long the glide into a note that follows straight on takes, either side of its start.");
    addKnob (expression, model::ids::voiceSnap, "Snap", 0.0, 100.0, 1.0, defaults.snap, {},
             "Pulls the pitch onto the semitones, as a hard-tuned voice: at 100 glides jump a semitone at a time and the vibrato goes flat. 0 leaves it free.");
    addKnob (expression, model::ids::voiceOvershoot, "Overshoot", 0.0, 100.0, 1.0, defaults.overshoot, {},
             "A leap lands past the note and springs back, and a step up first dips away from it, as singers do: at 100 by 14% of the leap (a semitone at most), and 10% for the dip. Lighter on the way down. 0 lands right on it.");
    addKnob (expression, model::ids::voiceScoop, "Scoop", 0.0, 100.0, 1.0, defaults.scoop, {},
             "Reaches up into a high, long note from below (shakuri): only a note higher than the one before, not lower than the one after, and long enough. A quick flick up from as much as 1.2 semitones under, over about 80 ms. 0 for none.");

    for (auto* section : { &voice, &expression })
    {
        section->setDrawsBackground (true);
        addAndMakeVisible (*section);
    }

    pitchPreview.valueOf = [this] (const juce::Identifier& id, double fallback) { return knobValue (id, fallback); };
    pitchPreview.setTooltip (TRANS ("A short phrase sung with the Expression knobs as they are set: the glides, the vibrato, Snap's steps."));
    addAndMakeVisible (pitchPreview);

    singerButton.onClick = [this] { showSingerMenu(); };
    addAndMakeVisible (singerButton);

    helpButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff3d3d46));
    helpButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xffd8d8dc));
    helpButton.setTooltip (TRANS ("How UTAU singing works, in the interactive help (opens the browser)"));
    helpButton.onClick = [] { helpPageFor (plugins::UtauKernel::info.xmlTypeName).launchInDefaultBrowser(); };
    addAndMakeVisible (helpButton);

    statusLabel.setMinimumHorizontalScale (0.7f);
    statusLabel.setFont (uiFont (fonts::small));
    addAndMakeVisible (statusLabel);

    recent.onChosen = [this] (const juce::File& folder) { if (onRecentChosen) onRecentChosen (folder); };
    addChildComponent (recent);

    // Last: setSize lays the children out, and the knobs only exist once
    // addKnob has made them. Sized first, they kept no bounds at all.
    setSize (getMinWidth() * 2, getMinHeightFor (getMinWidth() * 2));

    poll();
    startPolling (4);
}

void UtauEditor::setVoiceStyle (const model::Generator::VoiceStyle& style)
{
    const std::pair<juce::Identifier, double> values[] = {
        { model::ids::voiceGender, style.gender }, { model::ids::voiceBreath, style.breath },
        { model::ids::voiceBrightness, style.brightness }, { model::ids::voiceModulation, style.modulation }, { model::ids::voiceNormalize, style.normalize }, { model::ids::voiceGain, style.gain },
        { model::ids::voiceVibrato, style.vibrato }, { model::ids::voiceVibratoRate, style.vibratoRate },
        { model::ids::voicePortamento, style.portamento }, { model::ids::voiceSnap, style.snap },
        { model::ids::voiceOvershoot, style.overshoot },
        { model::ids::voiceScoop, style.scoop } };

    for (const auto& [id, value] : values)
        for (auto& entry : knobs)
            if (entry.id == id)
                entry.knob->setValue (value);

    pitchPreview.repaint();
}

void UtauEditor::setPattern (std::optional<model::Pattern> newPattern)
{
    pattern = std::move (newPattern);
    poll();
}

void UtauEditor::refreshFromModel (const model::Generator* generator, const juce::String& selectedPatternId,
                                   const EditorHost&)
{
    setPattern (generator != nullptr ? generator->findPattern (selectedPatternId) : std::nullopt);

    if (generator != nullptr)
        setVoiceStyle (generator->getVoiceStyle());
}

void UtauEditor::paint (juce::Graphics& g)
{
    InstrumentEditorBase::paint (g);

    if (dragOver)
    {
        g.setColour (juce::Colours::white);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (2.0f), 6.0f, 2.0f);
    }
}

void UtauEditor::fitTo (juce::Rectangle<int> area, int bar)
{
    const auto width = juce::jmax (getMinWidth(), area.getWidth());
    auto minHeight = getMinHeightFor (width);

    // A scroll bar along the bottom takes from the height, one down
    // the side from the width (which may then stack the sections).
    const auto across = width > area.getWidth();
    auto fitWidth = width;

    if (minHeight > area.getHeight() - (across ? bar : 0))
    {
        fitWidth = juce::jmax (getMinWidth(), area.getWidth() - bar);
        minHeight = getMinHeightFor (fitWidth);
    }

    setSize (fitWidth, juce::jmax (minHeight, area.getHeight() - (fitWidth > area.getWidth() ? bar : 0)));
}

int UtauEditor::getMinWidth() const
{
    return margin * 2 + juce::jmax (voice.getPreferredWidth(), expression.getPreferredWidth());
}

int UtauEditor::getMinHeightFor (int width) const
{
    const auto top = margin * 2 + singerHeight + 4 + statusHeight + 6;
    const auto sections = sideBySide (width) ? juce::jmax (voice.getPreferredHeight(), expression.getPreferredHeight())
                                             : voice.getPreferredHeight() + sectionGap + expression.getPreferredHeight();
    return top + sections + sectionGap + previewHeight;
}

void UtauEditor::resized()
{
    auto area = getLocalBounds().reduced (margin);

    // The singer menu and what is going on with it run along the top, as
    // wide as there is room for and no wider than reads well.
    auto top = area.removeFromTop (singerHeight);
    helpButton.setBounds (top.removeFromRight (26).withSizeKeepingCentre (26, 26));
    top.removeFromRight (8);
    singerButton.setBounds (top.withWidth (juce::jmin (top.getWidth(), maxSingerWidth)));
    area.removeFromTop (4);
    statusLabel.setBounds (area.removeFromTop (statusHeight));
    area.removeFromTop (6);

    // Without a voicebank there is nothing to colour: the singers on
    // offer take the knobs' place, and all the room there is.
    recent.setBounds (area.withWidth (juce::jmin (area.getWidth(), maxSingerWidth)));

    voice.setBounds (area.getX(), area.getY(), voice.getPreferredWidth(), voice.getPreferredHeight());

    if (sideBySide (getWidth()))
        expression.setBounds (voice.getRight() + sectionGap, area.getY(),
                              expression.getPreferredWidth(), expression.getPreferredHeight());
    else
        expression.setBounds (area.getX(), voice.getBottom() + sectionGap,
                              expression.getPreferredWidth(), expression.getPreferredHeight());

    // Under the knobs, as wide as they run.
    const auto right = juce::jmax (voice.getRight(), expression.getRight());
    pitchPreview.setBounds (area.getX(), juce::jmax (voice.getBottom(), expression.getBottom()) + sectionGap,
                            right - area.getX(), previewHeight);
}

bool UtauEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    // A voicebank's folder, or the zip it came in.
    return files.size() == 1
        && (juce::File (files[0]).isDirectory() || juce::File (files[0]).hasFileExtension ("zip"));
}

void UtauEditor::filesDropped (const juce::StringArray& files, int, int)
{
    setDragOver (false);

    if (onVoicebankDropped && ! files.isEmpty())
        onVoicebankDropped (juce::File (files[0]));
}

bool UtauEditor::sideBySide (int width) const
{
    return width - margin * 2 >= voice.getPreferredWidth() + sectionGap + expression.getPreferredWidth();
}

UtauEditor::SingerButton::SingerButton() : juce::Button ("Singer")
{
    setTooltip (TRANS ("Choose who sings: a voicebank from the sound library, one sung with lately, a zip, or a folder"));
    setWantsKeyboardFocus (false);
}

void UtauEditor::SingerButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto area = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (juce::Colour (down ? 0xff34343c : highlighted ? 0xff303037 : 0xff2a2a31));
    g.fillRoundedRectangle (area, 6.0f);
    g.setColour (juce::Colour (highlighted ? 0xff5a5a66 : 0xff3a3a44));
    g.drawRoundedRectangle (area, 6.0f, 1.0f);

    auto inner = getLocalBounds().reduced (14, 0);
    auto caret = inner.removeFromRight (14).toFloat();
    juce::Path chevron;
    const auto c = caret.getCentre();
    chevron.startNewSubPath (c.x - 5.0f, c.y - 2.5f);
    chevron.lineTo (c.x, c.y + 2.5f);
    chevron.lineTo (c.x + 5.0f, c.y - 2.5f);
    g.setColour (juce::Colour (0xff9a9aa4));
    g.strokePath (chevron, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const bool none = name.isEmpty();
    g.setColour (none ? juce::Colour (0xff9a9aa4) : juce::Colour (0xfff0f0f4));
    g.setFont (uiFont (none ? fonts::title : 20.0f, none ? juce::Font::plain : juce::Font::bold));
    g.drawText (none ? juce::String ("Choose a singer") : name, inner.withTrimmedRight (8),
                juce::Justification::centredLeft, true);
}

void UtauEditor::showSingerMenu()
{
    juce::PopupMenu menu;
    const auto current = currentFolder();
    const auto offered = getSingers ? getSingers() : std::vector<RecentMediaList::Item>();

    // The library's singers first, under their own names, then the ones
    // sung with lately -- leaving out a copy of a library singer kept
    // elsewhere, and any name already listed: two lines saying the same
    // thing are no choice at all.
    std::vector<RecentMediaList::Item> singers;
    juce::StringArray namesShown;

    for (const auto& item : offered)
        if (item.fromLibrary)
        {
            singers.push_back (item);
            namesShown.add (voice::Voicebank::readName (item.file));
        }

    const auto libraryCount = singers.size();

    for (const auto& item : offered)
        if (! item.fromLibrary && ! namesShown.contains (item.title))
        {
            singers.push_back (item);
            namesShown.add (item.title);
        }

    int id = 1;

    for (size_t i = 0; i < singers.size(); ++i)
    {
        if (i == 0 && libraryCount > 0)
            menu.addSectionHeader (TRANS ("Sound Library"));

        if (i == libraryCount)
            menu.addSectionHeader (TRANS ("Recent"));

        menu.addItem (id++, singers[i].title, true, singers[i].file == current);
    }

    if (! singers.empty())
        menu.addSeparator();

    // The zip first, and recommended over a folder: a voicebank comes as a
    // zip, and unpacking one somewhere else can garble its Japanese names
    // past singing (#166).
    constexpr int chooseFolderId = 10000, libraryId = 10001, chooseZipId = 10002;
    menu.addItem (chooseZipId, TRANS ("Choose Zip (Recommended)..."));
    menu.addItem (chooseFolderId, TRANS ("Choose Folder..."));
    menu.addItem (libraryId, TRANS ("Get More Singers..."));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&singerButton),
                        [safe = juce::Component::SafePointer (this), choices = singers] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        if (result == chooseFolderId)
        {
            if (safe->onLoadVoicebank)
                safe->onLoadVoicebank();
        }
        else if (result == chooseZipId)
        {
            if (safe->onLoadVoicebankZip)
                safe->onLoadVoicebankZip();
        }
        else if (result == libraryId)
        {
            if (safe->onOpenSoundLibrary)
                safe->onOpenSoundLibrary();
        }
        else if (juce::isPositiveAndBelow (result - 1, (int) choices.size()) && safe->onRecentChosen)
        {
            safe->onRecentChosen (choices[(size_t) (result - 1)].file);
        }
    });
}

juce::File UtauEditor::currentFolder() const
{
    if (auto* singer = getPlugin())
        if (const auto bank = singer->getVoicebank())
            return bank->getFolder();

    return {};
}

void UtauEditor::refreshFromPlugin (plugins::UtauTarget& singer)
{
    const auto bank = singer.getVoicebank();
    const auto loadError = singer.getLoadError();

    if (const auto name = bank != nullptr ? bank->getName() : juce::String(); name != singerButton.name)
    {
        singerButton.name = name;
        singerButton.repaint();
    }

    // Only what needs something done about it, or is still under way.
    juce::String status;
    auto colour = juce::Colour (0xff9a9aa4);

    if (loadError.isNotEmpty())
    {
        status = loadError;
        colour = juce::Colour (0xffe0a060);
    }
    else if (bank == nullptr)
    {
        status = TRANS ("Pick a singer below, or drop a voicebank's zip here");
    }
    else if (const auto pending = singer.getNumPending(); pending > 0)
    {
        status = "Synthesising " + juce::String (pending) + (pending == 1 ? " note..." : " notes...");
    }
    else if (const auto failed = singer.getNumFailed(); failed > 0)
    {
        status = (failed == 1 ? TRANS ("<n> note could not be sung: <error>")
                              : TRANS ("<n> notes could not be sung: <error>"))
                     .replace ("<n>", juce::String (failed))
                     .replace ("<error>", singer.getLastRenderError());
        colour = juce::Colour (0xffe0a060);
    }
    else if (const auto silent = countSilentNotes (bank.get()); silent > 0)
    {
        status = (silent == 1 ? TRANS ("<n> note has no recording for its lyric and stays silent (struck through in the Piano Roll)")
                              : TRANS ("<n> notes have no recording for their lyrics and stay silent (struck through in the Piano Roll)"))
                     .replace ("<n>", juce::String (silent));
        colour = juce::Colour (0xffe0604f);
    }

    statusLabel.setText (status, juce::dontSendNotification);
    statusLabel.setColour (juce::Label::textColourId, colour);

    const bool empty = bank == nullptr;
    recent.setVisible (empty);
    voice.setVisible (! empty);
    expression.setVisible (! empty);
    pitchPreview.setVisible (! empty);
}

int UtauEditor::countSilentNotes (const voice::Voicebank* bank) const
{
    if (bank == nullptr || ! pattern)
        return 0;

    const auto ordered = model::singing::inSingingOrder (pattern->getNotes());
    const auto links = model::singing::linksOf (ordered);
    int silent = 0;

    // An English bank sings words, not recordings named by the lyric: a
    // note is silent when voice::arpasing gives it nothing to sing -- a
    // word the dictionary lacks, or a "+" with no word before it. A Korean
    // one's Hangul goes the same way (voice::korean).
    if (bank->singsPhones())
    {
        std::vector<voice::arpasing::SungNote> sung;

        for (const auto& note : ordered)
            sung.push_back ({ note.getLyric(), note.getStart(), note.getLength(), false, note.getPitch() });

        for (const auto& phones : model::singing::phonesFor (*bank, sung, links))
            if (phones.phones.empty())
                ++silent;

        return silent;
    }

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto lyric = ordered[i].getLyric();

        if (bank->resolve (lyric.isNotEmpty() ? lyric : model::Note::getDefaultLyric(),
                           model::singing::previousLyricOf (ordered, links, i), ordered[i].getPitch()) == nullptr)
            ++silent;
    }

    return silent;
}

void UtauEditor::setDragOver (bool over)
{
    if (dragOver != over)
    {
        dragOver = over;
        repaint();
    }
}

void UtauEditor::addKnob (KnobSection& section, const juce::Identifier& id, const juce::String& name,
              double low, double high, double step, double defaultValue,
              const juce::String& suffix, const juce::String& tip)
{
    auto knob = std::make_unique<ValueKnob> (name, KnobSize::large, low, high, step,
                                             defaultValue, low < 0.0 && high > 0.0);
    knob->setDialTooltip (tip);
    knob->setValueSuffix (suffix);
    knob->onCommit = [this, id] (double value)
    {
        if (onVoiceStyleChanged)
            onVoiceStyleChanged (id, value);
    };

    // What can follow the drag does: the level is heard, the line drawn.
    knob->onLiveChange = [this, id] (double value)
    {
        if (id == model::ids::voiceGain)
        {
            if (auto* singer = getPlugin())
                singer->setOutputGainDb (value);
        }
        else
        {
            pitchPreview.repaint();
        }
    };

    knobs.push_back ({ id, knob.get() });
    section.addKnob (std::move (knob));
}

double UtauEditor::knobValue (const juce::Identifier& id, double fallback) const
{
    for (const auto& entry : knobs)
        if (entry.id == id)
            return entry.knob->getValue();

    return fallback;
}

void UtauEditor::PitchPreview::paint (juce::Graphics& g)
{
    const model::Generator::VoiceStyle defaults;
    auto value = [this] (const juce::Identifier& id, double fallback) { return valueOf ? valueOf (id, fallback) : fallback; };

    g.setColour (juce::Colour (0xff2a2a31));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 3.0f);

    auto area = getLocalBounds().reduced (8, 0);
    g.setColour (juce::Colour (0xffe0a24f));
    g.setFont (juce::Font (uiFont (EditorRow::rowFontHeight, juce::Font::bold)));
    g.drawText ("Pitch", area.removeFromTop (24), juce::Justification::centredLeft);
    area.removeFromBottom (8);

    struct DemoNote { double startMs, lengthMs; int midi; };
    static constexpr DemoNote notes[] = { { 0.0, 500.0, 60 }, { 500.0, 1300.0, 64 }, { 1800.0, 600.0, 62 } };
    constexpr double totalMs = 2400.0, lowMidi = 58.5, highMidi = 65.5;

    const auto plot = area.toFloat();
    auto xFor = [&] (double ms) { return plot.getX() + (float) (ms / totalMs) * plot.getWidth(); };
    auto yFor = [&] (double midi) { return plot.getBottom() - (float) ((midi - lowMidi) / (highMidi - lowMidi)) * plot.getHeight(); };
    const auto rowHeight = plot.getHeight() / (float) (highMidi - lowMidi);

    // A line a semitone, faint: what Snap pulls onto.
    g.setColour (juce::Colours::white.withAlpha (0.05f));

    for (int midi = (int) std::ceil (lowMidi); midi <= (int) highMidi; ++midi)
        g.drawHorizontalLine ((int) yFor (midi), plot.getX(), plot.getRight());

    g.setColour (juce::Colour (0xff45454f));

    for (const auto& note : notes)
        g.fillRoundedRectangle (xFor (note.startMs), yFor (note.midi) - rowHeight * 0.5f,
                                xFor (note.startMs + note.lengthMs) - xFor (note.startMs) - 1.0f, rowHeight, 2.0f);

    // The line, note by note: each gives way where the next one's
    // glide begins, as model::singing::lineSegments has it.
    std::vector<voice::sung::Shape> shapes;
    const auto glideMs = juce::jlimit (0.0, 200.0, value (model::ids::voicePortamento, defaults.portamento));

    for (size_t i = 0; i < std::size (notes); ++i)
    {
        voice::sung::Shape shape;
        shape.midi = notes[i].midi;
        shape.glideMs = glideMs;
        shape.vibrato = value (model::ids::voiceVibrato, defaults.vibrato);
        shape.vibratoHz = value (model::ids::voiceVibratoRate, defaults.vibratoRate);
        shape.snap = value (model::ids::voiceSnap, defaults.snap);
        shape.overshoot = value (model::ids::voiceOvershoot, defaults.overshoot);
        shape.scoop = value (model::ids::voiceScoop, defaults.scoop);
        shape.lengthMs = notes[i].lengthMs;

        if (i > 0)
            shape.fromMidi = shape.beforeMidi = notes[i - 1].midi;

        if (i + 1 < std::size (notes))
            shape.afterMidi = notes[i + 1].midi;

        shapes.push_back (shape);
    }

    for (size_t i = 0; i + 1 < shapes.size(); ++i)
        shapes[i].handoverMs = notes[i + 1].startMs - notes[i].startMs - voice::sung::leadMsOf (shapes[i + 1]);

    juce::Path line;
    bool started = false;

    for (auto x = plot.getX(); x <= plot.getRight(); x += 1.0f)
    {
        const auto ms = (double) ((x - plot.getX()) / plot.getWidth()) * totalMs;
        size_t i = 0;

        while (i + 1 < std::size (notes) && ms >= notes[i + 1].startMs - voice::sung::leadMsOf (shapes[i + 1]))
            ++i;

        const auto& shape = shapes[i];
        const auto midi = voice::sung::snapped (voice::sung::pitchAt (shape, ms - notes[i].startMs), shape.snap);

        if (! started)
            line.startNewSubPath (x, yFor (midi));
        else
            line.lineTo (x, yFor (midi));

        started = true;
    }

    g.setColour (juce::Colour (0xffe0a24f));
    g.strokePath (line, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved));
}

juce::String UtauEditor::OwnTooltips::getTipFor (juce::Component& c)
{
    return owner.isParentOf (&c) ? juce::TooltipWindow::getTipFor (c) : juce::String();
}

} // namespace carve::app

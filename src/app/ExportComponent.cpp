#include "ExportComponent.h"

#include <algorithm>

#include "AudioDevices.h"
#include "AppFiles.h"
#include "AppSettings.h"
#include "PhotosAndSharing.h"
#include "PictureFile.h"
#include "PortraitSettings.h"
#include "ChosenFile.h"
#include "SandboxAccess.h"
#include "VideoShapeSwitch.h"
#include "WindowHost.h"
#include "Fonts.h"
#include "sync/CoreRender.h"
#include "sync/SongPlugins.h"
#include "sync/TempoMap.h"
#include "visual/VisualRenderer.h"

namespace carve::app
{

namespace
{
    const juce::Colour backgroundColour { 0xff232327 };
    const juce::Colour textColour { 0xffd8d8dc };
    const juce::Colour dimTextColour { 0xff9a9aa4 };
    const juce::Colour okColour { 0xff4fc27a };
    const juce::Colour errorColour { 0xffe0704f };
    const juce::Colour warningColour { 0xffe0b050 };

    // Offered when the format allows them. Anything above this is a niche
    // choice that only makes the menu longer.
    constexpr int candidateSampleRates[] = { 44100, 48000, 88200, 96000 };
    constexpr int candidateBitDepths[] = { 16, 24, 32 };

    juce::String formatDuration (double seconds)
    {
        const auto total = (int) std::floor (seconds);
        return juce::String::formatted ("%d:%02d", total / 60, total % 60);
    }

    void styleLabel (juce::Label& label, juce::Colour colour, float height)
    {
        label.setFont (uiFont (height));
        label.setColour (juce::Label::textColourId, colour);
    }

    // The song's name, made into something a file system will take. The
    // fallback is what keeps an unnamed song from suggesting a file called
    // ".wav".
    juce::String fileStemFor (const model::Song& song)
    {
        const auto name = juce::File::createLegalFileName (song.getName()).trim();
        return name.isNotEmpty() ? name : juce::String ("Song");
    }
} // namespace

//==============================================================================
ExportComponent::ExportComponent (model::Song songToRender, bool masteringModeNow)
    : song (std::move (songToRender)), masteringMode (masteringModeNow)
{
    styleLabel (headingLabel, textColour, fonts::title);
    headingLabel.setText (TRANS ("Export"), juce::dontSendNotification);

    for (auto* label : { &contentLabel, &formatLabel, &rangeLabel, &sampleRateLabel, &bitDepthLabel, &loudnessLabel })
        styleLabel (*label, dimTextColour, fonts::small);

    loudnessLabel.setText (TRANS ("Loudness"), juce::dontSendNotification);
    // Each target led by what it is for: the numbers mean nothing yet to
    // someone exporting their first song, the place it is going does.
    loudnessBox.addItem (TRANS ("As mixed"), 1);
    loudnessBox.addItem (TRANS ("Streaming (-14 LUFS, -1 dBTP)"), 2);
    loudnessBox.addItem (TRANS ("Apple Music, podcasts (-16 LUFS, -1 dBTP)"), 3);
    loudnessBox.addItem (TRANS ("Loud master (-9 LUFS, -0.3 dBTP)"), 4);
    loudnessBox.addItem (TRANS ("Broadcast, EBU R128 (-23 LUFS, -1 dBTP)"), 5);
    loudnessBox.setSelectedId (1, juce::dontSendNotification);
    loudnessBox.setTooltip (TRANS ("Bring the mixdown to this integrated loudness with one gain over the whole file -- "
                                   "no limiting. If that would put the true peak over the ceiling, it stops at the ceiling."));

    ditherButton.setToggleState (true, juce::dontSendNotification);
    ditherButton.setColour (juce::ToggleButton::textColourId, dimTextColour);
    ditherButton.setTooltip (TRANS ("Add a little noise as the floats are rounded to 16 bits, so quiet passages fade "
                                    "into hiss rather than into distortion"));

    contentLabel.setText (TRANS ("Content"), juce::dontSendNotification);
    formatLabel.setText (TRANS ("Format"), juce::dontSendNotification);
    rangeLabel.setText (TRANS ("Range"), juce::dontSendNotification);
    sampleRateLabel.setText (TRANS ("Sample rate"), juce::dontSendNotification);
    bitDepthLabel.setText (TRANS ("Bit depth"), juce::dontSendNotification);

    contentBox.addItem (TRANS ("Mixdown"), (int) Content::mixdown);
    contentBox.addItem (TRANS ("Stems (one file per generator)"), (int) Content::stems);
    contentBox.setSelectedId ((int) Content::mixdown, juce::dontSendNotification);
    contentBox.onChange = [this]
    {
        // The button says what the chooser is about to ask for: a file for a
        // mixdown, a folder for a set of stems.
        exportButton.setButtonText (isStemExport() ? TRANS ("Export stems...") : TRANS ("Export..."));
        refreshOptions();
    };

    formatBox.addItem ("WAV", (int) Format::wav);

    if (formats->getOggFormat() != nullptr)
        formatBox.addItem ("Ogg Vorbis", (int) Format::ogg);

    if (const auto aac = getAudioCodecFormat (AudioCodec::aac))
        formatBox.addItem (aac->name, (int) Format::aac);

    if (const auto mp3 = getAudioCodecFormat (AudioCodec::mp3))
        formatBox.addItem (mp3->name, (int) Format::mp3);

    // Where there is an encoder; offered only while the song has something
    // to watch (see refreshOptions). Where there could be one -- Linux, with
    // ffmpeg installed -- the item is there, greyed, saying what to do.
    if (const auto video = getVideoFormat())
    {
        formatBox.addItem (video->name, (int) Format::mp4);
        formatBox.addItem (TRANS ("Short video (MP4)"), (int) Format::shortVideo);
    }
    else if (const auto reason = getVideoUnavailableReason(); reason.isNotEmpty())
        formatBox.addItem (TRANS ("Video") + " (" + reason + ")", (int) Format::mp4);

    formatBox.setSelectedId ((int) Format::wav, juce::dontSendNotification);
    formatBox.onChange = [this] { refreshOptions(); };
    qualityBox.onChange = [this] { updateRangeSummary(); };

    rangeBox.addItem (TRANS ("Whole song"), (int) Range::wholeSong);
    rangeBox.addItem (TRANS ("Loop range"), (int) Range::loopRange);
    rangeBox.addItem (TRANS ("Game loop (intro + loop)"), (int) Range::gameLoop);
    rangeBox.setSelectedId ((int) Range::wholeSong, juce::dontSendNotification);
    shortSourceBox.onChange = [this]
    {
        const auto index = shortSourceBox.getSelectedId() - 2;   // 1 is all of them
        shortSourceId = juce::isPositiveAndBelow (index, shortParts.size()) ? shortParts[(size_t) index].generatorId : juce::String();
        refreshShortVideo();
    };
    shortPictureButton.onClick = [this] { showShortPictureMenu(); };
    shareButton.onClick = [this] { shareFile (shareButton, lastVideo); };
    styleLabel (shortPictureLabel, dimTextColour, fonts::small);
    shortPictureLabel.setText (TRANS ("Picture"), juce::dontSendNotification);
    styleLabel (portraitLabel, dimTextColour, fonts::small);
    portraitLabel.setText (TRANS ("Character"), juce::dontSendNotification);
    portraitButton.onClick = [this] { showPortraitMenu(); };
    shortPortrait.onChange = [this] { portraitChanged(); };
    shortPortrait.onProblem = [this] (const juce::String& words) { setStatus (words, errorColour); };
    creditButton.onClick = [this]
    {
        // The system's own clipboard on every platform: it goes into another
        // app's text (compare AppClipboard.h).
        juce::SystemClipboard::copyTextToClipboard (lastCredit);
        setStatus (TRANS ("Copied: <text>").replace ("<text>", lastCredit), okColour);
    };

    rangeBox.onChange = [this]
    {
        // A whole-song mixdown wants the reverb to ring out; a loop export is
        // meant to loop, and a tail would stop it butting up against itself.
        // A game loop never has one: it ends where the loop does.
        tailButton.setToggleState (rangeBox.getSelectedId() == (int) Range::wholeSong,
                                   juce::dontSendNotification);
        refreshOptions();
    };

    auto* format = formats->getWavFormat();
    const auto possibleRates = format != nullptr ? format->getPossibleSampleRates()
                                                 : juce::Array<int>();
    const auto possibleDepths = format != nullptr ? format->getPossibleBitDepths()
                                                  : juce::Array<int>();

    for (auto rate : candidateSampleRates)
        if (possibleRates.isEmpty() || possibleRates.contains (rate))
            sampleRateBox.addItem (juce::String (rate) + " Hz", rate);

    for (auto depth : candidateBitDepths)
        if (possibleDepths.isEmpty() || possibleDepths.contains (depth))
            bitDepthBox.addItem (juce::String (depth) + " bit", depth);

    // Default to what the app is playing at, so an export matches what was
    // heard unless the user asks for something else.
    const auto deviceRate = (int) AudioDevices::currentSampleRate();
    sampleRateBox.setSelectedId (sampleRateBox.indexOfItemId (deviceRate) >= 0 ? deviceRate : 44100,
                                 juce::dontSendNotification);
    bitDepthBox.setSelectedId (24, juce::dontSendNotification);

    frameBox.addItem (TRANS ("Landscape 16:9 (1280x720)"), 1 + (int) model::Song::VideoShape::landscape);
    frameBox.addItem (TRANS ("Portrait 9:16, short video (720x1280)"), 1 + (int) model::Song::VideoShape::portrait);
    frameBox.setTooltip (TRANS ("Which way up the video is. Portrait is the frame of YouTube Shorts, TikTok and Reels; "
                                "the Video window shows the same frame"));
    frameBox.onChange = [this]
    {
        chooseVideoShape (song, (model::Song::VideoShape) (frameBox.getSelectedId() - 1), undoManager);
        updateRangeSummary();
    };

    sampleRateBox.onChange = [this] { updateRangeSummary(); };
    bitDepthBox.onChange = [this] { updateRangeSummary(); refreshOptions(); };
    tailButton.setToggleState (true, juce::dontSendNotification);
    tailButton.setColour (juce::ToggleButton::textColourId, dimTextColour);
    tailButton.onClick = [this] { updateRangeSummary(); };

    masteringButton.setToggleState (true, juce::dontSendNotification);
    masteringButton.setColour (juce::ToggleButton::textColourId, dimTextColour);
    masteringButton.setTooltip (TRANS ("Render the mixdown through the master's mastering chain, "
                                       "whether or not mastering mode is on"));
    masteringButton.onClick = [this] { refreshOptions(); };

    styleLabel (masteringNoteLabel, warningColour, fonts::small);
    masteringNoteLabel.setJustificationType (juce::Justification::topLeft);

    styleLabel (summaryLabel, dimTextColour, fonts::small);
    summaryLabel.setJustificationType (juce::Justification::topLeft);
    styleLabel (statusLabel, dimTextColour, fonts::small);

    progressBar.setVisible (false);

    exportButton.onClick = [this] { chooseDestinationAndRender(); };
    closeButton.onClick = [this]
    {
        if (isRendering())
        {
            // Cancel, but stay open: the user gets told what happened.
            cancelRender();
            return;
        }

        if (onFinished != nullptr)
            onFinished();
    };

    for (auto* c : std::initializer_list<juce::Component*> {
             &headingLabel, &contentLabel, &formatLabel, &rangeLabel, &sampleRateLabel, &bitDepthLabel,
             &contentBox, &formatBox, &rangeBox, &sampleRateBox, &bitDepthBox, &tailButton,
             &masteringButton, &summaryLabel, &statusLabel, &progressBar, &exportButton, &closeButton,
             &loudnessLabel, &loudnessBox, &ditherButton })
        addAndMakeVisible (c);

    addChildComponent (masteringNoteLabel);

    styleLabel (videoNoteLabel, dimTextColour, fonts::small);
    videoNoteLabel.setJustificationType (juce::Justification::topLeft);
    addPicturesButton.onClick = [this]
    {
        if (onAddPictures)
            onAddPictures (addPicturesButton.getScreenBounds());
    };
    addChildComponent (videoNoteLabel);
    addChildComponent (addPicturesButton);

    addChildComponent (qualityBox);
    addChildComponent (frameBox);
    addChildComponent (shortSourceBox);
    addChildComponent (shortPictureLabel);
    addChildComponent (shortPictureButton);
    addChildComponent (portraitLabel);
    addChildComponent (portraitButton);
    addChildComponent (shareButton);
    addChildComponent (creditButton);
    song.state.addListener (this);

    setSize (preferredWidth, preferredHeight);
    refreshOptions();
}

ExportComponent::~ExportComponent()
{
    song.state.removeListener (this);
    onRenderingChanged = nullptr;   // the owner may be going away too

    // Leaves any half-written file behind rather than deleting something the
    // user may have been watching appear; the cancel button is the tidy path.
    // An unfinished MP4 is the exception: half of one does not play at all.
    stopVideo (true);
    stopRender (false);
}

void ExportComponent::cancelRender()
{
    if (! isRendering())
        return;

    stopVideo (true);

    if (renderThread != nullptr)
        stopRender (true);

    setStatus (TRANS ("Cancelled"), dimTextColour);
}

void ExportComponent::setSong (model::Song newSong)
{
    song.state.removeListener (this);
    song = std::move (newSong);
    shortSourceId.reset();
    song.state.addListener (this);
    refreshOptions();
}

void ExportComponent::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree == song.state && property == model::ids::videoShape)
    {
        frameBox.setSelectedId (1 + (int) song.getVideoShape(), juce::dontSendNotification);
        updateRangeSummary();
    }
}

void ExportComponent::setOnAddPictures (std::function<void (juce::Rectangle<int>)> callback)
{
    onAddPictures = std::move (callback);
    refreshOptions();
}

void ExportComponent::picturesChanged (const juce::ValueTree& child)
{
    if (child.hasType (model::ids::VISUALCLIP))
        refreshOptions();
}

void ExportComponent::refreshOptions()
{
    const bool rendering = isRendering();

    // A phone that locks itself stops the app, and the encoder with it.
    if (std::exchange (keepingScreenOn, rendering) != rendering)
        juce::Desktop::setScreenSaverEnabled (! rendering);

    const bool hasLoop = song.hasLoopRange();

    // Falling back rather than leaving a range selected that no longer exists.
    if (! hasLoop && (rangeBox.getSelectedId() == (int) Range::loopRange || isGameLoopExport()))
    {
        rangeBox.setSelectedId ((int) Range::wholeSong, juce::dontSendNotification);
        tailButton.setToggleState (true, juce::dontSendNotification);
    }

    rangeBox.setItemEnabled ((int) Range::loopRange, hasLoop);
    rangeBox.setItemEnabled ((int) Range::gameLoop, hasLoop);

    fillQualityBox();

    // A video needs a picture to show, is one file, and its AAC goes no
    // higher than 48 kHz.
    formatBox.setItemEnabled ((int) Format::mp4, songHasVideo() && canEncodeVideo());

    if (isMp4Export() && ! isShortVideo() && ! (songHasVideo() && canEncodeVideo()))
        formatBox.setSelectedId ((int) Format::wav, juce::dontSendNotification);

    const bool isShort = isShortVideo();
    const bool needsPicture = canEncodeVideo() && ! songHasVideo() && onAddPictures != nullptr && ! isShort;
    auto& portraits = shortPortrait.getPortraits();

    if (isMp4Export() && ! isShort)
        portraits.wantAllOf (song);

    // The other thing to say of a video, in the same place.
    juce::StringArray missingPortraits;

    if (isMp4Export() && ! isShort)
        for (const auto& clip : portraits.findMissing (song))
            missingPortraits.add (model::VisualLook (clip.state).getPortrait().name);

    videoNoteLabel.setText (missingPortraits.isEmpty() ? TRANS ("A video (MP4) needs a picture in the song: draw a Flipbook or load a GIF, and it goes on a Video track.")
                                                       : TRANS ("Not in the video, since its file could not be found: <name>")
                                                             .replace ("<name>", missingPortraits.joinIntoString (", ")),
                            juce::dontSendNotification);
    videoNoteLabel.setVisible (needsPicture || ! missingPortraits.isEmpty());
    addPicturesButton.setVisible (needsPicture);
    addPicturesButton.setEnabled (! rendering);

    // What a short video has no choice of makes room for what it has.
    for (juce::Component* c : std::initializer_list<juce::Component*> { &contentLabel, &contentBox, &sampleRateLabel, &sampleRateBox, &ditherButton })
        c->setVisible (! isShort);

    for (juce::Component* c : std::initializer_list<juce::Component*> { &shortSourceBox, &shortPictureLabel, &shortPictureButton, &portraitLabel, &portraitButton })
    {
        c->setVisible (isShort);
        c->setEnabled (! rendering);
    }

    shareButton.setVisible (hasPhotosAndSharing && lastVideo.existsAsFile() && ! rendering);
    creditButton.setVisible (lastCredit.isNotEmpty() && lastVideo.existsAsFile() && ! rendering);

    if (isShort)
        shortPortrait.openLast();
    else
        showPortraitSettings (false);

    if (windowHost() == nullptr || getParentComponent() == nullptr)
        setSize (preferredWidth, getWantedHeight());

    const bool mp4 = isMp4Export();
    contentBox.setItemEnabled ((int) Content::stems, ! mp4);

    if (mp4 && isStemExport())
        contentBox.setSelectedId ((int) Content::mixdown, juce::dontSendNotification);

    // AAC and MP3 stop at 48 kHz too.
    const auto codec = getSelectedCodec();
    const auto codecFormat = codec ? getAudioCodecFormat (*codec) : std::nullopt;
    const auto maxRate = mp4 ? 48000 : codecFormat ? codecFormat->maxSampleRate : std::numeric_limits<int>::max();

    for (const auto rate : candidateSampleRates)
        sampleRateBox.setItemEnabled (rate, rate <= maxRate);

    if (sampleRateBox.getSelectedId() > maxRate)
        sampleRateBox.setSelectedId (maxRate, juce::dontSendNotification);

    exportButton.setButtonText (isStemExport() ? TRANS ("Export stems...") : TRANS ("Export..."));

    // Ogg, AAC and MP3 have no bit depth to choose, and a bitrate instead;
    // an MP4's sound is AAC at a bitrate of its own, so it has neither.
    const bool ogg = isOggExport() || codec.has_value();
    bitDepthBox.setVisible (! ogg && ! mp4);
    qualityBox.setVisible (ogg);
    frameBox.setVisible (mp4 && ! isShort);
    frameBox.setSelectedId (1 + (int) song.getVideoShape(), juce::dontSendNotification);
    bitDepthLabel.setText (ogg ? TRANS ("Quality") : (isShort ? TRANS ("Piano Roll") : mp4 ? TRANS ("Frame") : TRANS ("Bit depth")), juce::dontSendNotification);

    // A game loop ends exactly at the end of its loop: a tail would put the
    // loop's last note's release past the point the game jumps back from.
    if (isGameLoopExport())
        tailButton.setToggleState (false, juce::dontSendNotification);

    for (auto* c : std::initializer_list<juce::Component*> {
             &contentBox, &formatBox, &rangeBox, &sampleRateBox, &bitDepthBox, &qualityBox, &frameBox, &tailButton, &exportButton })
        c->setEnabled (! rendering);

    // A video written now would be without the character still being read.
    if (isShort ? shortPortrait.isLoading() : mp4 && portraits.isReading (song))
        exportButton.setEnabled (false);

    tailButton.setEnabled (! rendering && ! isGameLoopExport());

    // Stems leave the master's plugins out, the mastering chain with them, so
    // the box would be a promise the render does not keep.
    masteringButton.setEnabled (! rendering && ! isStemExport());

    // Normalising is for a finished track; dither for the one depth that needs it.
    loudnessBox.setEnabled (! rendering && ! isStemExport());
    ditherButton.setEnabled (! rendering && ! ogg && ! mp4 && bitDepthBox.getSelectedId() == 16);

    // The chain is heard only in mastering mode but rendered by default, so
    // with it off the file is not what was being listened to -- louder,
    // usually, and limited. Said before the export rather than found out
    // after, since the box that decides it reads like a detail.
    const bool chainInRender = masteringButton.getToggleState() && ! isStemExport()
                                   && ! song.getMasteringChain().getEffectChain().getEffects().empty();
    masteringNoteLabel.setText (TRANS ("Mastering mode is off, so this will sound different from what you are hearing: "
                                       "the export goes through the mastering chain."),
                                juce::dontSendNotification);
    masteringNoteLabel.setVisible (chainInRender && ! masteringMode && ! rendering);

    closeButton.setButtonText (rendering ? TRANS ("Cancel") : TRANS ("Close"));
    progressBar.setVisible (rendering);

    updateRangeSummary();

    if (isShort && ! rendering)
        refreshShortVideo();

    resized();
    repaint();
}

int ExportComponent::getWantedHeight() const
{
    // Three rows fewer, two more, and the preview.
    if (isShortVideo())
        return preferredHeight - 30 - 30 - 26 + 30 + 30 + shortPreviewHeight;

    return preferredHeight + (videoNoteLabel.isVisible() ? videoNoteHeight : 0);
}

void ExportComponent::chooseVideo()
{
    refreshOptions();

    if (! isRendering() && songHasVideo() && canEncodeVideo())
        formatBox.setSelectedId ((int) Format::mp4, juce::sendNotificationSync);
}

void ExportComponent::chooseShortVideo()
{
    formatBox.setSelectedId ((int) Format::shortVideo, juce::sendNotificationSync);
}

juce::File ExportComponent::getShortPictureFile()
{
    return AppSettings::getFolder().getChildFile ("Short Video Picture.jpg");
}

void ExportComponent::refreshShortVideo()
{
    if (! std::exchange (shortPictureLoaded, true))
        shortPicture = loadPictureUpright (getShortPictureFile(), visual::MediaCache::maxHeight * 2);

    shortParts = visual::getShortVideoParts (song);

    // One chosen that is gone since, or has no notes left: the default again.
    if (shortSourceId && shortSourceId->isNotEmpty()
         && std::none_of (shortParts.begin(), shortParts.end(), [this] (const auto& part) { return part.generatorId == *shortSourceId; }))
        shortSourceId.reset();

    const auto source = shortSourceId.value_or (visual::getDefaultShortVideoSource (shortParts));
    shortSourceBox.clear (juce::dontSendNotification);
    shortSourceBox.addItem (TRANS ("Every track"), 1);
    shortSourceBox.setSelectedId (1, juce::dontSendNotification);

    for (size_t i = 0; i < shortParts.size(); ++i)
    {
        const auto generator = song.findGenerator (shortParts[i].generatorId);
        shortSourceBox.addItem (generator && generator->getName().isNotEmpty() ? generator->getName() : TRANS ("Track") + " " + juce::String (i + 1),
                                (int) i + 2);

        if (shortParts[i].generatorId == source)
            shortSourceBox.setSelectedId ((int) i + 2, juce::dontSendNotification);
    }

    shortPictureButton.setButtonText (shortPicture.isValid() ? TRANS ("Change the Picture...") : TRANS ("Choose a Picture..."));

    const auto* character = shortPortrait.getChosen();
    portraitButton.setButtonText (shortPortrait.isLoading() ? TRANS ("Reading the character...")
                                      : character != nullptr ? character->name : TRANS ("Choose a Character..."));
    portraitButton.setEnabled (! shortPortrait.isLoading());

    const auto scene = buildShortScene();
    shortPreview = juce::Image (juce::Image::RGB, scene.size.width / 2, scene.size.height / 2, true);
    juce::Graphics g (shortPreview);
    visual::renderFrame (g, shortPreview.getBounds().toFloat(), scene,
                         visual::getShortVideoPreviewTime (scene, getTimeRange().getStart()), visual::getSharedMediaCache());

    if (portraitSettings != nullptr)
        portraitSettings->setFrame (shortPreview);

    repaint();
}

visual::VisualScene ExportComponent::buildShortScene() const
{
    visual::ShortVideo video;
    video.sourceId = shortSourceId.value_or (visual::getDefaultShortVideoSource (shortParts));
    video.picture = shortPicture;

    if (const auto* character = shortPortrait.getChosen())
    {
        video.portraitSize = character->size;
        video.portraitPosition = character->position;
        video.portrait = shortPortrait.getPictureForVideo (visual::getVideoSize (model::Song::VideoShape::portrait));
    }

    return visual::buildShortVideo (song, video);
}

void ExportComponent::portraitChanged()
{
    if (portraitSettings != nullptr && shortPortrait.getChosen() == nullptr)
        showPortraitSettings (false);

    refreshOptions();
}

void ExportComponent::showPortraitSettings (bool show)
{
    if (! show)
    {
        portraitSettings.reset();
        return;
    }

    if (portraitSettings != nullptr)
        return;

    portraitSettings = std::make_unique<PortraitSettings> (shortPortrait.getChosenId(), true);
    portraitSettings->onDone = [this]
    {
        // After the click is over: the button is in what goes.
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer (this)]
        {
            if (safe != nullptr)
                safe->showPortraitSettings (false);
        });
    };
    portraitSettings->setFrame (shortPreview);
    addAndMakeVisible (*portraitSettings);
    portraitSettings->setBounds (getLocalBounds());
}

void ExportComponent::showPortraitMenu()
{
    enum { settings = 1, fromFile, nobody, takeOff, firstKept = 100 };

    const auto* character = shortPortrait.getChosen();
    const auto& all = shortPortrait.getAll();
    juce::PopupMenu menu;

    if (character != nullptr)
    {
        menu.addItem (settings, TRANS ("Faces, Size and Credit..."));
        menu.addSeparator();
    }

    juce::StringArray ids;

    for (const auto& kept : all)
    {
        ids.add (kept.id);
        menu.addItem (firstKept + ids.size() - 1, kept.name, true, &kept == character);
    }

    menu.addSeparator();
    menu.addItem (fromFile, TRANS ("Choose a File (PSD or zip)..."));
    menu.addItem (nobody, TRANS ("No Character"), character != nullptr);

    if (character != nullptr)
        menu.addItem (takeOff, TRANS ("Remove <name> from This List").replace ("<name>", character->name));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (portraitButton),
                        [safe = juce::Component::SafePointer (this), ids, chosenId = character != nullptr ? character->id : juce::String()] (int chosen)
    {
        if (safe == nullptr || chosen == 0)
            return;

        if (chosen == settings)
            safe->showPortraitSettings (true);
        else if (chosen == fromFile)
            safe->choosePortraitFile();
        else if (chosen == nobody)
            safe->shortPortrait.choose ({});
        else if (chosen == takeOff)
            safe->shortPortrait.remove (chosenId);
        else
            safe->shortPortrait.choose (ids[chosen - firstKept]);
    });
}

void ExportComponent::choosePortraitFile()
{
    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Choose a Character"), juce::File(), "*.zip;*.psd;*.psb");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer (this)] (const juce::FileChooser& chooser)
    {
        const auto file = takeChosenFile (chooser.getURLResult());

        if (safe == nullptr || file == juce::File())
            return;

        // Its faces are shown at once: they were guessed, and its terms are
        // there to be read before it is used.
        const auto add = [safe, file] (const visual::PortraitSource& source)
        {
            if (safe != nullptr)
                safe->shortPortrait.add (file, source, [safe]
                {
                    if (safe != nullptr && safe->isShortVideo())
                        safe->showPortraitSettings (true);
                });
        };

        safe->shortPortrait.look (file, [safe, add] (std::vector<visual::PortraitSource> sources)
        {
            if (safe == nullptr)
                return;

            if (sources.size() == 1)
            {
                add (sources.front());
                return;
            }

            juce::PopupMenu menu;
            menu.addSectionHeader (TRANS ("Which character?"));

            for (size_t i = 0; i < sources.size(); ++i)
                menu.addItem ((int) i + 1, sources[i].name);

            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (safe->portraitButton),
                                [add, sources] (int chosen)
            {
                if (chosen > 0)
                    add (sources[(size_t) chosen - 1]);
            });
        });
    });
}

void ExportComponent::showShortPictureMenu()
{
    enum { fromPhotos = 1, fromFile, none };

    juce::PopupMenu menu;

    if (hasPhotosAndSharing)
        menu.addItem (fromPhotos, TRANS ("Choose from Photos..."));

    menu.addItem (fromFile, TRANS ("Choose a File..."));
    menu.addItem (none, TRANS ("No Picture"), shortPicture.isValid());

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (shortPictureButton),
                        [safe = juce::Component::SafePointer (this)] (int chosen)
    {
        if (safe == nullptr)
            return;

        if (chosen == fromPhotos)
            choosePhoto (*safe, [safe] (juce::File photo)
            {
                if (safe != nullptr && photo != juce::File())
                    safe->takeShortPicture (photo);

                photo.deleteFile();
            });
        else if (chosen == fromFile)
            safe->chooseShortPictureFile();
        else if (chosen == none)
            safe->putShortPicture ({});
    });
}

void ExportComponent::chooseShortPictureFile()
{
    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Choose a Picture"), juce::File(), getPictureWildcard());
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer (this)] (const juce::FileChooser& chooser)
    {
        const auto file = sandbox::claimChosen (chooser.getURLResult());

        if (safe != nullptr && file != juce::File())
            safe->takeShortPicture (file);
    });
}

void ExportComponent::takeShortPicture (const juce::File& file)
{
    // Twice the frame, for a wide picture cut to an upright one.
    if (auto picture = loadPictureUpright (file, visual::MediaCache::maxHeight * 2); picture.isValid())
        putShortPicture (std::move (picture));
    else
        setStatus (TRANS ("Could not read") + " " + appfiles::describe (file), errorColour);
}

void ExportComponent::putShortPicture (juce::Image picture)
{
    shortPicture = std::move (picture);
    shortPictureLoaded = true;

    // For the next time. That it could not be kept is no reason to stop.
    const auto kept = getShortPictureFile();
    kept.deleteFile();

    if (shortPicture.isValid())
    {
        kept.getParentDirectory().createDirectory();

        if (juce::FileOutputStream out (kept); out.openedOk())
        {
            juce::JPEGImageFormat jpeg;
            jpeg.setQuality (0.9f);
            jpeg.writeImageToStream (shortPicture, out);
        }
    }

    refreshShortVideo();
}

bool ExportComponent::isStemExport() const
{
    return contentBox.getSelectedId() == (int) Content::stems;
}

ExportComponent::StemPlan ExportComponent::planStems() const
{
    StemPlan plan;

    // Solo wins over mute, the way the mixer plays it: with anything soloed,
    // only the soloed generators are heard, so only those are worth a file.
    // A generator is soloed by its own switch or its group's; a reference
    // track never is, and is never heard in the mix.
    const auto generators = song.getSoundingGenerators();

    auto isSoloed = [this] (const model::Generator& generator)
    {
        if (! generator.heardInMix())
            return false;

        const auto group = song.findGroup (generator.getGroupId());
        return generator.isSoloed() || (group && group->isSoloed());
    };

    const bool anySolo = std::any_of (generators.begin(), generators.end(), isSoloed);

    auto addStem = [&plan] (const juce::String& trackId, const juce::String& trackName, bool isGroup, bool audible)
    {
        ++plan.numStems;

        if (! audible)
            return;

        // Numbered by position, so the folder lists in the order the mixer
        // shows -- and so two tracks sharing a name still get two files.
        const auto name = trackName.trim();
        const auto fallback = (isGroup ? "Group " : "Track ") + juce::String (plan.numStems);

        plan.stems.push_back ({ trackId,
                                juce::String (plan.numStems).paddedLeft ('0', 2) + " "
                                    + juce::File::createLegalFileName (name.isNotEmpty() ? name : fallback) });
    };

    // The generators first, then the group busses: the mixer's order.
    for (const auto& generator : generators)
    {
        // A track inside a group is not a stem of its own. Its audio leaves
        // through the bus, and the render cannot take one member out of a
        // group: a bus pulls everything that feeds it, whatever it was asked
        // for. The group is the stem instead, which is what a group is.
        if (song.findGroup (generator.getGroupId()))
            continue;

        const bool muted = generator.isMuted() || ! generator.heardInMix();
        addStem (generator.getId(), generator.getName(), false, ! muted && (! anySolo || isSoloed (generator)));
    }

    for (const auto& group : song.getGroups())
    {
        // A group is heard if it is not muted and something in it is being
        // heard -- which, with a solo somewhere, means a soloed member.
        const bool memberSoloed = std::any_of (generators.begin(), generators.end(), [&] (const model::Generator& g)
        {
            return g.getGroupId() == group.getId() && isSoloed (g);
        });

        addStem ("group:" + group.getId(), group.getName(), true, ! group.isMuted() && (! anySolo || memberSoloed));
    }

    return plan;
}

bool ExportComponent::isOggExport() const
{
    return formatBox.getSelectedId() == (int) Format::ogg;
}

bool ExportComponent::isMp4Export() const
{
    return formatBox.getSelectedId() == (int) Format::mp4 || isShortVideo();
}

bool ExportComponent::isShortVideo() const
{
    return formatBox.getSelectedId() == (int) Format::shortVideo;
}

std::optional<AudioCodec> ExportComponent::getSelectedCodec() const
{
    switch (formatBox.getSelectedId())
    {
        case (int) Format::aac: return AudioCodec::aac;
        case (int) Format::mp3: return AudioCodec::mp3;
        default:                return std::nullopt;
    }
}

void ExportComponent::fillQualityBox()
{
    // Kept as it is across formats that share it: Ogg's choice survives a
    // look at WAV and back.
    const auto format = getSelectedCodec() ? formatBox.getSelectedId() : (int) Format::ogg;

    if (format == qualityBoxFormat)
        return;

    qualityBoxFormat = format;
    qualityBox.clear (juce::dontSendNotification);

    if (const auto codec = getSelectedCodec())
    {
        if (const auto found = getAudioCodecFormat (*codec))
        {
            for (const auto kbps : found->bitrates)
                qualityBox.addItem (juce::String (kbps) + " kbps", kbps);

            qualityBox.setSelectedId (found->defaultBitrate, juce::dontSendNotification);
        }
    }
    else if (auto* ogg = formats->getOggFormat())
    {
        const auto qualities = ogg->getQualityOptions();

        for (int i = 0; i < qualities.size(); ++i)
            qualityBox.addItem (qualities[i], i + 1);   // ids are 1-based; the index is id - 1

        qualityBox.setSelectedId (sync::defaultOggQualityIndex + 1, juce::dontSendNotification);
    }
}

bool ExportComponent::songHasVideo() const
{
    // A video track with nothing on it is a black video.
    return ! song.getPlaylist().getVisualClips().empty();
}

bool ExportComponent::isGameLoopExport() const
{
    return rangeBox.getSelectedId() == (int) Range::gameLoop;
}

juce::AudioFormat* ExportComponent::getSelectedFormat() const
{
    // An MP4's sound is rendered to a WAV first.
    return isOggExport() ? formats->getOggFormat() : formats->getWavFormat();
}

juce::String ExportComponent::getSelectedExtension() const
{
    if (const auto video = getVideoFormat(); video && isMp4Export())
        return video->extension;

    if (const auto codec = getSelectedCodec())
        if (const auto found = getAudioCodecFormat (*codec))
            return found->extension;

    const auto* format = getSelectedFormat();
    const auto extension = format != nullptr && ! format->getFileExtensions().isEmpty()
                               ? format->getFileExtensions()[0]
                               : juce::String (isOggExport() ? ".ogg" : ".wav");

    return extension.startsWithChar ('.') ? extension : "." + extension;
}

std::optional<sync::GameLoop> ExportComponent::getSelectedGameLoop() const
{
    if (! isGameLoopExport())
        return std::nullopt;

    return sync::getGameLoop (song, (double) sampleRateBox.getSelectedId());
}

sync::RenderOutput ExportComponent::getRenderOutput() const
{
    sync::RenderOutput output;
    output.format = getSelectedFormat();
    output.bitDepth = isMp4Export() ? 24 : bitDepthBox.getSelectedId();
    output.qualityIndex = juce::jmax (0, qualityBox.getSelectedId() - 1);

    static const double targets[] { std::numeric_limits<double>::quiet_NaN(), -14.0, -16.0, -9.0, -23.0 };
    static const double ceilings[] { -1.0, -1.0, -1.0, -0.3, -1.0 };
    const auto choice = isStemExport() ? 0 : juce::jlimit (0, 4, loudnessBox.getSelectedId() - 1);
    output.loudnessTarget = targets[choice];
    output.truePeakCeilingDb = ceilings[choice];
    output.dither = ditherButton.getToggleState() && ! isOggExport() && ! isMp4Export() && ! getSelectedCodec()
                     && output.bitDepth == 16;

    if (const auto codec = getSelectedCodec())
    {
        output.encode = [chosen = *codec, kbps = qualityBox.getSelectedId()] (const juce::File& floatWav, const juce::File& destination, const std::function<bool()>& shouldStop)
        {
            return encodeAudio (chosen, floatWav, destination, kbps, shouldStop);
        };
    }

    if (const auto loop = getSelectedGameLoop())
    {
        output.exactLength = loop->getFileLength();

        // Written whatever the format; only Ogg's writer has anywhere to put
        // them, and the summary line says so.
        output.metadata = sync::gameLoopMetadata (*loop);
    }

    return output;
}

juce::Range<double> ExportComponent::getTimeRange() const
{
    if (const auto loop = getSelectedGameLoop())
        return loop->range;

    const auto tail = tailButton.getToggleState() ? 1.0 : 0.0;
    const sync::TempoMap tempo (song);

    if (rangeBox.getSelectedId() == (int) Range::loopRange && song.hasLoopRange())
        return { tempo.secondsAt (song.getLoopStart()), tempo.secondsAt (song.getLoopEnd()) + tail };

    // From the playlist, whatever is auditioned: an export is of the song.
    return { 0.0, tempo.secondsAt (song.getLengthBeats()) + tail };
}

void ExportComponent::updateRangeSummary()
{
    const auto range = getTimeRange();
    const auto seconds = range.getLength();

    if (seconds <= 0.0)
    {
        // In Pattern mode the patterns play, so "the song is empty" reads as
        // wrong to someone who has just heard them: an export is of the
        // Playlist, and that is what is missing.
        summaryLabel.setText (song.hasPatternNotes()
                                  ? TRANS ("The Playlist is empty. Place your patterns on it (Song mode) to export them.")
                                  : TRANS ("Nothing to render - the song is empty"),
                              juce::dontSendNotification);
        return;
    }

    auto text = formatDuration (range.getStart())
                    + " - " + formatDuration (range.getEnd())
                    + "  (" + juce::String (seconds, 1) + " s, "
                    + (isMp4Export() ? [this]
                       {
                           const auto size = visual::getVideoSize (isShortVideo() ? model::Song::VideoShape::portrait : song.getVideoShape());
                           return juce::String (size.width) + "x" + juce::String (size.height)
                                + ", " + juce::String (visual::videoFps) + " fps";
                       }()
                                     : isOggExport() || getSelectedCodec() ? qualityBox.getText()
                                                                           : juce::String (bitDepthBox.getSelectedId()) + " bit")
                    + " / " + juce::String (sampleRateBox.getSelectedId() / 1000.0, 1) + " kHz)";

    // Where the loop starts, in the units a game engine's import settings
    // ask for -- and, for a WAV, that the file itself will not say.
    if (const auto loop = getSelectedGameLoop())
        text += "\n" + TRANS ("Loop from <n> s").replace ("<n>", juce::String ((double) loop->loopStart / sampleRateBox.getSelectedId(), 3))
                    + "  (LOOPSTART " + juce::String (loop->loopStart)
                    + ", LOOPLENGTH " + juce::String (loop->loopLength) + ")"
                    + (isOggExport() ? juce::String()
                                    : "  -  " + (getSelectedCodec() ? TRANS ("not written into this file")
                                                                    : TRANS ("not written into a WAV")));

    if (isStemExport())
    {
        // How many files that is, and -- when the mixer is silencing some of
        // them -- out of how many, so a missing stem is answered here rather
        // than in the folder afterwards.
        const auto plan = planStems();
        const auto count = (int) plan.stems.size();

        text += "  -  ";

        if (count < plan.numStems)
            text += (count == 1 ? TRANS ("<n> of <total> stem") : TRANS ("<n> of <total> stems"))
                        .replace ("<n>", juce::String (count))
                        .replace ("<total>", juce::String (plan.numStems));
        else
            text += (count == 1 ? TRANS ("<n> stem") : TRANS ("<n> stems")).replace ("<n>", juce::String (count));
    }

    summaryLabel.setText (text, juce::dontSendNotification);
}

void ExportComponent::chooseDestinationAndRender()
{
    if (isRendering())
        return;

    // The iPad writes into the app's own folder, under the song's name, and
    // says where (see AppFiles.h).
    if (appfiles::writesIntoDocuments)
    {
        if (isStemExport())
            renderStemsTo (appfiles::freshChild (appfiles::exports(), fileStemFor (song) + " Stems", {}));
        else
            renderTo (appfiles::freshChild (appfiles::exports(), song.getName().isNotEmpty() ? song.getName() : "Untitled",
                                            getSelectedExtension()));

        return;
    }

    if (isStemExport())
    {
        const auto suggested = juce::File::getSpecialLocation (juce::File::userMusicDirectory)
                                   .getChildFile (fileStemFor (song) + " Stems");

        // A save panel rather than a folder picker, so the user names the
        // folder and we make it. Naming one that is already there is fine:
        // same-named stems are replaced, anything else in it is left alone.
        fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Export stems"), suggested);
        fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                      | juce::FileBrowserComponent::canSelectDirectories,
                                  [safe = juce::Component::SafePointer (this)]
                                  (const juce::FileChooser& chooser)
        {
            if (safe == nullptr)
                return;

            const auto folder = chooser.getResult();

            if (folder == juce::File())
                return;

            safe->renderStemsTo (folder);
        });

        return;
    }

    const auto extension = getSelectedExtension();

    const auto suggested = juce::File::getSpecialLocation (juce::File::userMusicDirectory)
                               .getChildFile (juce::File::createLegalFileName (song.getName()))
                               .withFileExtension (extension);

    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Export audio"), suggested, "*" + extension);
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe = juce::Component::SafePointer (this), extension]
                              (const juce::FileChooser& chooser)
    {
        if (safe == nullptr)
            return;

        const auto file = chooser.getResult();

        if (file == juce::File())
            return;

        safe->renderTo (file.withFileExtension (extension));
    });
}

void ExportComponent::renderTo (const juce::File& destination)
{
    Job job;
    job.destination = destination;
    job.label = destination.getFileName();

    // An MP4 renders its sound somewhere temporary first; the encode that
    // follows writes the real destination.
    videoDestination = juce::File();

    if (isMp4Export())
    {
        videoDestination = destination;
        videoAudio = juce::File::createTempFile (".wav");
        job.destination = videoAudio;
    }

    // Every track (Job::tracks left empty), muted ones as muted.
    stemFolder = juce::File();

    std::vector<Job> batch;
    batch.push_back (std::move (job));
    startJobs (std::move (batch));
}

void ExportComponent::renderStemsTo (const juce::File& folder)
{
    if (isRendering())
        return;

    const auto plan = planStems();

    if (plan.stems.empty())
    {
        setStatus (plan.numStems == 0 ? TRANS ("There are no tracks to export")
                                      : TRANS ("Everything is silenced - nothing to export"),
                   errorColour);
        return;
    }

    if (! folder.createDirectory())
    {
        setStatus (TRANS ("Could not create <folder>").replace ("<folder>", folder.getFullPathName()), errorColour);
        return;
    }

    // Appended rather than set through withFileExtension, which would cut a
    // generator called "Bass 2.0" back to "Bass 2".
    const auto suffix = getSelectedExtension();

    // The return busses go into every stem (sync::stemTrackIds). A track's
    // share of the reverb is part of that track. The master plugins stay out:
    // they belong to the mix, and would be applied a second time when the
    // stems are summed.
    //
    // The group busses are not added the same way, and must not be: a bus
    // pulls in everything that feeds it whether or not the render asked for
    // those tracks, so one group in the list would put every track of that
    // group into every stem. A group is a stem in its own right instead (see
    // planStems).
    std::vector<Job> batch;

    for (const auto& stem : plan.stems)
    {
        Job job;
        job.destination = folder.getChildFile (stem.name + suffix);
        job.label = stem.name;
        job.tracks = sync::stemTrackIds (song, stem.trackId);
        job.includeMasterPlugins = false;

        // A generator with nothing to play writes a silent file rather than
        // failing the batch: an empty stem is still what that track sounds
        // like, and one of them must not cost the user the other eleven.
        job.requireAudio = false;

        batch.push_back (std::move (job));
    }

    stemFolder = folder;
    startJobs (std::move (batch));
}

void ExportComponent::startJobs (std::vector<Job> newJobs)
{
    if (isRendering() || newJobs.empty())
        return;

    leftOut.clear();

    if (formats->getWavFormat() == nullptr)
    {
        setStatus (TRANS ("No audio format available to write with"), errorColour);
        return;
    }

    if (getTimeRange().getLength() <= 0.0)
    {
        setStatus (TRANS ("Nothing to render"), errorColour);
        return;
    }

    // The owner holds playback off for the batch (and puts the mastering
    // chain in as asked).
    setToldRendering (true);

    // A singer synthesises its notes on worker threads, and a render started
    // before they are done has holes where they go. Switching to the song can
    // have just asked for a phrase's worth, so this waits for them -- on the
    // message thread, which the workers do not need.
    if (! sync::waitForVoiceRenders (song, 300000))
        setStatus (TRANS ("Some sung notes were still being synthesised"), errorColour);

    jobs = std::move (newJobs);
    currentJob = 0;
    bytesWritten = 0;
    progressForBar = 0.0;

    if (! startCurrentJob())
        return;   // it has reported and torn down

    refreshOptions();
    startTimerHz (20);
}

bool ExportComponent::startCurrentJob()
{
    const auto& job = jobs[currentJob];

    job.destination.deleteFile();

    sync::CoreExportRequest request;
    request.destFile = job.destination;
    request.sampleRate = (double) sampleRateBox.getSelectedId();
    // The device's, so a render lands on the same block boundaries playback
    // does -- but not its zero: a device that never opened would otherwise
    // leave the render asking for blocks of nothing.
    request.blockSize = AudioDevices::currentBlockSize();
    request.time = getTimeRange();
    request.tracks = job.tracks;
    request.useMasterPlugins = job.includeMasterPlugins;
    request.checkNodesForAudio = job.requireAudio;
    request.mastering = masteringButton.getToggleState();

    // Into a temporary float WAV, then the destination from it (RenderFile.h).
    renderFile = sync::startRenderFile (request.destFile);

    juce::String why;
    renderJob = RenderJob::create (request, song, why);

    if (renderJob == nullptr)
    {
        sync::discardRenderFile (renderFile);
        setStatus (TRANS ("Could not build a render graph for <name>").replace ("<name>", job.label)
                       + (why.isNotEmpty() ? ": " + why : juce::String()), errorColour);
        stopRender (true);
        return false;
    }

    leftOut.addArray (renderJob->getSkipped());
    leftOut.removeDuplicates (false);

    renderThread = renderJob->makeThread (
        [render = renderFile, output = [this]
        {
            auto o = getRenderOutput();
            o.report = lastReport = std::make_shared<sync::RenderReport>();
            return o;
        }()] (std::function<bool()> shouldStop)
        {
            return sync::finishRenderFile (render, output, std::move (shouldStop));
        });
    renderThread->startThread (juce::Thread::Priority::normal);

    setStatus (jobs.size() > 1
                   ? TRANS ("Rendering <name>  (<n> of <total>)...").replace ("<name>", job.label)
                         .replace ("<n>", juce::String ((int) currentJob + 1))
                         .replace ("<total>", juce::String ((int) jobs.size()))
                   : TRANS ("Rendering <name>...").replace ("<name>", job.label),
               dimTextColour);
    return true;
}

void ExportComponent::stopRender (bool deletePartialFile)
{
    stopTimer();

    // Order matters: the thread is the only thing running the task.
    renderThread.reset();
    renderJob.reset();

    // Playback can have the song back.
    setToldRendering (false);

    // Only the file that was being written: the stems already finished are
    // whole, and are what they would have been had the batch run to the end.
    if (deletePartialFile && currentJob < jobs.size())
        jobs[currentJob].destination.deleteFile();

    // The render's own temporary file, whatever state it was left in. Gone
    // already once the destination is written; this is for a cancel or a
    // failure.
    sync::discardRenderFile (renderFile);

    // An MP4's sound, when the render stopped before the encode could use it.
    if (deletePartialFile && videoDestination != juce::File())
    {
        videoAudio.deleteFile();
        videoAudio = juce::File();
        videoDestination = juce::File();
    }

    progressForBar = 0.0;
    refreshOptions();
}

void ExportComponent::timerCallback()
{
    if (videoThread != nullptr)
    {
        progressForBar = (double) videoThread->progress.load();
        progressBar.repaint();

        if (videoThread->finished)
            videoFinished();

        return;
    }

    // One bar for the batch: the files already written, plus how far into
    // this one the render has got.
    const auto total = (double) juce::jmax ((size_t) 1, jobs.size());
    progressForBar = ((double) currentJob + (renderJob != nullptr ? (double) renderJob->getProgress() : 0.0)) / total;
    progressBar.repaint();

    if (renderThread != nullptr && renderThread->hasFinished())
        renderFinished();
}

void ExportComponent::renderFinished()
{
    // Read before stopRender destroys the task.
    auto error = renderJob != nullptr ? renderJob->getError() : juce::String();

    if (error.isEmpty() && renderThread != nullptr)
        error = renderThread->getAfterRenderError();
    const auto file = currentJob < jobs.size() ? jobs[currentJob].destination : juce::File();
    const auto label = currentJob < jobs.size() ? jobs[currentJob].label : juce::String();

    if (error.isNotEmpty())
    {
        stopRender (true);
        setStatus (TRANS ("Render failed: <error>").replace ("<error>", error), errorColour);
        return;
    }

    if (! file.existsAsFile())
    {
        stopRender (false);
        setStatus (TRANS ("Render produced no file for <name>").replace ("<name>", label), errorColour);
        return;
    }

    bytesWritten += file.getSize();

    if (++currentJob < jobs.size())
    {
        // Between files the thread and the task go and the render status
        // stays, so the next stem starts on the graph this one just used.
        renderThread.reset();
        renderJob.reset();

        if (! startCurrentJob())
            return;

        return;
    }

    const auto count = (int) jobs.size();
    const auto folder = stemFolder;
    const auto total = juce::File::descriptionOfSizeInBytes (bytesWritten);

    stopRender (false);

    if (videoDestination != juce::File())
    {
        startVideo();
        return;
    }

    // A track carve-core does not play yet is not in the file: said, not hidden.
    const auto missing = leftOut.isEmpty() ? juce::String()
                                           : "\n" + TRANS ("Left out: <tracks>").replace ("<tracks>", leftOut.joinIntoString ("; "));

    if (folder != juce::File())
        setStatus ((count == 1 ? TRANS ("Exported <n> stem to <folder>") : TRANS ("Exported <n> stems to <folder>"))
                       .replace ("<n>", juce::String (count))
                       .replace ("<folder>", appfiles::describe (folder)) + "  (" + total + ")" + missing,
                   okColour);
    else
    {
        // What the file came out at, so the export says whether it hit what
        // it was meant to.
        juce::String loudness;

        if (lastReport != nullptr && std::isfinite (lastReport->lufs))
        {
            loudness << "\n" << juce::String (lastReport->lufs, 1) << " LUFS, " << juce::String (lastReport->truePeakDb, 1) << " dBTP";

            if (std::abs (lastReport->gainDb) > 0.05)
                loudness << "  (" << (lastReport->gainDb > 0 ? "+" : "") << juce::String (lastReport->gainDb, 1) << " dB"
                         << (lastReport->heldByCeiling ? ", " + TRANS ("held at the peak ceiling") : juce::String()) << ")";
        }

        setStatus (TRANS ("Exported <file>").replace ("<file>", appfiles::describe (file)) + "  (" + total + ")" + loudness + missing,
                   okColour);
    }
}

void ExportComponent::startVideo()
{
    const auto range = getTimeRange();

    VideoEncodeJob job;
    job.audioFile = videoAudio;
    job.destination = videoDestination;
    job.scene = isShortVideo() ? buildShortScene() : visual::VisualScene::build (song, nullptr);
    job.size = job.scene.size;
    job.startSeconds = range.getStart();
    job.lengthSeconds = range.getLength();

    videoThread = std::make_unique<VideoThread> (std::move (job));
    videoThread->startThread (juce::Thread::Priority::normal);

    setStatus (TRANS ("Encoding <name>...").replace ("<name>", videoDestination.getFileName()), dimTextColour);
    refreshOptions();
    startTimerHz (20);
}

void ExportComponent::videoFinished()
{
    const auto error = videoThread->error;
    const auto file = videoDestination;

    lastVideo = error.isEmpty() ? file : juce::File();
    const auto* character = isShortVideo() ? shortPortrait.getChosen() : nullptr;
    lastCredit = character != nullptr ? character->credit.trim()
                 : isShortVideo() ? juce::String() : shortPortrait.getPortraits().getCredits (song).joinIntoString ("\n");
    stopVideo (error.isNotEmpty());

    if (error.isNotEmpty())
        setStatus (TRANS ("Render failed: <error>").replace ("<error>", error), errorColour);
    else
        setStatus (TRANS ("Exported <file>").replace ("<file>", appfiles::describe (file))
                       + "  (" + juce::File::descriptionOfSizeInBytes (file.getSize()) + ")",
                   okColour);
}

void ExportComponent::stopVideo (bool deletePartialFile)
{
    stopTimer();
    videoThread.reset();   // waits for the encode to see the stop

    videoAudio.deleteFile();

    if (deletePartialFile && videoDestination != juce::File())
        videoDestination.deleteFile();

    videoAudio = juce::File();
    videoDestination = juce::File();
    progressForBar = 0.0;
    refreshOptions();
}

void ExportComponent::setToldRendering (bool rendering)
{
    if (toldRendering == rendering)
        return;

    toldRendering = rendering;

    if (onRenderingChanged != nullptr)
        onRenderingChanged (rendering, masteringButton.getToggleState());
}

void ExportComponent::setLeftOut (const juce::StringArray& tracks)
{
    const auto notice = tracks.isEmpty() ? juce::String()
                                         : TRANS ("Will not be in the file: <tracks>").replace ("<tracks>", tracks.joinIntoString ("; "));
    if (statusLabel.getText() == std::exchange (leftOutNotice, notice))
        setStatus (notice, warningColour);
}

void ExportComponent::setStatus (const juce::String& text, juce::Colour colour)
{
    statusLabel.setColour (juce::Label::textColourId, colour);
    statusLabel.setText (text, juce::dontSendNotification);
}

void ExportComponent::paint (juce::Graphics& g)
{
    g.fillAll (backgroundColour);

    if (isShortVideo() && ! shortPreviewBounds.isEmpty())
    {
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (shortPreview, shortPreviewBounds.toFloat());
        g.setColour (juce::Colour (0xff4a4a52));
        g.drawRect (shortPreviewBounds.expanded (1));
    }
}

void ExportComponent::resized()
{
    if (portraitSettings != nullptr)
        portraitSettings->setBounds (getLocalBounds());

    auto area = getLocalBounds().reduced (14, 12);

    headingLabel.setBounds (area.removeFromTop (20));
    area.removeFromTop (8);

    // label column | control column
    const auto layoutRow = [&area] (juce::Label& label, juce::Component& control)
    {
        auto row = area.removeFromTop (24);
        label.setBounds (row.removeFromLeft (labelColumnWidth));
        control.setBounds (row);
        area.removeFromTop (6);
    };

    const bool isShort = isShortVideo();

    if (! isShort)
        layoutRow (contentLabel, contentBox);

    layoutRow (formatLabel, formatBox);

    if (videoNoteLabel.isVisible())
    {
        auto note = area.removeFromTop (videoNoteHeight).withTrimmedLeft (labelColumnWidth);
        videoNoteLabel.setBounds (note.removeFromTop (34));
        addPicturesButton.setBounds (note.removeFromTop (24));
    }

    layoutRow (rangeLabel, rangeBox);

    if (! isShort)
        layoutRow (sampleRateLabel, sampleRateBox);

    layoutRow (bitDepthLabel, bitDepthBox);
    shortSourceBox.setBounds (bitDepthBox.getBounds());
    shortPreviewBounds = {};

    if (isShort)
    {
        layoutRow (shortPictureLabel, shortPictureButton);
        layoutRow (portraitLabel, portraitButton);

        // What the window has over the rows; on the smallest phone that may
        // be too little to show anything in.
        const auto spare = juce::jmin (shortPreviewHeight, getHeight() - (getWantedHeight() - shortPreviewHeight)) - 8;

        if (spare >= 80)
        {
            shortPreviewBounds = area.removeFromTop (spare).withSizeKeepingCentre (spare * 9 / 16, spare);
            area.removeFromTop (8);
        }
    }

    qualityBox.setBounds (bitDepthBox.getBounds());
    frameBox.setBounds (bitDepthBox.getBounds());
    layoutRow (loudnessLabel, loudnessBox);

    if (! isShort)
    {
        ditherButton.setBounds (area.removeFromTop (22).withTrimmedLeft (labelColumnWidth));
        area.removeFromTop (4);
    }

    tailButton.setBounds (area.removeFromTop (22).withTrimmedLeft (labelColumnWidth));
    area.removeFromTop (4);
    masteringButton.setBounds (area.removeFromTop (22).withTrimmedLeft (labelColumnWidth));
    masteringNoteLabel.setBounds (area.removeFromTop (masteringNoteHeight));
    area.removeFromTop (4);
    summaryLabel.setBounds (area.removeFromTop (32));   // two lines for a game loop
    area.removeFromTop (4);

    auto buttons = area.removeFromBottom (26);
    exportButton.setBounds (buttons.removeFromRight (96));
    buttons.removeFromRight (8);
    closeButton.setBounds (buttons.removeFromRight (76));
    shareButton.setBounds (buttons.removeFromLeft (88));
    area.removeFromBottom (8);

    // Where the bar was, once it is done.
    creditButton.setBounds (area.withHeight (24).removeFromRight (juce::jmin (area.getWidth(), 150)));

    if (creditButton.isVisible())
        area.removeFromRight (creditButton.getWidth() + 8);

    progressBar.setBounds (area.removeFromTop (16));
    area.removeFromTop (6);
    statusLabel.setBounds (area);
}

} // namespace carve::app

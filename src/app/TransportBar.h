#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "AudioLoadView.h"
#include "CarveLogo.h"
#include "FileMenu.h"
#include "Fonts.h"
#include "IconButton.h"
#include "KnobPanel.h"
#include "LevelMeterView.h"
#include "TouchUi.h"
#include "Transport.h"
#include "model/SongModel.h"

namespace carve::app
{

//==============================================================================
// The Carve mark at the top left, which is also the app's menu: the file
// operations hang off it. They are the things done once a session -- open,
// save, export -- and three permanent buttons for them were three more boxes
// in a bar that is looked at all the time.
//
// Off the Mac the menu bar at the top of the screen is not there to hold
// File, so this is the only way to open, save or export, and a logo is not
// where anyone looks for that: the word "File" goes beside the mark there.
class LogoButton : public juce::Button
{
public:
    LogoButton()
        : juce::Button ("Carve"),
          logo (createCarveLogo (juce::Colour (0xffe6e6ea)))
    {
        setTooltip (TRANS ("Open, save, export"));
    }

    // Whether "File" is written beside the mark; see the class comment. A
    // setting rather than only the #if, so the Playground can show both.
    void setShowsWord (bool shouldShow)  { showsWord = shouldShow; repaint(); }
   #if JUCE_MAC
    static constexpr bool showsWordByDefault = false;
   #else
    static constexpr bool showsWordByDefault = true;   // JUCE_MAC is only defined on the Mac: "! JUCE_MAC" did not build elsewhere
   #endif
    bool showsWord = showsWordByDefault;

    static juce::Font wordFont()  { return juce::Font (uiFont (fonts::normal)); }

    // The mark alone, or the mark and the word.
    int getIdealWidth (int markWidth) const
    {
        return showsWord ? markWidth + juce::GlyphArrangement::getStringWidthInt (wordFont(), TRANS ("File")) + 6
                         : markWidth;
    }

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        if (highlighted || down)
        {
            g.setColour (juce::Colours::white.withAlpha (down ? 0.16f : 0.08f));
            g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 4.0f);
        }

        auto area = getLocalBounds().toFloat().reduced (4.0f);
        auto caret = area.removeFromRight (10.0f);

        if (showsWord)
        {
            const auto word = area.removeFromRight ((float) juce::GlyphArrangement::getStringWidthInt (wordFont(), TRANS ("File")) + 6.0f);
            g.setColour (juce::Colour (0xffd8d8dc));
            g.setFont (wordFont());
            g.drawText (TRANS ("File"), word, juce::Justification::centred, false);
        }

        if (logo != nullptr)
            logo->drawWithin (g, area.reduced (1.0f), juce::RectanglePlacement::centred, 1.0f);

        // The caret says there is a menu here, which a bare mark does not.
        juce::Path arrow;
        arrow.addTriangle (caret.getCentreX() - 3.5f, caret.getCentreY() - 1.5f,
                           caret.getCentreX() + 3.5f, caret.getCentreY() - 1.5f,
                           caret.getCentreX(),        caret.getCentreY() + 2.5f);
        g.setColour (juce::Colour (0xff9a9aa4));
        g.fillPath (arrow);
    }

private:
    std::unique_ptr<juce::Drawable> logo;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LogoButton)
};

//==============================================================================
// A number in a recessed display with a pair of step arrows beside it -- the
// BPM, the bar counter, the loop's start and length. Orion's blue LCDs, in
// this app's colours. Double-click the number to type one.
class NumberDisplay : public juce::Component,
                      private juce::Timer
{
public:
    explicit NumberDisplay (int digits = 3);

    // +1 / -1 from the arrows.
    std::function<void (int direction)> onStep;

    // A value typed into the display (already trimmed; may fail to parse).
    std::function<void (const juce::String&)> onEdited;

    void setText (const juce::String& text);
    bool isBeingEdited() const  { return value.isBeingEdited(); }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

    // The arrows' column, so callers can size the whole thing from a digit count.
    // Wider and taller for a finger, though the stepper below is the real
    // way in on a touch screen.
    static constexpr int arrowsWidth = forTouch (12, 20);
    static constexpr int preferredHeight = forTouch (20, 30);

    // On a touch screen a tap on the number opens a popover of steps big
    // enough to press -- -10, -1, +1, +10 -- and a button to type a value,
    // in place of arrows a finger covers whole.
    void showStepper();

private:
    // Held down, an arrow repeats: a pause to prove it was a hold rather than
    // a click, then steps, and faster the longer it is held. Getting from 120
    // to 174 is otherwise fifty-four clicks.
    void timerCallback() override;

    static constexpr int holdDelayMs = 400;
    static constexpr int firstRepeatMs = 120;
    static constexpr int fastestRepeatMs = 30;

    // How many repeats before the interval has wound all the way down.
    static constexpr int repeatsToFullSpeed = 12;

    int heldDirection = 0;
    int repeatCount = 0;

    // A vertical drag on the number itself.
    static constexpr int pixelsPerScrubStep = 4;
    bool scrubbing = false;
    int scrubStepsDone = 0;

    juce::Rectangle<int> upArrow, downArrow;
    juce::Label value;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NumberDisplay)
};

//==============================================================================
// Pattern / Song: a pair of segments, the chosen one lit. Pattern plays
// every generator's current pattern, looped; Song plays the playlist.
class PlayModeSwitch : public juce::Component,
                       public juce::SettableTooltipClient
{
public:
    PlayModeSwitch();

    std::function<void (bool patternMode)> onChanged;

    bool isPatternMode() const  { return patternMode; }

    // Two halves of one width, each its word with room either side: measured,
    // since "パターン" is wider than "Pattern" is.
    int getIdealWidth() const;
    void setPatternMode (bool shouldBePattern, juce::NotificationType);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

    // A switch drawn by hand is nothing at all to VoiceOver unless it says
    // what it is: a toggle, on when the playlist is what plays.
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    // Lit on the same side MainComponent starts on; see its patternMode.
    bool patternMode = true;
};

//==============================================================================
// The bar along the top of the window and the transport strip, which are one
// object because they share the transport's state, but two components:
//
//   the bar      the logo menu, the document's name with Save, undo / redo,
//                the Browser and Mixer buttons, and the master level
//   the strip    Pattern / Song, the transport buttons, the bar counter, the
//                tempo and the loop -- what plays, and where. The owner puts
//                it at the head of the playlist's toolbar, over the view that
//                Pattern / Song switches and the transport plays. On a touch
//                screen Pattern / Song is not in it but in that toolbar: the
//                strip stays up over an open window, where the view the
//                switch turns over is not (getPlayModeSwitch).
//
// Groups are drawn as recessed panels with a gap between them, which is
// what makes a row of this many controls readable at a glance.
class TransportBar : public juce::Component,
                     private juce::Timer
{
public:
    TransportBar (model::Song songModel, juce::UndoManager& um);

    std::function<void()> onSave, onOpenMixer, onToggleBrowser, onOpenVideo;

    // The logo menu (FileMenu.h): what it lists, asked for as it is built so
    // that it can never be stale, and the item chosen, for filemenu::choose.
    std::function<filemenu::Contents()> getFileMenuContents;
    std::function<void (int itemId)> onFileMenuItem;

    // The details pane's switch (see MainComponent::setPropertiesShown).
    std::function<void()> onToggleProperties;

    // The undo and redo buttons. Unset, they go to the undo manager straight.
    std::function<void()> onUndo, onRedo;
    void setPropertiesShown (bool shown);

    // The keyboard button: on a touch screen the on-screen keyboard
    // (OnScreenKeyboard.h); on the desktop the computer keyboard as a piano
    // (Cmd+K, TypingKeyboard.h), lit while its letters are notes.
    std::function<void()> onToggleKeyboard;
    void setKeyboardShown (bool shown);

    // Whether the song has anything to watch: the Video button is there only
    // while it has a visual sampler.
    void setVideoAvailable (bool available);

    // Record was pressed. The bar has already started the transport if it
    // needed starting -- recording into a transport that is not moving would
    // be recording into one moment -- so all that is left is to say whether
    // the recorder should be on. The recorder answers with setRecording,
    // because it also turns itself off (see MidiInputController).
    std::function<void (bool shouldRecord)> onRecordToggled;

    // The record button, pressed from anywhere (the button itself, Cmd+R).
    void toggleRecord();

    // Record pressed for an audio track: the recorder runs the song itself,
    // once the microphone is open.
    std::function<void()> onRecordAudio;

    // While something is recorded the song runs straight on: Song mode, past
    // the loop's end. The loop is as it was afterwards.
    void setStraightOn (bool);

    // What the recorder is actually doing, which is what the button shows.
    void setRecording (bool);

    // What pressing record would record now, with the selected track as it is.
    // Greyed out with nothing to record from, so "nothing happens" is visible
    // before it is pressed rather than after. A phone has the button only for
    // an audio track: it has no keyboard to play.
    enum class Records { nothing, midi, audio };
    void setRecords (Records);

    // Capture, beside record: makes a pattern of what was just played,
    // whether or not anything was recording (see model/Capture.h). Lit while
    // there is something to capture.
    std::function<void()> onCapture;
    void setCaptureAvailable (bool);

    // The Browser button is a lit toggle showing whether the panel is up;
    // MainComponent owns the panel and tells the bar, so a cmd-B and a click
    // both land the same way.
    void setBrowserShown (bool shown);

    // Pattern mode was switched on or off. The owner rebuilds the Edit around
    // every generator's current pattern (or the playlist again) -- see
    // sync::Audition.
    std::function<void (bool patternMode)> onPlayModeChanged;

    // The length in beats of the loop Pattern mode runs -- the longest of the
    // patterns it plays -- or 0 when there is none; asked for whenever
    // playback starts in that mode, and again from refreshPatternLoop.
    std::function<double()> getAuditionLengthBeats;

    // The auditioned patterns changed under a running transport: re-asks
    // getAuditionLengthBeats and hands the transport the new loop, since it
    // keeps its own copy of the range. Nothing happens outside Pattern mode
    // or while stopped -- togglePlay sets the range afresh on the next play.
    void refreshPatternLoop();

    // The mastering analyzer: a click on the master meter.
    std::function<void()> onOpenAnalyzer;

    // Mastering mode, lit at the top while it is on: what comes out then is
    // the mix through the mastering chain, louder and limited, and the only
    // other place that said so was the mixer's header. A click turns it off
    // (or on) the way Shift+Cmd+M does.
    std::function<void()> onToggleMastering;
    void setMasteringMode (bool on);

    // While a reference track is soloed, what comes out is the reference,
    // not the mix: the master meter turns the reference's colour so that is
    // never forgotten.
    void setListeningToReference (bool);

    bool isPatternMode() const  { return playMode.isPatternMode(); }

    // Whether the playlist and the piano roll scroll along with the playhead
    // while the song plays: the Follow button, on unless it was switched off,
    // and kept in the app's settings rather than the song -- it is how one
    // likes to watch, not part of the music.
    bool isFollowingPlayhead() const  { return followButton.getToggleState(); }

    // The switch thrown from elsewhere, telling onPlayModeChanged as a click
    // on it would.
    void setPatternMode (bool on)  { playMode.setPatternMode (on, juce::sendNotification); }

    static constexpr int preferredHeight = forTouch (44, touchTarget::minimum + 8);

    // On a phone (PhoneLayout.h): the bar keeps the menu, the document, undo
    // and Export, and the strip the bar counter, play and the loop, laid out
    // for a thumb. The rest is out of sight, not gone: Save and the settings
    // are in the menu, and the song keeps its tempo and mix.
    void setPhoneLayout (bool);
    std::function<void()> onExport;   // the Export button, a phone's alone

    // On a phone, while the Piano Roll is up: whose it is, in the document's
    // place, and the button back to the Playlist in the menu's. Empty for the
    // Playlist itself.
    void setPhoneRollTitle (const juce::String&);
    std::function<void()> onBack;

    // The transport strip, for the owner to place (see the class comment),
    // and the width it wants; its height is the playlist toolbar's.
    juce::Component& getTransportStrip()  { return strip; }
    int getTransportStripWidth() const;

    // Narrower than getTransportStripWidth, the strip folds onto two lines:
    // the buttons (after the play mode, on the desktop), then the bar, tempo
    // and loop readouts.
    // An iPad held upright is that narrow.
    int getTransportStripHeight (int width) const;

    // Pattern / Song, for the owner to put in the playlist's toolbar on a
    // touch screen, sized for it; on the desktop it is in the strip already.
    PlayModeSwitch& getPlayModeSwitch()  { return playMode; }

    void setSong (model::Song newSong);

    // For the Playground: the logo's "File" word, which is otherwise there
    // only off the Mac (see LogoButton).
    void setFileWordShown (bool shown)  { logoButton.setShowsWord (shown); resized(); }

    // The window title is the authoritative place for this, but the title bar
    // is easy to lose behind the floating editors, so the transport bar shows
    // it too. Owned by MainComponent, which tracks the document.
    void setDocumentState (const juce::String& name, bool hasUnsavedChanges);

    void togglePlay();

    // What its timer does, some thirty times a second: reads the transport
    // and the song back, and hands the transport the loop the song asks for.
    void update();

    // What plays the song: carve-core's playback, once the owner hands it
    // over (Transport::use). Everything here plays through it.
    Transport& getTransport()  { return transport; }

    // Where the master meter reads (empty: it falls silent).
    void setPeakSource (PeakSource source)  { peakSource = std::move (source); }

    // Where the CPU load is read (empty: it is not shown). It goes under the
    // master meter, or under the document's name where there is no meter, so
    // it takes no width from anything.
    void setAudioLoadSource (AudioLoadSource);

    // Asked before the transport starts, from Play, Space and Record alike:
    // false and it stays stopped. The owner checks there is somewhere for
    // the sound to go and says so if there is not.
    std::function<bool()> onAboutToPlay;

    void paint (juce::Graphics&) override;
    void resized() override;

    int getHeightForWidth (int)  { return preferredHeight; }

private:
    void timerCallback() override  { update(); }
    void showFileMenu();
    double getSongLengthBeats() const;

    // Beat zero to the end of the longest auditioned pattern: what Pattern
    // mode loops over.
    juce::Range<double> patternLoopRange() const;   // in beats

    // What the transport should be looping over in the current mode: the
    // patterns' length in Pattern mode; in Song mode the song's LOOP range,
    // or the whole song without one. The loop fields show this same range.
    juce::Range<double> wantedLoopRange() const;    // in beats

    // Hands the transport wantedLoopRange whenever its own copy differs. The
    // transport keeps the range in seconds, so it goes stale on anything that
    // moves the range or the beats under it -- a ruler drag, an undo, a
    // tempo change, a song growing longer -- and this is called every display
    // tick so that none of those needs a path of its own. With wrapPlayhead,
    // a playhead left past the new end is brought back to the start.
    void syncLoopRange (bool wrapPlayhead);

    // Bars are 1-based on the bar and in the loop fields, as on every ruler.
    int getCurrentBar() const;
    void seekToBar (int bar);
    void stepBar (int direction);

    // The loop fields edit the song's loop range in whole bars. Without an
    // explicit range the song loops as a whole, which is what the fields show
    // until one is typed or stepped in. In Pattern mode they show the
    // patterns' loop instead, and cannot be edited (it is not the song's).
    int getLoopStartBar() const;
    int getLoopLengthBars() const;
    void setLoopBars (int startBar, int lengthBars);

    void setMasterVolumeFromKnob();

    Transport transport;
    model::Song song;
    juce::UndoManager& undoManager;

    // The strip draws its own panels; the bar lays it out, as it owns the
    // controls in it.
    struct Strip : juce::Component
    {
        explicit Strip (TransportBar& b) : bar (b) {}
        void paint (juce::Graphics&) override;
        void resized() override  { bar.layOutStrip(); }

        TransportBar& bar;
        std::vector<juce::Rectangle<int>> panels;
        std::vector<std::pair<juce::Rectangle<int>, juce::String>> captions;
    };

    void layOutStrip();
    void layOutForPhone();
    void layOutStripForPhone();
    void showWhatFits();

    bool phone = false;
    juce::String phoneRollTitle;
    juce::String documentName;
    void showDocumentName();
    bool videoAvailable = false, mastering = false;

    Strip strip { *this };
    bool unsaved = false;
    juce::Rectangle<int> documentPanel;

    // What the recorder says it is doing, not what this bar asked for.
    bool recording = false;

    LogoButton logoButton;
    NumberDisplay bpmDisplay { 5 };
    PlayModeSwitch playMode;
    IconButton rewindButton { "", Icon::rewind },
               playButton   { "", Icon::play },
               stopButton   { "", Icon::stop },
               recordButton { "", Icon::record },
               captureButton { "", Icon::capture },
               forwardButton { "", Icon::fastForward },
               followButton { "", Icon::followPlayhead };
    NumberDisplay barDisplay { 3 };
    Records records = Records::nothing;
    bool straightOn = false;
    juce::ToggleButton loopCheck { TRANS ("LOOP") };
    NumberDisplay loopStartDisplay { 3 }, loopLengthDisplay { 3 };

    // The LOOP box's own setting, kept apart from what it shows: Pattern mode
    // shows it ticked (it always loops) without forgetting Song mode's choice.
    // Off to begin with: Song mode plays the song through, as everywhere
    // else, and a song that loops back to bar 1 at its end with no range
    // drawn looked like a bug. Drawing a LOOP range (or loading a song with
    // one) turns it on, and clearing the range turns it off: see
    // followLoopRange. Not saved; a session starts from the song.
    bool songLoopChecked = false;
    bool hadLoopRange = false;
    void followLoopRange();
    IconButton undoButton { "", Icon::undo }, redoButton { "", Icon::redo };
    IconButton mixerButton { TRANS ("Mixer"), Icon::mixer };
    IconButton videoButton { TRANS ("Video"), Icon::video };

    IconButton backButton { "Playlist", Icon::back };
    IconButton exportButton { "", Icon::exportFile };
    IconButton saveButton { TRANS ("Save"), Icon::save };
    IconButton browserButton { TRANS ("Browser"), Icon::folder };
    IconButton propertiesButton { TRANS ("Details"), Icon::sidePanel };
    IconButton keyboardButton { "", Icon::keyboard };
    shortcuts::WithKeyInTooltip<juce::TextButton> masteringButton { TRANS ("MASTERING") };
    RotaryDial masterKnob;   // the same dial as every synth's, not the look and feel's
    // A click on the meter opens the analyzer. Declared before the meter, so
    // it outlives it.
    struct MeterClick : juce::MouseListener
    {
        std::function<void()> onClick;
        void mouseUp (const juce::MouseEvent& e) override  { if (e.mouseWasClicked() && onClick) onClick(); }
    };

    MeterClick meterClick;
    LevelMeterView masterMeter { LevelMeterView::Orientation::horizontal };
    PeakSource peakSource;
    AudioLoadSource audioLoadSource;
    AudioLoadView audioLoad;
    // The name's place, and the load's under it if that is where it goes.
    void layOutDocumentLabel (juce::Rectangle<int>, bool withLoad);
    juce::Label documentLabel;


};

} // namespace carve::app

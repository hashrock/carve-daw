// Components that show the engine's state: the piano roll window's content,
// the transport bar, the level meter, the parameter knob and the drum pads.
// The stories hand each the state to draw -- a position and a loop, a level,
// a parameter with a value and a range, a note monitor's hits -- with no
// engine behind it.

#include "app/DrumPadGrid.h"
#include "app/FaderLookAndFeel.h"
#include "app/GeneratorSplit.h"
#include "app/KnobFlow.h"
#include "app/KnobPanel.h"
#include "app/LevelMeterView.h"
#include "app/ParameterRows.h"
#include "app/PianoRollWindow.h"
#include "app/TransportBar.h"
#include "playground/StandInParameter.h"
#include "playground/Story.h"
#include "playground/StoryData.h"

using namespace carve;
using namespace carve::app;

namespace
{
    // A peak source the way carve-core's playback answers a meter: the same
    // peaks (given in dB, as gains) for whatever it is asked about.
    PeakSource peaksOf (float leftDb, float rightDb)
    {
        return [leftDb, rightDb] (const juce::String&, const void*) -> std::optional<std::pair<float, float>>
        {
            return std::pair { juce::Decibels::decibelsToGain (leftDb, -100.0f),
                               juce::Decibels::decibelsToGain (rightDb, -100.0f) };
        };
    }
}
using carve::playground::Gallery;

//==============================================================================
namespace
{
    struct RollWindowOptions
    {
        enum class Kind { synth, drums, singer, breakSlicer, bass } kind = Kind::synth;
        bool notes = true;
        int width = 1000, height = 640;

        // The clipboard's states, for a synth's pattern. Copied notes are
        // handed to the roll rather than put on the system clipboard, which
        // is the user's.
        enum class Clipboard { none, selected, pasted } clipboard = Clipboard::none;
    };

    // The piano roll window's content as GeneratorWindow sets it up for each
    // kind of generator, without the window round it.
    class RollWindowHarness : public juce::Component
    {
    public:
        explicit RollWindowHarness (RollWindowOptions o) : options (o)
        {
            using Kind = RollWindowOptions::Kind;
            const auto type = o.kind == Kind::drums ? model::Generator::drumKitType
                            : o.kind == Kind::singer ? model::Generator::utauType
                            : o.kind == Kind::breakSlicer ? model::Generator::breakType
                            : o.kind == Kind::bass ? model::Generator::electricBassType
                                                   : model::Generator::synthType;
            auto generator = song.addGenerator ("Generator", type, nullptr);
            pattern.emplace (generator.addPattern ("Verse", 16.0, nullptr));

            if (o.notes)
                addNotes();

            content.setSong (song);

            if (o.kind == Kind::drums)
                content.setDrumMap ({ { 36, { "Kick" } }, { 38, { "Snare" } }, { 42, { "Closed Hat" } },
                                      { 46, { "Open Hat", false } }, { 49, { "Crash" } } });

            content.setShowsLyrics (o.kind == Kind::singer);
            content.setShowsPlayModes (o.kind == Kind::breakSlicer);
            content.setShowsTechniques (o.kind == Kind::bass);
            content.setLaneKinds (lanes::kindsFor (generator));

            if (o.kind == Kind::singer)
            {
                bank = carve::playground::makeBank (false);
                content.setPhonemeBank ([b = bank] { return b; });
                content.setSingingVoice ([] { return std::optional<PianoRollComponent::SingingVoice> (
                                                      model::singing::LineVoice { 0.3, 5.5, 40.0 }); });
            }

            content.setPattern (pattern);
            addAndMakeVisible (content);
            setSize (o.width, o.height);
            showClipboardState();
        }

        void resized() override
        {
            content.setBounds (getLocalBounds());
            content.scrollToContent();
        }

        // After the first layout, so the roll is where it will be drawn.
        void showClipboardState()
        {
            using Clipboard = RollWindowOptions::Clipboard;

            if (options.clipboard == Clipboard::none)
                return;

            auto* roll = findRoll (content);

            if (roll == nullptr || ! pattern)
                return;

            // The first bar's notes: what a copy would have taken.
            std::vector<juce::ValueTree> phrase;

            for (const auto& note : pattern->getNotes())
                if (note.getStart() < 2.0)
                    phrase.push_back (note.state);

            roll->selectNotes (phrase);

            if (options.clipboard == Clipboard::selected)
                return;

            // The playhead a little past beat 6, as a tap on the ruler would
            // leave it: the paste starts on the grid line before it.
            content.setPlayheadBeat (6.1);
            roll->pasteAtPlayheadFrom (noteclipboard::encode (phrase));
        }

        static PianoRollComponent* findRoll (juce::Component& parent)
        {
            for (auto* child : parent.getChildren())
            {
                if (auto* roll = dynamic_cast<PianoRollComponent*> (child))
                    return roll;

                if (auto* inner = findRoll (*child))
                    return inner;
            }

            return nullptr;
        }

        PianoRollContent& getContent()  { return content; }

    private:
        void addNotes()
        {
            using Kind = RollWindowOptions::Kind;

            switch (options.kind)
            {
                case Kind::drums:
                    for (int step = 0; step < 32; ++step)
                    {
                        if (step % 4 == 0) pattern->addNote (step * 0.5, 0.5, 36, 110, nullptr);
                        if (step % 8 == 4) pattern->addNote (step * 0.5, 0.5, 38, 100, nullptr);
                        pattern->addNote (step * 0.5, 0.25, 42, step % 2 == 0 ? 90 : 60, nullptr);
                    }
                    break;

                case Kind::singer:
                    for (auto& n : carve::playground::sakura)
                        pattern->addNote (n.start, n.length, n.pitch, 100, nullptr).setLyric (juce::String::fromUTF8 (n.lyric), nullptr);
                    break;

                case Kind::breakSlicer:
                {
                    using Mode = model::Note::PlayMode;
                    const Mode modes[] = { Mode::forward, Mode::forward, Mode::reverse, Mode::forward,
                                           Mode::tapeStop, Mode::fadeIn, Mode::fadeOut, Mode::buzz };

                    for (int i = 0; i < 16; ++i)
                        pattern->addNote (i, 1.0, 36 + (i * 5) % 16, 100, nullptr).setPlayMode (modes[i % 8], nullptr);
                    break;
                }

                case Kind::bass:
                {
                    using T = model::Note::Technique;
                    const T techniques[] = { T::automatic, T::pluck, T::hammer, T::slide };

                    for (int i = 0; i < 16; ++i)
                        pattern->addNote (i, 0.75, 33 + (i * 7) % 12, 100, nullptr).setTechnique (techniques[i % 4], nullptr);
                    break;
                }

                case Kind::synth:
                    for (int i = 0; i < 32; ++i)
                        pattern->addNote (i * 0.5, 0.5, 60 + (i * 7) % 15, 40 + (i * 23) % 87, nullptr);
                    break;
            }
        }

        RollWindowOptions options;
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        std::optional<model::Pattern> pattern;
        std::shared_ptr<const voice::Voicebank> bank;
        PianoRollContent content { undo };
    };

    carve::playground::Factory rollWindow (RollWindowOptions o)
    {
        return [o] { return std::make_unique<RollWindowHarness> (o); };
    }
}

// The Transpose submenu of the roll's "..." menu, its box, and what it says of
// notes that do not fit. A menu is a window of its own: this one is put in
// the picture instead. The items round it are the pattern menu's, for the
// company it is in (GeneratorController::showPatternMenu has the real ones).
namespace
{
    enum class TransposePicture { menu, submenu, box, tooHigh };

    class TransposeHarness : public juce::Component
    {
    public:
        TransposeHarness (TransposePicture picture, bool selected, bool longMenu)
            : roll ({ .clipboard = selected ? RollWindowOptions::Clipboard::selected : RollWindowOptions::Clipboard::none })
        {
            addAndMakeVisible (roll);
            setSize (roll.getWidth(), roll.getHeight());

            auto& transpose = roll.getContent().getTransposeMenu();

            if (picture == TransposePicture::tooHigh)
            {
                transpose.transpose (60);
                return;
            }

            if (picture == TransposePicture::box)
            {
                box = TransposeMenu::createWindow ({ .numNotes = 4, .isSelection = true, .lowestPitch = 60, .highestPitch = 72 });
                addAndMakeVisible (*box);
                box->setCentrePosition (getLocalBounds().getCentre());
                return;
            }

            juce::PopupMenu menu;
            menu.addSectionHeader ("Verse");
            menu.addItem (4, TRANS ("Rename..."));

            if (longMenu)
            {
                juce::PopupMenu others;
                for (int i = 0; i < 6; ++i)
                    others.addItem (100 + i, "Generator " + juce::String (i + 2));
                menu.addSubMenu (TRANS ("Copy to generator"), others);
            }

            transpose.addTo (menu);
            menu.addSeparator();
            menu.addItem (2, TRANS ("Export as MIDI..."));
            menu.addItem (3, TRANS ("Import MIDI..."));
            menu.addSeparator();
            menu.addItem (5, TRANS ("Delete"), false);

            if (picture == TransposePicture::submenu)
                for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                    if (it.getItem().subMenu != nullptr)
                    {
                        const auto inner = *it.getItem().subMenu;
                        menu = inner;
                        break;
                    }

            showMenuForThisPlatform (menu, juce::PopupMenu::Options().withParentComponent (this)
                                               .withTargetScreenArea (localAreaToGlobal (juce::Rectangle<int> (240, 4, 30, 30))),
                                     [] (int) {});

            // A picture of it, since JUCE takes a menu down again at once
            // while the app is not the one in front.
            if (auto* shown = juce::Component::getCurrentlyModalComponent())
            {
                menuBounds = shown->getBounds();
                menuImage = shown->createComponentSnapshot (shown->getLocalBounds(), true, 2.0f);
            }

            juce::PopupMenu::dismissAllActiveMenus();
        }

        void paintOverChildren (juce::Graphics& g) override
        {
            if (menuImage.isValid())
                g.drawImage (menuImage, menuBounds.toFloat());
        }

    private:
        juce::Rectangle<int> menuBounds;
        juce::Image menuImage;
        RollWindowHarness roll;
        std::unique_ptr<juce::AlertWindow> box;
    };

    carve::playground::Factory transposePicture (TransposePicture picture, bool selected = false, bool longMenu = false)
    {
        return [=] { return std::make_unique<TransposeHarness> (picture, selected, longMenu); };
    }
}

CARVE_STORY ("Song", "PianoRollTranspose")
{
    story.add ("Menu, all notes", transposePicture (TransposePicture::menu));
    story.add ("Menu, notes selected", transposePicture (TransposePicture::menu, true));
    story.add ("Menu, many generators", transposePicture (TransposePicture::menu, false, true));
    story.add ("Submenu", transposePicture (TransposePicture::submenu));
    story.add ("Number", transposePicture (TransposePicture::box));
    story.add ("Too high", transposePicture (TransposePicture::tooHigh));
}

CARVE_STORY ("Song", "PianoRollWindow")
{
    using Kind = RollWindowOptions::Kind;
    story.add ("Synth", rollWindow ({}));
    story.add ("Empty pattern", rollWindow ({ .notes = false }));
    story.add ("Drum kit", rollWindow ({ .kind = Kind::drums }));
    story.add ("UTAU singer", rollWindow ({ .kind = Kind::singer }));
    story.add ("Break slicer (play modes)", rollWindow ({ .kind = Kind::breakSlicer }));
    story.add ("Electric bass (techniques)", rollWindow ({ .kind = Kind::bass }));
    story.add ("Small window", rollWindow ({ .width = 560, .height = 420 }));
    story.add ("Large window", rollWindow ({ .kind = Kind::singer, .width = 1600, .height = 900 }));

    // Copy and paste: the touch build shows its note bar's copy and cut and
    // its paste button; the desktop its shortcut bar's Cmd+C / Cmd+V.
    using Clipboard = RollWindowOptions::Clipboard;
    story.add ("Notes selected (copy)", rollWindow ({ .clipboard = Clipboard::selected }));
    story.add ("Pasted at the playhead", rollWindow ({ .clipboard = Clipboard::pasted }));
}

//==============================================================================
// The Generator window's frame: its tabs, or -- with the split turned on in
// Settings -- no tabs and the body split between an instrument (a page of
// stand-in knobs here) and the piano roll.
namespace
{
    struct GeneratorFrameOptions
    {
        GeneratorView view = GeneratorView::split;
        int width = 1000, height = 0;            // 0: what the window opens at
        bool fixedInstrument = false;            // a plugin's picture: scrolls, never squeezed
        std::optional<int> dividerDrag;          // pixels the divider is dragged by
        bool instrumentClosed = false;           // the bar's Inst button pressed
        bool rollAvailable = true;
    };

    class GeneratorFrameHarness : public juce::Component
    {
    public:
        explicit GeneratorFrameHarness (GeneratorFrameOptions o)
            : options (o), roll ({ .width = o.width, .height = 440 })
        {
            auto osc = std::make_unique<KnobSection> ("Osc 1");
            for (auto* name : { "Wave", "Tune", "Fine", "Level" })
                osc->addKnob (knob (name, KnobSize::medium));
            instrument.add (std::move (osc));

            auto filter = std::make_unique<KnobSection> ("Filter");
            filter->addKnob (knob ("Cutoff", KnobSize::large));
            filter->addKnob (knob ("Resonance", KnobSize::medium));
            filter->newRow();
            for (auto* name : { "Attack", "Decay", "Sustain", "Release" })
                filter->addKnob (knob (name, KnobSize::small));
            instrument.add (std::move (filter));

            auto amp = std::make_unique<KnobSection> ("Amp");
            amp->addKnob (knob ("Level", KnobSize::xlarge));
            instrument.add (std::move (amp));
            instrument.setSize (instrument.getPreferredWidth(), instrument.getPreferredHeight());

            const auto natural = instrument.getPreferredHeight();
            body.setComponents (instrument, roll);
            body.setTopNaturalHeight (natural);

            if (o.fixedInstrument)
                body.setTopMinimumSize (juce::Point<int> (instrument.getPreferredWidth(), natural));

            body.setTopCollapsed (o.instrumentClosed);
            tabs.setRollAvailable (o.rollAvailable);
            tabs.setView (o.view);
            body.setView (o.view);
            tabs.onViewChosen = [this] (GeneratorView v) { tabs.setView (v); body.setView (v); };

            addChildComponent (tabs);
            tabs.setVisible (o.view != GeneratorView::split);   // split has no tabs
            addAndMakeVisible (body);
            setSize (o.width, o.height > 0 ? o.height
                                           : natural + InstrumentRollSplit::barThickness + 440);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            tabs.setBounds (area.removeFromTop (tabs.isVisible() ? GeneratorTabBar::height : 0));
            body.setBounds (area);

            if (options.dividerDrag && ! dragged)
            {
                // Drag the divider as a hand would, once the layout exists.
                dragged = true;
                for (auto* child : body.getChildren())
                    if (child->getMouseCursor() == juce::MouseCursor::UpDownResizeCursor)
                    {
                        const auto from = child->getLocalBounds().getCentre().toFloat();
                        const auto to = from.translated (0.0f, (float) *options.dividerDrag);
                        const auto now = juce::Time::getCurrentTime();
                        auto source = juce::Desktop::getInstance().getMainMouseSource();
                        const auto event = [&] (juce::Point<float> pt)
                        {
                            return juce::MouseEvent (source, pt, juce::ModifierKeys::leftButtonModifier,
                                                     juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                     child, child, now, from, now, 1, false);
                        };
                        child->mouseDown (event (from));
                        child->mouseDrag (event (to));
                        child->mouseUp (event (to));
                    }
            }
        }

    private:
        static std::unique_ptr<ValueKnob> knob (const char* name, KnobSize size)
        {
            auto k = std::make_unique<ValueKnob> (name, size, 0.0, 1.0, 0.01, 0.0, false);
            k->setValue (0.25 + 0.5 * (std::abs (juce::String (name).hashCode()) % 100) / 100.0);
            k->setSize (k->getPreferredWidth(), k->getPreferredHeight());
            return k;
        }

        GeneratorFrameOptions options;
        bool dragged = false;
        GeneratorTabBar tabs;
        KnobPage instrument;
        RollWindowHarness roll;
        InstrumentRollSplit body;
    };

    carve::playground::Factory generatorFrame (GeneratorFrameOptions o)
    {
        return [o] { return std::make_unique<GeneratorFrameHarness> (o); };
    }
}

CARVE_STORY ("Song", "GeneratorWindow")
{
    story.add ("Split", generatorFrame ({}));
    // On a short screen (an iPad held sideways): the roll keeps its share and
    // the instrument scrolls rather than shrinks.
    story.add ("Split, short window", generatorFrame ({ .height = 390, .fixedInstrument = true }));
    story.add ("Split, divider dragged up", generatorFrame ({ .fixedInstrument = true, .dividerDrag = -120 }));
    story.add ("Split, instrument closed", generatorFrame ({ .instrumentClosed = true }));
    story.add ("Inst tab", generatorFrame ({ .view = GeneratorView::instrument, .height = 300 }));
    story.add ("Pianoroll tab", generatorFrame ({ .view = GeneratorView::pianoRoll, .height = 560 }));
    story.add ("No roll (audio track)", generatorFrame ({ .view = GeneratorView::instrument, .height = 300,
                                                          .rollAvailable = false }));
}

//==============================================================================
namespace
{
    struct TransportOptions
    {
        double positionBeats = 0.0;
        bool playing = false;
        bool loop = false;            // a LOOP range in the song
        bool unsaved = false;
        juce::String document = "Untitled";
        bool meter = false;           // a playback context with levels in it
        float levelDb = -12.0f;
        bool reference = false;
        bool recordAvailable = true, recording = false, capture = false;
        bool browserShown = false;
        bool songMode = false;        // the app starts in Pattern mode
        bool fileWord = false;        // the logo's "File", shown off the Mac
        bool mastering = false;       // the MASTERING lamp
        bool keyboardOn = false;      // the computer keyboard playing notes
        int width = 1200;
        AudioLoad load;
    };

    // The bar, and the transport strip under it where the playlist's toolbar
    // would be: the owner places the strip (see TransportBar).
    class TransportHarness : public juce::Component
    {
        struct StillEngine : OtherTransport
        {
            bool isPlaying() const override              { return playing; }
            void play() override                         { playing = true; }
            void stop() override                         { playing = false; }
            double getPositionBeat() override            { return position; }
            void setPositionBeat (double beat) override  { position = beat; }
            void setLoop (bool, double, double) override {}

            bool playing = false;
            double position = 0.0;
        };

    public:
        explicit TransportHarness (TransportOptions o) : options (o)
        {
            if (o.loop)
                song.setLoopRange (16.0, 32.0, nullptr);

            for (int i = 0; i < 3; ++i)
            {
                auto g = song.addGenerator ("G" + juce::String (i), model::Generator::synthType, nullptr);
                song.getPlaylist().addClip (g, g.addPattern ("P", 16.0, nullptr), i * 16.0, nullptr);
            }

            // The engine the bar drives: one that stands still where it is put.
            engine.position = o.positionBeats;
            engine.playing = o.playing;

            bar = std::make_unique<TransportBar> (song, undo);

            if (o.meter)
                bar->setPeakSource (peaksOf (o.levelDb, o.levelDb - 3.0f));
            if (o.load.proportion > 0.0)
            {
                // The overruns come after the first reading: what was there before it does not count.
                bar->setAudioLoadSource ([load = o.load, first = true]() mutable
                {
                    return AudioLoad { load.proportion, std::exchange (first, false) ? 0 : load.overruns };
                });
                for (int i = 0; i <= AudioLoadReadout::readingsPerFigure; ++i)
                    bar->update();
            }
            bar->getTransport().use (&engine);
            bar->setDocumentState (o.document, o.unsaved);
            bar->setRecords (o.recordAvailable ? app::TransportBar::Records::midi : app::TransportBar::Records::nothing);
            bar->setRecording (o.recording);
            bar->setCaptureAvailable (o.capture);
            bar->setBrowserShown (o.browserShown);
            bar->setListeningToReference (o.reference);
            bar->setFileWordShown (o.fileWord);
            bar->setMasteringMode (o.mastering);
            bar->setKeyboardShown (o.keyboardOn);
            bar->getAuditionLengthBeats = [] { return 8.0; };

            addAndMakeVisible (*bar);
            addAndMakeVisible (bar->getTransportStrip());

            const auto stripHeight = bar->getTransportStripHeight (o.width);
            setSize (o.width, TransportBar::preferredHeight + 8 + stripHeight);
        }

        ~TransportHarness() override
        {
            bar = nullptr;
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1e1e22));
        }

        void resized() override
        {
            auto area = getLocalBounds();
            bar->setBounds (area.removeFromTop (TransportBar::preferredHeight));
            area.removeFromTop (8);
            bar->getTransportStrip().setBounds (area.withWidth (juce::jmin (area.getWidth(), bar->getTransportStripWidth())));

            if (isTouchUi)
            {
                bar->setPatternMode (! options.songMode);   // the switch is in the playlist's toolbar
                return;
            }

            // Song mode is a click on the switch's right half: there is no
            // call for it, MainComponent follows the switch.
            if (options.songMode && ! switched)
                for (auto* child : bar->getTransportStrip().getChildren())
                    if (auto* modeSwitch = dynamic_cast<PlayModeSwitch*> (child); modeSwitch != nullptr && ! modeSwitch->getBounds().isEmpty())
                    {
                        switched = true;
                        carve::playground::clickAt (*modeSwitch, { modeSwitch->getWidth() * 3 / 4, modeSwitch->getHeight() / 2 });
                    }
        }

    private:
        TransportOptions options;
        bool switched = false;
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        StillEngine engine;   // before the bar, which points at it
        std::unique_ptr<TransportBar> bar;
    };

    carve::playground::Factory transport (TransportOptions o)
    {
        return [o] { return std::make_unique<TransportHarness> (o); };
    }
}

// The File menu in both its places, and what opens out of it, side by side. The
// Mac draws the menu bar's itself: the first is its items in our own menu.
namespace
{
    class FileMenuHarness : public juce::Component
    {
    public:
        FileMenuHarness (filemenu::Where where, bool needsHelp)
        {
            setSize (1500, forTouch (560, 760));

            const auto menu = filemenu::build (where, { .recentSongs = { "Summer demo.carve", "Neon.carve" }, .needsHelp = needsHelp, .checksForUpdates = needsHelp });
            take (menu);

            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                if (it.getItem().subMenu != nullptr)
                    take (*it.getItem().subMenu);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1e1e22));
            juce::Point<int> at (12, 12);
            int column = 0;

            for (const auto& [image, size] : pictures)
            {
                if (at.y > 12 && at.y + size.y > getHeight())
                    at = { at.x + column + 16, 12 };

                g.drawImage (image, juce::Rectangle<int> (at.x, at.y, size.x, size.y).toFloat());
                column = at.y == 12 ? size.x : juce::jmax (column, size.x);
                at.y += size.y + 12;
            }
        }

    private:
        // As TransposeHarness has it: JUCE takes a menu down again at once.
        void take (const juce::PopupMenu& menu)
        {
            showMenuForThisPlatform (menu, juce::PopupMenu::Options().withParentComponent (this), [] (int) {});

            if (auto* shown = juce::Component::getCurrentlyModalComponent())
                pictures.push_back ({ shown->createComponentSnapshot (shown->getLocalBounds(), true, 2.0f), { shown->getWidth(), shown->getHeight() } });

            juce::PopupMenu::dismissAllActiveMenus();
        }

        std::vector<std::pair<juce::Image, juce::Point<int>>> pictures;
    };

    // More lines than the screen has room for, where it comes up.
    class LongMenuHarness : public juce::Component
    {
    public:
        LongMenuHarness (int width, int height)
        {
            setSize (width, height);

            juce::PopupMenu menu;
            for (int i = 1; i <= 40; ++i)
                menu.addItem (i, "Preset " + juce::String (i), true, i == 7);

            showMenuForThisPlatform (menu, juce::PopupMenu::Options().withParentComponent (this)
                                               .withTargetScreenArea ({ 40, height / 4, 120, 30 }), [] (int) {});

            if (auto* shown = juce::Component::getCurrentlyModalComponent())
            {
                at = shown->getBounds();
                picture = shown->createComponentSnapshot (shown->getLocalBounds(), true, 2.0f);
            }

            juce::PopupMenu::dismissAllActiveMenus();
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1e1e22));
            g.drawImage (picture, at.toFloat());
        }

    private:
        juce::Image picture;
        juce::Rectangle<int> at;
    };
}

CARVE_STORY ("Song", "LongMenu")
{
    story.add ("Phone", [] { return std::make_unique<LongMenuHarness> (362, 779); });
    story.add ("iPad", [] { return std::make_unique<LongMenuHarness> (1000, 720); });
}

CARVE_STORY ("Song", "FileMenu")
{
    story.add ("Menu bar (Mac)", [] { return std::make_unique<FileMenuHarness> (filemenu::Where::menuBar, false); });
    story.add ("Logo menu (Mac)", [] { return std::make_unique<FileMenuHarness> (filemenu::Where::logoMenu, false); });
    story.add ("Logo menu (iPad, Windows, Linux)", [] { return std::make_unique<FileMenuHarness> (filemenu::Where::logoMenu, true); });
}

CARVE_STORY ("Song", "TransportBar")
{
    story.add ("Stopped (Pattern mode)", transport ({}));
    story.add ("Song mode", transport ({ .positionBeats = 37.0, .songMode = true }));
    story.add ("Playing, loop, meter", transport ({ .positionBeats = 21.0, .playing = true, .loop = true,
                                                     .document = "Summer demo", .meter = true, .songMode = true }));
    story.add ("Clipping", transport ({ .meter = true, .levelDb = 2.0f }));
    story.add ("Reference soloed", transport ({ .meter = true, .reference = true }));
    story.add ("Recording", transport ({ .playing = true, .recording = true, .capture = true }));
    story.add ("No MIDI input", transport ({ .recordAvailable = false }));
    story.add ("Unsaved, long name", transport ({ .unsaved = true,
                                                  .document = "Vocal take 3 (comped, breaths kept, second chorus doubled) - final FINAL v2" }));
    story.add ("Japanese name", transport ({ .unsaved = true, .document = juce::String::fromUTF8 ("夏のデモ（ボーカル入り）") }));
    story.add ("Browser shown", transport ({ .browserShown = true }));
    story.add ("iPad portrait", transport ({ .width = 768 }));
    story.add ("Narrow (strip folds)", transport ({ .width = 640 }));
    story.add ("Wide", transport ({ .width = 1800 }));
    story.add ("Off the Mac (File word)", transport ({ .fileWord = true }));
    story.add ("Off the Mac, iPad portrait", transport ({ .fileWord = true, .width = 768 }));
    story.add ("Mastering on, keyboard on", transport ({ .meter = true, .mastering = true, .keyboardOn = true }));
    story.add ("CPU load", transport ({ .meter = true, .load = { 0.23, 0 } }));
    story.add ("CPU load, dropouts", transport ({ .meter = true, .load = { 1.0, 1 } }));
    story.add ("CPU load, iPad portrait", transport ({ .meter = true, .width = 768, .load = { 1.0, 1 } }));
    story.add ("CPU load, narrow", transport ({ .width = 640, .load = { 0.85, 0 } }));
    story.add ("Mastering on, narrow", transport ({ .fileWord = true, .mastering = true, .width = 900 }));
}

//==============================================================================
namespace
{
    // The meter reading carve-core-shaped peaks once: update() takes the
    // level as the peak, so one call shows it.
    class MeterHarness : public juce::Component
    {
    public:
        MeterHarness (LevelMeterView::Orientation orientation, float leftDb, float rightDb, juce::Colour tint, int w, int h)
            : meter (orientation)
        {
            meter.setTint (tint);
            meter.update (peaksOf (leftDb, rightDb), "master");
            addAndMakeVisible (meter);
            setSize (w, h);
        }

        void resized() override  { meter.setBounds (getLocalBounds()); }

    private:
        LevelMeterView meter;
    };
}

CARVE_STORY ("Mixer", "LevelMeter")
{
    using O = LevelMeterView::Orientation;

    story.add ("Levels", []
    {
        auto gallery = std::make_unique<Gallery>();

        for (auto db : { -100.0f, -40.0f, -18.0f, -6.0f, 0.0f, 3.0f })
            gallery->add (std::make_unique<MeterHarness> (O::vertical, db, db - 4.0f, juce::Colours::transparentBlack, 12, 160),
                          db <= -100.0f ? juce::String ("silent") : juce::String (db, 0) + " dB");

        return gallery;
    });

    story.add ("Horizontal", []
    {
        auto gallery = std::make_unique<Gallery> (1);
        gallery->add (std::make_unique<MeterHarness> (O::horizontal, -12.0f, -15.0f, juce::Colours::transparentBlack, 120, 10), "master");
        gallery->add (std::make_unique<MeterHarness> (O::horizontal, -6.0f, -8.0f, juce::Colour (0xff9a86f0), 120, 10), "reference (tinted)");
        gallery->add (std::make_unique<MeterHarness> (O::horizontal, 1.5f, -1.0f, juce::Colours::transparentBlack, 120, 10), "over 0 dB");
        return gallery;
    });
}

//==============================================================================
namespace
{
    // One fader the way a mixer strip has it: the fader look-and-feel, the
    // volume taper, mute and solo keys under it, the meter beside it.
    class FaderStrip : public juce::Component
    {
    public:
        FaderStrip (FaderLookAndFeel& lnf, FaderLookAndFeel::FaderKind kind, float db, bool mute, bool solo, float meterDb)
        {
            setLookAndFeel (&lnf);
            volume.setSliderStyle (juce::Slider::LinearVertical);
            volume.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            FaderLookAndFeel::setKind (volume, kind);
            volume.setRange (0.0, 1.0);
            volume.setValue (dbToFaderPosition (db), juce::dontSendNotification);
            addAndMakeVisible (volume);

            pan.setSliderStyle (juce::Slider::LinearHorizontal);
            pan.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            pan.setRange (-1.0, 1.0);
            addAndMakeVisible (pan);

            FaderLookAndFeel::setKeyKind (muteButton, FaderLookAndFeel::KeyKind::mute);
            FaderLookAndFeel::setKeyKind (soloButton, FaderLookAndFeel::KeyKind::solo);
            muteButton.setToggleState (mute, juce::dontSendNotification);
            soloButton.setToggleState (solo, juce::dontSendNotification);
            addAndMakeVisible (muteButton);
            addAndMakeVisible (soloButton);

            meter.update (peaksOf (meterDb, meterDb - 2.0f), "track");
            addAndMakeVisible (meter);
            setSize (64, 260);
        }

        ~FaderStrip() override
        {
            setLookAndFeel (nullptr);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced (4);
            auto keys = area.removeFromBottom (22);
            muteButton.setBounds (keys.removeFromLeft (keys.getWidth() / 2).reduced (1, 0));
            soloButton.setBounds (keys.reduced (1, 0));
            area.removeFromBottom (4);
            pan.setBounds (area.removeFromTop (20));
            meter.setBounds (area.removeFromRight (8));
            volume.setBounds (area);
        }

    private:
        juce::Slider volume, pan;
        juce::TextButton muteButton { "M" }, soloButton { "S" };
        LevelMeterView meter;
    };

    // The look-and-feel in a base of its own, listed first, so it is
    // destroyed after the gallery's strips, which use it to the end.
    struct FaderLookAndFeelHolder
    {
        FaderLookAndFeel lookAndFeel;
    };

    class FaderRow : public FaderLookAndFeelHolder,
                     public Gallery
    {
    public:
        FaderLookAndFeel& getFaderLookAndFeel()  { return FaderLookAndFeelHolder::lookAndFeel; }
    };
}

CARVE_STORY ("Mixer", "FaderStrip")
{
    using K = FaderLookAndFeel::FaderKind;

    story.add ("Kinds and states", []
    {
        auto row = std::make_unique<FaderRow>();
        row->add (std::make_unique<FaderStrip> (row->getFaderLookAndFeel(), K::track, 0.0f, false, false, -12.0f), "track 0 dB");
        row->add (std::make_unique<FaderStrip> (row->getFaderLookAndFeel(), K::track, -12.0f, true, false, -100.0f), "muted");
        row->add (std::make_unique<FaderStrip> (row->getFaderLookAndFeel(), K::track, 4.0f, false, true, -3.0f), "soloed +4");
        row->add (std::make_unique<FaderStrip> (row->getFaderLookAndFeel(), K::bus, -6.0f, false, false, -20.0f), "bus");
        row->add (std::make_unique<FaderStrip> (row->getFaderLookAndFeel(), K::master, 0.0f, false, false, 1.0f), "master, over");
        row->add (std::make_unique<FaderStrip> (row->getFaderLookAndFeel(), K::track, -100.0f, false, false, -100.0f), "-inf");
        return row;
    });
}

//==============================================================================
namespace
{
    std::unique_ptr<juce::Component> parameterKnobs (KnobSize size)
    {
        struct Holder : public Gallery
        {
            std::vector<plugins::ParameterPtr> parameters;
        };

        auto holder = std::make_unique<Holder>();
        const auto add = [&] (plugins::ParameterPtr p, const juce::String& name)
        {
            holder->parameters.push_back (p);
            auto knob = std::make_unique<ParameterKnob> (*p, name, size, [] { return true; });
            knob->setSize (knob->getPreferredWidth(), knob->getPreferredHeight());
            holder->add (std::move (knob));
        };

        add (playground::standInParameter ("cutoff", { 20.0f, 20000.0f, 0.0f, 0.25f }, 2400.0f, 20000.0f, "Hz"), "Cutoff");
        add (playground::standInParameter ("resonance", { 0.0f, 1.0f }, 0.3f, 0.0f), "Resonance");
        add (playground::standInParameter ("pan", { -1.0f, 1.0f }, -0.4f, 0.0f), "Pan");
        add (playground::standInParameter ("gain", { -24.0f, 24.0f }, 6.0f, 0.0f, "dB"), "Gain");
        add (playground::standInParameter ("drive", { 0.0f, 1.0f }, 1.0f), "Drive");
        add (playground::standInParameter ("very long", { 0.0f, 1.0f }, 0.0f), "Very long parameter name");
        return holder;
    }

    std::unique_ptr<juce::Component> sliderRows (int width)
    {
        struct Holder : public juce::Component
        {
            std::vector<plugins::ParameterPtr> parameters;
            std::vector<std::unique_ptr<ParameterSliderRow>> rows;

            void resized() override
            {
                auto area = getLocalBounds();

                for (auto& r : rows)
                    r->setBounds (area.removeFromTop (EditorRow::height));
            }
        };

        auto holder = std::make_unique<Holder>();
        const auto add = [&] (plugins::ParameterPtr p, const juce::String& name)
        {
            holder->parameters.push_back (p);
            holder->rows.push_back (std::make_unique<ParameterSliderRow> (*p, name, [] { return true; }));
            holder->addAndMakeVisible (*holder->rows.back());
        };

        add (playground::standInParameter ("attack", { 0.0f, 2.0f }, 0.01f, {}, "s"), "Attack");
        add (playground::standInParameter ("release", { 0.0f, 5.0f }, 1.2f, {}, "s"), "Release");
        add (playground::standInParameter ("mix", { 0.0f, 100.0f }, 35.0f, {}, "%"), "Mix");
        add (playground::standInParameter ("threshold", { -60.0f, 0.0f }, -18.0f, {}, "dB"), "A threshold with a very long name");
        holder->setSize (width, 4 * EditorRow::height);
        return holder;
    }
}

namespace
{
    // An SFZ instrument's own controls, as SfzEditor shows them.
    std::unique_ptr<juce::Component> knobFlow (const juce::StringArray& names, int width, int height)
    {
        auto flow = std::make_unique<KnobFlow> (TRANS ("Instrument controls"));
        std::vector<std::pair<juce::String, std::shared_ptr<KnobParameter>>> knobs;
        for (int i = 0; i < names.size(); ++i)
            knobs.emplace_back (names[i], std::make_shared<EngineKnobParameter> (
                                              *playground::standInParameter ("cc" + juce::String (i), { 0.0f, 127.0f },
                                                                             (float) (i * 37 % 128), 63.5f),
                                              nullptr));
        flow->setKnobs (knobs);
        flow->setSize (width, height > 0 ? height : flow->getHeightFor (width));
        return flow;
    }
}

CARVE_STORY ("Controls", "KnobFlow")
{
    const juce::StringArray kit { "Roll dynamics", "Hi-hat pedal", "Snares off", "Kick dampen", "Kick tune", "Snare tune",
                                  "Low tom tune", "High tom tune", "Master tune", "Kick mic vol", "Snare mic vol",
                                  "OH mic vol", "OH width", "Mid mic vol", "Mid width", "Room mic vol", "Room width" };
    story.add ("A drum kit's", [kit] { return knobFlow (kit, 536, 0); });
    story.add ("Too little height", [kit] { return knobFlow (kit, 536, 120); });
    story.add ("Two", [] { return knobFlow ({ "Tone", "Room" }, 536, 0); });
    story.add ("Narrow", [kit] { return knobFlow (kit, 240, 0); });
}

CARVE_STORY ("Controls", "ParameterKnob")
{
    story.add ("Small", [] { return parameterKnobs (KnobSize::small); });
    story.add ("Large", [] { return parameterKnobs (KnobSize::large); });
}

CARVE_STORY ("Controls", "ParameterSliderRow")
{
    story.add ("Rows", [] { return sliderRows (420); });
    story.add ("Narrow", [] { return sliderRows (200); });
}

//==============================================================================
namespace
{
    struct PadOptions
    {
        bool filled = true;
        bool usedByPattern = false;
        int selected = 0;
        int bank = 0;
        std::vector<int> lit;
        bool longNames = false;
        int width = 360;
    };

    class PadHarness : public juce::Component
    {
    public:
        explicit PadHarness (PadOptions o)
        {
            const char* const names[] = { "Kick", "Snare", "Closed Hat", "Open Hat", "Clap", "Rim", "Tom Lo", "Tom Hi",
                                          "Crash", "Ride", "Shaker", "Cowbell", "Conga", "Bongo", "Snap", "FX" };
            const char* const longNames[] = { "Kick 909 (long tail, saturated).wav", "Snare - brushed - room mic.wav" };

            if (o.filled)
                for (int pad = 0; pad < drumkit::numPads; ++pad)
                {
                    if (pad >= 16 && pad % 3 != 0)
                        continue;

                    DrumPadGrid::PadInfo info;
                    info.sampleName = o.longNames ? juce::String (longNames[pad % 2]) : juce::String (names[pad % 16]);
                    info.usedByPattern = o.usedByPattern && (pad % 16 < 4);
                    info.soundSeconds = 0.5;
                    info.oneShot = true;
                    grid.setPadState (pad, info);
                }

            grid.setSelectedPad (o.selected);
            grid.setBank (o.bank);

            if (! o.lit.empty())
            {
                grid.setActivitySource (monitor);

                // A note-on of each since the grid looked, still held, as
                // carve-core counts one.
                for (auto pad : o.lit)
                {
                    const auto note = (size_t) drumkit::getNoteForPad (pad);
                    monitor->hitCounts[note].fetch_add (1, std::memory_order_relaxed);
                    monitor->held[note].store (true, std::memory_order_relaxed);
                }
            }

            addAndMakeVisible (grid);
            setSize (o.width, DrumPadGrid::getPreferredHeight());
        }

        void resized() override  { grid.setBounds (getLocalBounds()); }

    private:
        std::shared_ptr<plugins::NoteMonitorKernel::Shared> monitor = std::make_shared<plugins::NoteMonitorKernel::Shared>();
        DrumPadGrid grid;
    };

    carve::playground::Factory pads (PadOptions o)
    {
        return [o] { return std::make_unique<PadHarness> (o); };
    }
}

CARVE_STORY ("Instruments", "DrumPadGrid")
{
    story.add ("Empty kit", pads ({ .filled = false }));
    story.add ("Filled", pads ({}));
    story.add ("Used by pattern", pads ({ .usedByPattern = true, .selected = 5 }));
    story.add ("Pads playing", pads ({ .lit = { 0, 2, 9 } }));
    story.add ("Bank B", pads ({ .selected = 18, .bank = 1 }));
    story.add ("Long sample names", pads ({ .longNames = true }));
    story.add ("Narrow", pads ({ .width = 220 }));
    story.add ("Wide", pads ({ .width = 640 }));
}

//==============================================================================
// The compressor panel the acoustic drums' editor and the bus compressor's
// window show. It is a template on its plugin type, so a stand-in with the
// same members is all it needs: the parameters, the on switch, a level
// history with a phrase of drums in it.
#include "app/InstrumentFxPanels.h"
#include "playground/StandInCompressor.h"

namespace
{
    using playground::FakeCompressor;

    class CompressorHarness : public juce::Component
    {
    public:
        CompressorHarness (bool on, float threshold, float ratio, float level, int width)
            : compressor (on, threshold, ratio, level), panel (compressor, [] { return true; })
        {
            addAndMakeVisible (panel);
            setSize (width, CompressorPanel<FakeCompressor>::preferredHeight);
        }

        void resized() override  { panel.setBounds (getLocalBounds()); }

    private:
        FakeCompressor compressor;
        CompressorPanel<FakeCompressor> panel;
    };
}

CARVE_STORY ("Instruments", "CompressorPanel")
{
    story.add ("Working", [] { return std::make_unique<CompressorHarness> (true, -24.0f, 4.0f, -6.0f, 900); });
    story.add ("Off", [] { return std::make_unique<CompressorHarness> (false, -24.0f, 4.0f, -6.0f, 900); });
    story.add ("Limiting", [] { return std::make_unique<CompressorHarness> (true, -40.0f, 20.0f, 0.0f, 900); });
    story.add ("Narrow", [] { return std::make_unique<CompressorHarness> (true, -24.0f, 4.0f, -6.0f, 480); });
}

// The piano roll, and the UTAU singer's strips round it: the phoneme band
// under the roll and the sing bar over it. A song with one singer and one
// pattern is made here; the voicebank is an oto.ini written to a temporary
// folder (no recordings: the band only reads the timings).

#include <span>

#include "app/PhonemeBand.h"
#include "app/PianoRollComponent.h"
#include "app/SingBar.h"
#include "playground/Story.h"
#include "playground/StoryData.h"

using namespace carve;
using app::PhonemeBand;
using app::PianoRollComponent;
using app::SingBar;

namespace
{
    using carve::playground::hangulLine;
    using carve::playground::makeBank;
    using carve::playground::makeKoreanBank;
    using carve::playground::sakura;

    //==========================================================================
    // A song, one generator and its pattern, and the roll over it in a
    // viewport; optionally the phoneme band under it, as the piano roll window
    // lays them out.
    class RollHarness : public juce::Component
    {
    public:
        struct Options
        {
            bool notes = true, lyrics = false, sings = false, band = false, cvvc = false, korean = false;
            bool selectAll = false, selectOne = false, drums = false;
            bool modelled = false;   // the modelled singer's line, one note of it drawn over, the pitch tool out
            bool nudge = false;   // the selection then moved by the keys: Shift+Down, then Right twice
            int width = 900, height = 420;
        };

        explicit RollHarness (Options o) : options (o)
        {
            auto generator = song.addGenerator ("Singer", options.drums ? model::Generator::drumKitType : model::Generator::utauType, nullptr);
            pattern.emplace (generator.addPattern ("Verse", 16.0, nullptr));

            if (options.notes)
            {
                if (options.drums)
                {
                    for (int step = 0; step < 32; ++step)
                    {
                        const auto beat = step * 0.5;

                        if (step % 4 == 0)       pattern->addNote (beat, 0.5, 36, 110, nullptr);
                        if (step % 8 == 4)       pattern->addNote (beat, 0.5, 38, 100, nullptr);
                        pattern->addNote (beat, 0.25, 42, step % 2 == 0 ? 90 : 60, nullptr);
                    }
                }
                else
                {
                    for (auto& n : options.korean ? std::span<const carve::playground::SungNote> (hangulLine) : sakura)
                    {
                        auto note = pattern->addNote (n.start, n.length, n.pitch, 100, nullptr);

                        if (options.lyrics)
                            note.setLyric (juce::String::fromUTF8 (n.lyric), nullptr);
                    }
                }
            }

            roll.setSong (song);

            if (options.drums)
                roll.setDrumMap ({ { 36, { "Kick" } }, { 38, { "Snare" } }, { 42, { "Closed Hat" } },
                                   { 46, { "Open Hat", false } }, { 49, { "Crash" } } });

            roll.setShowsLyrics (options.lyrics);

            if (options.korean)
                roll.setLyricReading (voice::lyrics::Reading::korean);

            if (options.sings)
                roll.setSingingVoice ([] { return std::optional<PianoRollComponent::SingingVoice> (
                                                      model::singing::LineVoice { 0.3, 5.5, 40.0 }); });

            if (options.modelled)
            {
                roll.setSingingVoice ([] { return std::optional<PianoRollComponent::SingingVoice> (
                                                      model::singing::LineVoice { .modelled = model::singing::ModelledVoice {} }); });
                roll.setTool (PianoRollComponent::Tool::pitch);
                pattern->replaceControllerSpan (model::Pattern::Controller::singPitch, 2.0, 4.0,
                                                { { 2.0, -1.0f }, { 2.5, 1.0f }, { 3.0, -1.0f }, { 3.5, 1.0f }, { 4.0, 0.0f } }, nullptr);
            }

            roll.setPattern (pattern);

            if (options.selectAll)
                roll.selectAllNotes();
            else if (options.selectOne && pattern->getNumNotes() > 2)
                roll.selectOnly (pattern->getNote (2));

            if (options.nudge)
            {
                roll.keyPressed (juce::KeyPress (juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier, 0));
                roll.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
                roll.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
            }

            viewport.setViewedComponent (&roll, false);
            viewport.setScrollBarsShown (true, true);
            addAndMakeVisible (viewport);

            if (options.band)
            {
                bank = options.korean ? makeKoreanBank() : makeBank (options.cvvc);
                band.setBankSource ([b = bank] { return b; });
                addAndMakeVisible (band);
            }

            setSize (options.width, options.height + (options.band ? PhonemeBand::preferredHeight : 0));
        }

        ~RollHarness() override
        {
            viewport.setViewedComponent (nullptr, false);
        }

        void resized() override
        {
            auto area = getLocalBounds();

            if (options.band)
                band.setBounds (area.removeFromBottom (PhonemeBand::preferredHeight));

            viewport.setBounds (area);

            // Again, now the roll is in a sized viewport: it widens itself to
            // at least the viewport's width only when it can see one.
            roll.setPattern (pattern);

            // Around the notes: the melody sits about A4, the kit about C1.
            viewport.setViewPosition (0, juce::jmax (0, roll.pitchToViewY (options.drums ? 50 : 76)));
            band.setScrollOffset (viewport.getViewPositionX());
        }

    private:
        Options options;
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        std::optional<model::Pattern> pattern;
        PianoRollComponent roll { undo };
        juce::Viewport viewport;
        std::shared_ptr<const voice::Voicebank> bank;
        PhonemeBand band { roll };
    };

    carve::playground::Factory roll (RollHarness::Options options)
    {
        return [options] { return std::make_unique<RollHarness> (options); };
    }
}

CARVE_STORY ("Singer", "PianoRoll")
{
    story.add ("Empty", roll ({ .notes = false }));
    story.add ("Melody", roll ({}));
    story.add ("Selected", roll ({ .selectAll = true }));
    story.add ("Lyrics and sung pitch", roll ({ .lyrics = true, .sings = true }));
    story.add ("Modelled voice's pitch, drawn over", roll ({ .lyrics = true, .modelled = true }));
    story.add ("Drum rows", roll ({ .drums = true }));
    story.add ("Selected drums", roll ({ .selectAll = true, .drums = true }));
    story.add ("One note, nudged by keys", roll ({ .selectOne = true, .nudge = true }));
    story.add ("Narrow", roll ({ .width = 320, .height = 300 }));
    story.add ("Wide", roll ({ .lyrics = true, .width = 1800, .height = 600 }));
}

CARVE_STORY ("Singer", "PhonemeBand")
{
    story.add ("CV bank", roll ({ .lyrics = true, .sings = true, .band = true, .height = 260 }));
    story.add ("CVVC bank", roll ({ .lyrics = true, .sings = true, .band = true, .cvvc = true, .height = 260 }));
    story.add ("Korean bank", roll ({ .lyrics = true, .sings = true, .band = true, .korean = true, .height = 260 }));
    story.add ("One note selected", roll ({ .lyrics = true, .sings = true, .band = true, .selectOne = true, .height = 260 }));
    story.add ("No lyrics", roll ({ .band = true, .height = 260 }));
    story.add ("Narrow", roll ({ .lyrics = true, .sings = true, .band = true, .width = 360, .height = 260 }));
}

CARVE_STORY ("Singer", "SingBar")
{
    const auto bar = [] (SingBar::Shown shown)
    {
        return [shown]
        {
            auto b = std::make_unique<SingBar>();
            b->show (shown);
            b->setSize (900, SingBar::preferredHeight);
            return b;
        };
    };

    story.add ("Nothing selected", bar ({}));
    story.add ("One note", bar ({ .timing = 20, .consonant = -15, .overlap = 0, .numSelected = 1,
                                  .sings = juce::String::fromUTF8 ("- さ") }));
    story.add ("Several differing", bar ({ .timing = std::nullopt, .consonant = 0, .overlap = std::nullopt,
                                            .numSelected = 5 }));
    story.add ("Squeezed", bar ({ .timing = 40, .consonant = 0, .overlap = 30, .numSelected = 1,
                                  .sings = juce::String::fromUTF8 ("a k"), .squeezed = true }));
    const juce::StringArray colours { "", "Power", "Whisper" };
    story.add ("Voice colours, as the singer is set", bar ({ .timing = 0, .consonant = 0, .overlap = 0, .numSelected = 1,
                                                             .sings = juce::String::fromUTF8 ("- さ"), .colours = colours,
                                                             .colour = std::optional<juce::String>() }));
    story.add ("Voice colours, the note's own", bar ({ .timing = 0, .consonant = 0, .overlap = 0, .numSelected = 1,
                                                       .sings = juce::String::fromUTF8 ("- さ_P"), .colours = colours,
                                                       .colour = std::optional<juce::String> ("Power") }));
    story.add ("Voice colours differing", bar ({ .timing = 0, .consonant = 0, .overlap = 0, .numSelected = 3, .colours = colours }));
    story.add ("Narrow", []
    {
        auto b = std::make_unique<SingBar>();
        b->show ({ .timing = 20, .consonant = -15, .overlap = 0, .numSelected = 1, .sings = juce::String::fromUTF8 ("- さ") });
        b->setSize (420, SingBar::preferredHeight);
        return b;
    });
}

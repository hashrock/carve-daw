// The piano roll, and the UTAU singer's strips round it: the phoneme band
// under the roll and the sing bar over it. A song with one singer and one
// pattern is made here; the voicebank is an oto.ini written to a temporary
// folder (no recordings: the band only reads the timings).

#include "app/PhonemeBand.h"
#include "app/PianoRollComponent.h"
#include "app/SingBar.h"
#include "playground/Story.h"

using namespace carve;
using app::PhonemeBand;
using app::PianoRollComponent;
using app::SingBar;

namespace
{
    // A bank that sings Japanese kana, CV (one recording per kana) or CVVC
    // (those, plus a vowel-to-consonant recording between notes).
    std::shared_ptr<const voice::Voicebank> makeBank (bool cvvc)
    {
        const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile (cvvc ? "carve-playground-bank-cvvc" : "carve-playground-bank-cv");
        folder.createDirectory();

        juce::String oto;
        const char* const kana[] = { "あ", "い", "う", "え", "お", "さ", "く", "ら", "や", "よ", "の", "そ", "は", "み", "わ" };

        for (auto* k : kana)
        {
            const auto alias = juce::String::fromUTF8 (k);
            const auto isVowel = alias == juce::String::fromUTF8 ("あ") || alias == juce::String::fromUTF8 ("い")
                              || alias == juce::String::fromUTF8 ("う") || alias == juce::String::fromUTF8 ("え")
                              || alias == juce::String::fromUTF8 ("お");

            // file=alias,offset,consonant,cutoff,preutterance,overlap
            oto << alias << ".wav=" << (cvvc ? "- " : "") << alias << ","
                << (isVowel ? "20,40,-200,15,5" : "30,110,-220,90,30") << "\n";

            if (cvvc)   // the plain CV too, for a note after a rest
                oto << alias << "_.wav=" << alias << ",30,110,-220,90,30\n";
        }

        if (cvvc)
            for (auto* v : { "a", "i", "u", "e", "o" })
                for (auto* c : { "s", "k", "r", "y", "n", "w", "h", "m" })
                    oto << v << "_" << c << ".wav=" << v << " " << c << ",10,60,-160,60,25\n";

        folder.getChildFile ("oto.ini").replaceWithText (oto, false, false, "\n");

        juce::String error;
        auto bank = voice::Voicebank::load (folder, error);
        jassert (bank != nullptr);
        return bank;
    }

    struct SungNote
    {
        double start, length;
        int pitch;
        const char* lyric;
    };

    // さくら さくら やよいの そらは, roughly.
    const SungNote sakura[] = {
        { 0.0, 1.0, 69, "さ" }, { 1.0, 1.0, 69, "く" }, { 2.0, 2.0, 71, "ら" },
        { 4.0, 1.0, 69, "さ" }, { 5.0, 1.0, 69, "く" }, { 6.0, 2.0, 71, "ら" },
        { 8.0, 1.0, 69, "や" }, { 9.0, 1.0, 71, "よ" }, { 10.0, 1.0, 72, "い" }, { 11.0, 1.0, 71, "の" },
        { 12.0, 1.0, 69, "そ" }, { 13.0, 0.5, 71, "ら" }, { 13.5, 0.5, 69, "わ" }, { 14.0, 2.0, 65, "あ" },
    };

    //==========================================================================
    // A song, one generator and its pattern, and the roll over it in a
    // viewport; optionally the phoneme band under it, as the piano roll window
    // lays them out.
    class RollHarness : public juce::Component
    {
    public:
        struct Options
        {
            bool notes = true, lyrics = false, sings = false, band = false, cvvc = false;
            bool selectAll = false, selectOne = false, drums = false;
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
                    for (auto& n : sakura)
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

            if (options.sings)
                roll.setSingingVoice ([] { return std::optional<PianoRollComponent::SingingVoice> (
                                                      model::singing::LineVoice { 0.3, 5.5, 40.0 }); });

            roll.setPattern (pattern);

            if (options.selectAll)
                roll.selectAllNotes();
            else if (options.selectOne && pattern->getNumNotes() > 2)
                roll.selectOnly (pattern->getNote (2));

            viewport.setViewedComponent (&roll, false);
            viewport.setScrollBarsShown (true, true);
            addAndMakeVisible (viewport);

            if (options.band)
            {
                bank = makeBank (options.cvvc);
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
    story.add ("Drum rows", roll ({ .drums = true }));
}

CARVE_STORY ("Singer", "PhonemeBand")
{
    story.add ("CV bank", roll ({ .lyrics = true, .sings = true, .band = true, .height = 260 }));
    story.add ("CVVC bank", roll ({ .lyrics = true, .sings = true, .band = true, .cvvc = true, .height = 260 }));
    story.add ("One note selected", roll ({ .lyrics = true, .sings = true, .band = true, .selectOne = true, .height = 260 }));
    story.add ("No lyrics", roll ({ .band = true, .height = 260 }));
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
}

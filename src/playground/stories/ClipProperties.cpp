// The clip properties drawer at the playlist's right: what the selected clips
// are, and for a picture clip its preview and look.

#include "app/ClipPropertiesPanel.h"
#include "app/FontList.h"
#include "app/TouchUi.h"
#include "playground/Story.h"
#include "OverlaySong.h"
#include "PortraitSeed.h"

#include <juce_audio_formats/juce_audio_formats.h>

using namespace carve;
using app::ClipPropertiesPanel;

namespace
{
    // A second of a decaying tone, written once to a temporary file, for an
    // audio clip to name.
    juce::File toneFile()
    {
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("carve-playground-tone.wav");

        if (! file.existsAsFile())
        {
            juce::AudioBuffer<float> buffer (1, 44100);

            for (int i = 0; i < buffer.getNumSamples(); ++i)
                buffer.setSample (0, i, 0.8f * std::exp (-3.0f * (float) i / 44100.0f)
                                         * std::sin (juce::MathConstants<float>::twoPi * 110.0f * (float) i / 44100.0f));

            juce::WavAudioFormat wav;

            if (auto out = file.createOutputStream())
                if (auto writer = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (out.get(), 44100.0, 1, 16, {}, 0)))
                {
                    (void) out.release();   // the writer owns it now
                    writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
                }
        }

        return file;
    }

    struct ClipOptions
    {
        enum class What { nothing, pattern, patterns, patternHeadOff, audio, missingAudio, picture, mixed } what = What::nothing;
        int height = 560;
    };

    class ClipHarness : public juce::Component
    {
    public:
        explicit ClipHarness (ClipOptions o)
        {
            using What = ClipOptions::What;
            auto synth = song.addGenerator ("Lead synth", model::Generator::synthType, nullptr);
            auto verse = synth.addPattern ("Verse", 8.0, nullptr);
            auto audio = song.addGenerator ("Vocals", model::Generator::audioType, nullptr);
            auto pictures = song.addGenerator ("Pictures", model::Generator::visualSamplerType, nullptr);
            auto playlist = song.getPlaylist();

            std::vector<model::PlaylistItem> items;

            if (o.what == What::pattern || o.what == What::patterns || o.what == What::mixed)
                items.emplace_back (playlist.addClip (synth, verse, 0.0, nullptr).state);

            if (o.what == What::patterns)
                for (int i = 1; i < 4; ++i)
                    items.emplace_back (playlist.addClip (synth, verse, i * 8.0, nullptr).state);

            if (o.what == What::patternHeadOff)
            {
                items.emplace_back (playlist.addClip (synth, verse, 0.0, nullptr).state);
                items.back().moveHeadTo (-1.25, song, nullptr);
            }

            if (o.what == What::audio || o.what == What::mixed)
                items.emplace_back (playlist.addAudioClip (audio, toneFile(), 0.0, 1.0, nullptr).state);

            if (o.what == What::missingAudio)
                items.emplace_back (playlist.addAudioClip (audio, juce::File ("/Volumes/Old Drive/take 3.wav"), 0.0, 4.0, nullptr).state);

            if (o.what == What::picture)
                items.emplace_back (playlist.addVisualClip (pictures, juce::File (CARVE_SOURCE_PICTURE), 0.0, 4.0, nullptr).state);

            panel.setSong (song);
            panel.setSelection (items);
            addAndMakeVisible (panel);

            // MainComponent's clipPanelWidth.
            setSize (app::forTouch (210, 260), o.height);
        }

        void resized() override  { panel.setBounds (getLocalBounds()); }

    private:
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        ClipPropertiesPanel panel { undo };
    };

    // The panel over a clip drawn from the song.
    class OverlayClipHarness : public juce::Component
    {
    public:
        OverlayClipHarness (const juce::String& type, bool portrait, const juce::String& font, bool isEdged)
        {
            demo.song.setVideoShape (portrait ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape, nullptr);

            auto look = demo.addOverlay (type);
            look.setSourceId (demo.singer.getId(), nullptr);
            look.setText (juce::String::fromUTF8 ("きらきら\nひかる"), nullptr);
            look.setFont (font, nullptr);

            if (isEdged)
            {
                look.setWeight (400, nullptr);
                look.setOutline (0.9f, nullptr);
                look.setShadow (0.8f, nullptr);
            }

            panel.setSong (demo.song);
            panel.setSelection ({ model::PlaylistItem (look.state) });
            addAndMakeVisible (panel);
            setSize (app::forTouch (210, 260), 760);
        }

        void resized() override  { panel.setBounds (getLocalBounds()); }

    private:
        juce::UndoManager undo;
        carve::playground::OverlaySong demo;
        ClipPropertiesPanel panel { undo };
    };

    // The same over a character: chosen or not yet, or one of another device.
    class PortraitClipHarness : public juce::Component
    {
    public:
        enum class Which { none, chosen, missing };

        PortraitClipHarness (Which which, bool upright)
        {
            demo.song.setVideoShape (upright ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape, nullptr);
            const auto state = demo.addOverlay (model::Generator::visualPortraitType).state;
            panel.setSong (demo.song);
            panel.setSelection ({ model::PlaylistItem (state) });
            addAndMakeVisible (panel);
            setSize (app::forTouch (210, 260), 760);

            if (which == Which::missing)
                model::VisualLook (state).setPortrait ({ "abc", {}, "Somebody_v1.2.zip", "Somebody" }, nullptr);

            if (which == Which::chosen)
                carve::playground::addPortraitSeed (*portraits, "layers.zip", [safe = juce::Component::SafePointer (this), state] (const juce::String& id)
                {
                    if (safe != nullptr)
                        model::VisualLook (state).setPortrait (safe->portraits->find (id)->getReference(), nullptr);
                });
        }

        void resized() override  { panel.setBounds (getLocalBounds()); }

    private:
        juce::SharedResourcePointer<app::Portraits> portraits;
        juce::UndoManager undo;
        carve::playground::OverlaySong demo;
        ClipPropertiesPanel panel { undo };
    };

    carve::playground::Factory portraitPanel (PortraitClipHarness::Which which, bool upright = false)
    {
        return [which, upright] { return std::make_unique<PortraitClipHarness> (which, upright); };
    }

    carve::playground::Factory overlayPanel (const juce::String& type, bool portrait = false, const juce::String& font = {}, bool isEdged = false)
    {
        return [type, portrait, font, isEdged] { return std::make_unique<OverlayClipHarness> (type, portrait, font, isEdged); };
    }

    carve::playground::Factory clipPanel (ClipOptions o)
    {
        return [o] { return std::make_unique<ClipHarness> (o); };
    }
}

CARVE_STORY ("Song", "ClipPropertiesPanel")
{
    using What = ClipOptions::What;
    story.add ("Nothing selected", clipPanel ({}));
    story.add ("Pattern clip", clipPanel ({ .what = What::pattern }));
    story.add ("Four pattern clips", clipPanel ({ .what = What::patterns }));
    story.add ("Pattern clip, its head left out", clipPanel ({ .what = What::patternHeadOff }));
    story.add ("Audio clip", clipPanel ({ .what = What::audio }));
    story.add ("Missing audio file", clipPanel ({ .what = What::missingAudio }));
    story.add ("Picture clip", clipPanel ({ .what = What::picture }));
    story.add ("Piano roll clip", overlayPanel (model::Generator::visualPianoRollType));
    story.add ("Piano roll clip, upright", overlayPanel (model::Generator::visualPianoRollType, true));
    story.add ("Spectrum clip", overlayPanel (model::Generator::visualSpectrumType));
    story.add ("Text clip", overlayPanel (model::Generator::visualTextType));
    story.add ("Text clip, in a font", overlayPanel (model::Generator::visualTextType, false, "Hiragino Mincho ProN"));
    story.add ("Text clip, lighter, with an edge and a shadow", overlayPanel (model::Generator::visualTextType, false, "Hiragino Sans", true));
    story.add ("Text clip, its font missing", overlayPanel (model::Generator::visualTextType, false, "Somebody's Hand"));
    story.add ("Fonts to choose from", [] { return std::make_unique<carve::app::FontList> ("Hiragino Mincho ProN", juce::String::fromUTF8 ("きらきら\nひかる")); });
    story.add ("Colour clip", overlayPanel (model::Generator::visualColourType));
    story.add ("Character clip", portraitPanel (PortraitClipHarness::Which::chosen), 1500);
    story.add ("Character clip, upright", portraitPanel (PortraitClipHarness::Which::chosen, true), 1500);
    story.add ("Character clip, none yet", portraitPanel (PortraitClipHarness::Which::none));
    story.add ("Character clip, missing", portraitPanel (PortraitClipHarness::Which::missing));
    story.add ("Pattern and audio", clipPanel ({ .what = What::mixed }));
    story.add ("Short", clipPanel ({ .what = What::picture, .height = 300 }));
}

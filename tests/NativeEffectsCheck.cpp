#include "NativeEffectsCheck.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <optional>
#include <utility>
#include <vector>

#include "model/DemoSong.h"
#include "model/SampleSongs.h"
#include "model/SongModel.h"
#include "kernels/effects/Equaliser.h"
#include "kernels/wavetable/WavetableParams.h"
#include "plugins/AcousticDrumsPlugin.h"
#include "plugins/GabberKickPlugin.h"
#include "plugins/CorePlugin.h"
#include "plugins/EffectTypes.h"
#include "sync/CoreRender.h"
#include "sync/InstrumentTypes.h"
#include "sync/LiveSync.h"
#include "sync/ModelInstances.h"
#include "sync/SongTempo.h"

namespace carve::test
{

namespace
{
    // Every effect carve-core plays natively, by its PLUGIN type.
    constexpr const char* nativeTypes[] = {
        "carveEq", "carveSaturation", "carveDelay", "carveCompressor", "carvePitchShifter",
        "carveFilter", "carveChorus", "carvePhaser", "carveBitcrusher", "carveDistortion",
        "carveStereoImager", "carveReverb", "carveLimiter", "carveOvertop", "carveBusCompressor",
        "carveDucker", "carveMultibandComp", "carveMultibandLimiter",
    };

    // Two of the plugin's parameters automated, one curve each: straight
    // and curved segments both ways (the gentle and the steep kind), a
    // value past the range's end, and two points at one beat. A third
    // parameter gets a point alone, which holds its value. `target`: the
    // effect's id, or the instrument's (AutomationLane::instrumentTarget).
    void automate (model::Generator& generator, const juce::String& target, const juce::String& type, int salt)
    {
        const auto parameters = plugins::corePluginParameters (type);
        for (size_t p = 0; p < parameters.size() && p < 3; ++p)
        {
            const auto& info = parameters[(p + (size_t) salt) % parameters.size()];
            const auto range = info.end - info.start;
            auto lane = generator.addAutomationLane (target, info.id, nullptr);
            auto at = [&] (double beat, float share, float curve)
            {
                lane.addPoint (beat, info.start + share * range, nullptr).setCurve (curve, nullptr);
            };
            if (p == 2)
            {
                at (3.0 + salt, 0.7f, 0.0f);
                continue;
            }
            const auto shift = 0.5 * (double) (salt % 4) + (double) p;
            at (0.0, 0.2f, 0.0f);
            at (2.0 + shift, 0.9f, 0.3f);
            at (5.0 + shift, 0.1f, -0.8f);
            at (7.5 + shift, 1.2f, 0.0f);   // past the end: clipped
            at (7.5 + shift, 0.5f, 0.7f);   // at the same beat
            at (11.0 + shift, 0.35f, -0.2f);
            at (14.0, 0.6f, 0.0f);
        }
    }

    void automate (model::Generator& generator, const model::Effect& effect, int salt)
    {
        automate (generator, effect.getId(), effect.getType(), salt);
    }

    // The demo with every native type in it, as described in the header.
    // `follow`: the duckers follow the kick (else they have no trigger, and
    // pass the sound through).
    model::Song buildStressSong (bool follow = true)
    {
        auto song = model::buildDemoSong();
        auto generators = song.getGenerators();
        jassert (generators.size() >= 3);

        auto group = song.addGroup ("Bus", nullptr);
        auto ret = song.addReturn ("Space", nullptr);

        // Spread over the three tracks: a latent effect (pitch shifter,
        // saturation, limiter) before automated ones on each.
        const std::vector<std::vector<const char*>> chains {
            { "carveSaturation", "carveEq", "carveDelay", "carveCompressor" },
            { "carvePitchShifter", "carveFilter", "carveChorus", "carvePhaser" },
            { "carveBitcrusher", "carveLimiter", "carveDistortion", "carveStereoImager", "carveReverb", "carveMultibandLimiter",
              "carveMultibandComp" },
        };
        int salt = 0;
        for (size_t g = 0; g < 3; ++g)
            for (const auto* type : chains[g])
            {
                auto effect = generators[g].getEffectChain().addEffect (type, nullptr, nullptr);
                automate (generators[g], effect, salt++);
                // The compressor hears another track (its trigger on).
                if (const auto* row = plugins::findBuiltEffectDescriptor (type); row->picksSidechainOnPicture())
                {
                    // The EQ ducks under it, a shelf and a peak.
                    using Eq = kernels::effects::Equaliser;
                    auto state = plugins::newEffectState (type);
                    for (const int band : { 0, 1 })
                        state.setProperty (Eq::parameters[(size_t) Eq::duckParameter (band, Eq::duckOn)].property, 1.0f, nullptr);
                    state.setProperty (Eq::parameters[Eq::midFreq1].property, 400.0f, nullptr);
                    effect.setInternalState (state, nullptr);
                    effect.setDuckSourceId (generators[1].getId(), nullptr);
                }
                else if (row->sidechain == plugins::EffectSidechain::audio)
                    effect.setSidechainSourceId (generators[1].getId(), nullptr);
            }

        // A Kick Designer for the duckers to follow: a three-beat pattern
        // looped over a longer placement, so its notes fall on the loop's
        // seam (one a hair before it), on the tempo changes (beats 4 and
        // 10) and a hair before them; and a chord, which is one hit.
        auto kick = song.addGenerator ("Kick", model::Generator::gabberKickType, nullptr);
        {
            auto pattern = kick.addPattern ("Four", 3.0, nullptr);
            for (const auto beat : { 0.0, 0.999, 1.0, 2.0, 2.999 })
                pattern.addNote (beat, 0.25, 36, 120, nullptr);
            pattern.addNote (2.0, 0.25, 43, 100, nullptr);
            model::ClipPlacement looped;
            looped.length = 13.5;
            song.getPlaylist().addClip (kick, pattern, 0.0, looped, nullptr);
        }

        // Duckers following it: one after a latent native effect, its
        // release, sync (the tempo at each note) and curve automated; one
        // synced on the group and one on the return.
        auto ducker = generators[1].getEffectChain().addEffect ("carveDucker", nullptr, nullptr);
        const auto trigger = follow ? kick.getId() : juce::String();
        const auto followed = song.setDuckerTrigger (ducker, trigger, nullptr);
        automate (generators[1], ducker, 3);
        auto withKnob = [] (model::Effect effect, const char* property, float value)
        {
            auto state = plugins::newEffectState (effect.getType());
            state.setProperty (property, value, nullptr);
            effect.setInternalState (state, nullptr);
            return effect;
        };
        auto onGroup = withKnob (group.getEffectChain().addEffect ("carveDucker", nullptr, nullptr), "sync", 3.0f);
        auto onReturn = withKnob (ret.getEffectChain().addEffect ("carveDucker", nullptr, nullptr), "hold", 40.0f);
        const auto followedOnBusses = song.setDuckerTrigger (onGroup, trigger, nullptr)
                                   && song.setDuckerTrigger (onReturn, trigger, nullptr);
        jassert (followed && followedOnBusses);
        juce::ignoreUnused (followed, followedOnBusses);

        generators[2].setGroupId (group.getId(), nullptr);
        for (const auto* type : { "carveOvertop", "carveBusCompressor", "carveLimiter" })
            group.getEffectChain().addEffect (type, nullptr, nullptr);
        generators[0].setSendGain (ret.getId(), -6.0f, nullptr);
        generators[1].setSendGain (ret.getId(), -9.0f, nullptr);
        for (const auto* type : { "carvePitchShifter", "carveReverb", "carveDelay" })
            ret.getEffectChain().addEffect (type, nullptr, nullptr);
        for (const auto* type : { "carveEq", "carveSaturation", "carveBusCompressor" })
            song.getMasterBus().getEffectChain().addEffect (type, nullptr, nullptr);

        song.addTempoChange (4.0, 140.0, nullptr);
        song.addTempoChange (10.0, 90.0, nullptr);
        return song;
    }

    struct Compared
    {
        size_t differing = 0, samples = 0;
        float largest = 0.0f, peak = 0.0f;
    };

    // What a render plays natively: the effects, or the instruments.
    enum class Moved { effects, instruments };

    std::optional<juce::AudioBuffer<float>> render (const model::Song& song, double rate, bool native, juce::String& error,
                                                    Moved moved = Moved::effects)
    {
        if (moved == Moved::effects)
            plugins::setNativeEffects (native);
        else
            plugins::setNativeInstruments (native);
        auto out = sync::renderWithCore (song, rate, sync::songLengthSeconds (song) + 1.0, error);
        plugins::setNativeEffects (true);
        plugins::setNativeInstruments (true);
        if (! out)
            return std::nullopt;
        return std::move (out->audio);
    }

    Compared compare (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        Compared c;
        if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        {
            c.differing = SIZE_MAX;
            return c;
        }
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            for (int i = 0; i < a.getNumSamples(); ++i)
            {
                const auto x = a.getSample (ch, i), y = b.getSample (ch, i);
                ++c.samples;
                c.peak = std::max (c.peak, std::abs (x));
                if (std::bit_cast<std::uint32_t> (x) != std::bit_cast<std::uint32_t> (y))
                {
                    ++c.differing;
                    c.largest = std::max (c.largest, std::abs (x - y));
                }
            }
        return c;
    }

    juce::String decibels (float x)
    {
        return x > 0.0f ? juce::String (juce::Decibels::gainToDecibels (x), 1) + " dBFS" : juce::String ("-inf");
    }
}

int runNativeEffectsCheck (const juce::File& dumpFolder)
{
    int failures = 0;
    for (const auto* type : nativeTypes)
        if (plugins::nativeEffect (type) == nullptr)
        {
            std::cout << "FAIL " << type << ": not played natively\n";
            ++failures;
        }

    struct Song
    {
        juce::String name;
        std::function<model::Song()> build;
        std::vector<double> rates;
    };
    std::vector<Song> songs { { "demo", [] { return model::buildDemoSong(); }, { 44100.0 } } };
    const auto names = model::sampleSongNames();
    for (int i = 0; i < names.size(); ++i)
        songs.push_back ({ names[i], [i] { return model::buildSampleSong (i); }, { 44100.0 } });
    songs.push_back ({ "native effects stress", [] { return buildStressSong(); }, { 44100.0, 96000.0 } });

    for (const auto& entry : songs)
    {
        const auto song = entry.build();
        if (dumpFolder != juce::File() && entry.name == "native effects stress")
        {
            dumpFolder.createDirectory();
            song.saveToFile (dumpFolder.getChildFile ("native-effects.carve"));
        }
        for (const auto rate : entry.rates)
        {
            sync::fillLiveShared (song, nullptr, rate);
            juce::String error;
            const auto native = render (song, rate, true, error);
            const auto hosted = native ? render (song, rate, false, error) : std::nullopt;
            const auto label = entry.name + " at " + juce::String (rate / 1000.0, 1) + " kHz";
            if (! native || ! hosted)
            {
                std::cout << "FAIL " << label << ": " << error << "\n";
                ++failures;
                continue;
            }
            const auto c = compare (*native, *hosted);
            const bool same = c.differing == 0 && c.peak > 0.0f;
            std::cout << (same ? "ok   " : "FAIL ") << label << ": "
                      << (c.differing == SIZE_MAX ? juce::String ("lengths differ")
                                                  : juce::String ((juce::int64) c.differing) + " of " + juce::String ((juce::int64) c.samples)
                                                        + " samples differ, by up to " + decibels (c.largest) + "; peak "
                                                        + decibels (c.peak))
                      << "\n";
            failures += same ? 0 : 1;
        }
    }

    // That the duckers above duck at all: without their kick, the stress
    // song must sound otherwise (else the comparison proved nothing of
    // their triggers).
    {
        juce::String error;
        const auto ducked = buildStressSong (true), left = buildStressSong (false);
        sync::fillLiveShared (ducked, nullptr, 44100.0);
        const auto a = render (ducked, 44100.0, true, error);
        sync::fillLiveShared (left, nullptr, 44100.0);
        const auto b = a ? render (left, 44100.0, true, error) : std::nullopt;
        const auto c = a && b ? compare (*a, *b) : Compared { SIZE_MAX };
        const bool ducks = c.differing != SIZE_MAX && c.differing > c.samples / 10;
        std::cout << (ducks ? "ok   " : "FAIL ") << "the stress song's duckers follow the kick: "
                  << (a && b ? juce::String ((juce::int64) c.differing) + " of " + juce::String ((juce::int64) c.samples)
                                   + " samples differ from the song without it"
                             : error)
                  << "\n";
        failures += ducks ? 0 : 1;
    }
    return failures;
}


namespace
{
    // Every instrument carve-core plays natively, by its generator type.
    constexpr const char* nativeInstrumentGenerators[] = {
        model::Generator::synthType, model::Generator::drumSynthType, model::Generator::bassModelType,
        model::Generator::pianoType, model::Generator::electricBassType, model::Generator::acousticDrumsType,
        model::Generator::gabberKickType, model::Generator::wavetableType, model::Generator::samplerType,
        model::Generator::drumKitType, model::Generator::soundFontType, model::Generator::soundFontType,
        model::Generator::breakType, model::Generator::breakType, model::Generator::breakType,
        model::Generator::utauType, model::Generator::vocalModelType, model::Generator::vocalModelEnType,
    };

    // Where the stress song's sound files are written: the same place every
    // run, so an older carve-render can play the saved song too.
    juce::File soundFolder()
    {
        return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("carve-native-instruments");
    }

    // A sound file made up here for the samplers to play (the repository
    // keeps none): `seconds` of a decaying tone on `pitch` Hz, with a
    // little noise, at `rate`, in `format`, mono or stereo. The same bits
    // every run.
    juce::File writeSoundFile (const juce::String& name, juce::AudioFormat& format, double rate, bool stereo,
                               double seconds, double pitch)
    {
        const int channels = stereo ? 2 : 1;
        const auto length = (int) (seconds * rate);
        juce::AudioBuffer<float> audio (channels, length);
        std::uint32_t noise = 12345u + (std::uint32_t) pitch;
        for (int i = 0; i < length; ++i)
        {
            noise = noise * 1664525u + 1013904223u;
            const auto t = i / rate;
            const auto tone = std::sin (juce::MathConstants<double>::twoPi * pitch * t) * std::exp (-3.0 * t);
            const auto hiss = ((double) (noise >> 8) / (double) (1u << 24) - 0.5) * 0.05;
            for (int ch = 0; ch < channels; ++ch)
                audio.setSample (ch, i, (float) (0.7 * tone * (ch == 0 ? 1.0 : 0.8) + hiss));
        }
        soundFolder().createDirectory();
        const auto file = soundFolder().getChildFile (name);
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (auto writer = format.createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (rate)
                                                                                         .withNumChannels (channels)
                                                                                         .withBitsPerSample (16)))
            writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
        return file;
    }

    // A sampler's sound: a file over a key range from a root, with a gain,
    // a pan and, if `start` or `length`, an excerpt of it.
    void addSound (model::Generator& generator, const juce::File& file, int root, int lowest, int highest, float gainDb,
                   float pan, double start = 0.0, double length = 0.0)
    {
        auto sound = generator.addSound (file, nullptr);
        sound.setRootNote (root, nullptr);
        sound.setKeyRange (lowest, highest, nullptr);
        sound.setGainDb (gainDb, nullptr);
        sound.setPan (pan, nullptr);
        if (start > 0.0 || length > 0.0)
            sound.setRegion (start, length, nullptr);
    }

    // A voicebank made up here for the UTAU singer (the repository keeps
    // none, and the check must not need anyone's): a few Japanese CV
    // recordings, each a voice-like tone -- a glottal pulse's harmonics
    // on a slow vibrato, shaped by the vowel's formants -- after a noise
    // burst for a consonant, with an oto.ini. The same bits every run.
    juce::File writeVoicebank()
    {
        struct Recording
        {
            const char* file;
            const char* alias;       // UTF-8
            double f1, f2, f3;       // the vowel's formants
            double consonantSec;     // noise before the vowel; 0 for none
            double noiseHz;          // where the consonant's noise sits
        };
        const Recording recordings[] = {
            { "a.wav", "\xe3\x81\x82", 800.0, 1200.0, 2500.0, 0.0, 0.0 },       // あ
            { "i.wav", "\xe3\x81\x84", 300.0, 2300.0, 3000.0, 0.0, 0.0 },       // い
            { "u.wav", "\xe3\x81\x86", 350.0, 1300.0, 2400.0, 0.0, 0.0 },       // う
            { "ka.wav", "\xe3\x81\x8b", 800.0, 1200.0, 2500.0, 0.05, 2500.0 },  // か
            { "sa.wav", "\xe3\x81\x95", 800.0, 1200.0, 2500.0, 0.12, 6000.0 },  // さ
            { "ra.wav", "\xe3\x82\x89", 800.0, 1200.0, 2500.0, 0.02, 1500.0 },  // ら
        };
        const auto folder = soundFolder().getChildFile ("bank");
        folder.createDirectory();
        constexpr double rate = 44100.0, lead = 0.1, vowelSec = 1.1;
        juce::String oto;
        juce::WavAudioFormat wav;
        std::uint32_t noise = 777u;
        for (const auto& r : recordings)
        {
            const auto vowelStart = lead + r.consonantSec;
            const auto length = (int) ((vowelStart + vowelSec) * rate);
            juce::AudioBuffer<float> audio (1, length);
            audio.clear();
            std::array<double, 40> phases {};
            double lowpassed = 0.0;
            for (int i = 0; i < length; ++i)
            {
                const auto t = i / rate;
                double y = 0.0;
                if (t >= vowelStart)
                {
                    const auto v = t - vowelStart;
                    const auto f0 = 220.0 * (1.0 + 0.004 * std::sin (juce::MathConstants<double>::twoPi * 5.0 * v));
                    const auto envelope = juce::jmin (1.0, v / 0.03, (vowelStart + vowelSec - t) / 0.05);
                    for (size_t k = 0; k < phases.size(); ++k)
                    {
                        const auto hz = f0 * (double) (k + 1);
                        phases[k] += juce::MathConstants<double>::twoPi * hz / rate;
                        auto gain = 0.0;
                        for (const auto [formant, width] : { std::pair { r.f1, 90.0 }, { r.f2, 120.0 }, { r.f3, 160.0 } })
                            gain += 1.0 / (1.0 + std::pow ((hz - formant) / width, 2.0));
                        y += std::sin (phases[k]) * gain / (double) (k + 1) * envelope;
                    }
                    y *= 0.35;
                }
                else if (t >= lead)
                {
                    noise = noise * 1664525u + 1013904223u;
                    const auto white = (double) (noise >> 8) / (double) (1u << 24) - 0.5;
                    // A one-pole low pass whose corner is the consonant's.
                    const auto a = std::exp (-juce::MathConstants<double>::twoPi * r.noiseHz / rate);
                    lowpassed = (1.0 - a) * white + a * lowpassed;
                    y = (white - lowpassed) * 0.3;
                }
                audio.setSample (0, i, (float) y);
            }
            const auto file = folder.getChildFile (r.file);
            file.deleteFile();
            std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
            if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (rate)
                                                                                           .withNumChannels (1)
                                                                                           .withBitsPerSample (16)))
                writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
            // offset, the fixed consonant, the cutoff (negative: a length),
            // the preutterance and the overlap, in ms.
            const auto offsetMs = lead * 1000.0 - 20.0;
            const auto preutterMs = r.consonantSec * 1000.0 + 20.0;
            oto << r.file << "=" << juce::String (juce::CharPointer_UTF8 (r.alias)) << ","
                << juce::String (offsetMs) << "," << juce::String (preutterMs + 60.0) << ","
                << juce::String (-(r.consonantSec + vowelSec) * 1000.0 + 40.0) << "," << juce::String (preutterMs) << ","
                << juce::String (juce::jmin (15.0, preutterMs * 0.5)) << "\n";
        }
        folder.getChildFile ("oto.ini").replaceWithText (oto, false, false, "\n");
        return folder;
    }

    // A table of four frames, morphing from a sine towards brighter ones,
    // written as a WAV to import as the stress song's Wavetable plays one.
    juce::File writeWavetableFile()
    {
        constexpr int frames = 4, size = kernels::wt::frameSize;
        juce::AudioBuffer<float> audio (1, frames * size);
        for (int f = 0; f < frames; ++f)
            for (int i = 0; i < size; ++i)
            {
                const auto phase = juce::MathConstants<double>::twoPi * i / size;
                audio.setSample (0, f * size + i,
                                 (float) (0.6 * std::sin (phase) + 0.1 * f * std::sin (3.0 * phase) + 0.05 * f * std::sin (7.0 * phase)));
            }
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("carve-native-wavetable.wav");
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (48000.0)
                                                                                       .withNumChannels (1)
                                                                                       .withBitsPerSample (16)))
            writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
        return file;
    }
}

juce::File writeTestVoicebank()
{
    return writeVoicebank();
}

model::Song buildNativeInstrumentsStressSong (bool automated)
{
    auto song = model::Song::create ("native instruments");
    std::vector<model::Generator> generators;
    for (const auto* type : nativeInstrumentGenerators)
        generators.push_back (song.addGenerator (type, type, nullptr));
    // Their trees in the song, as the app's sync keeps them, to turn knobs on.
    sync::storeMadeUpPluginStates (song);

    int salt = 0;
    for (size_t g = 0; g < generators.size(); ++g)
    {
        auto& generator = generators[g];
        const juce::String type = sync::findInstrumentPluginType (generator.getType());
        const bool drums = generator.getTypeInfo().typingHomeNote < 48;
        const int root = drums ? 36 : (g % 2 == 0 ? 57 : 40);

        // A three-beat pattern looped over a longer placement: a chord at
        // its start; notes on a beat that falls on the tempo changes (4
        // and 10) and a hair before them; one held across the loop's seam
        // and one a hair before it.
        auto pattern = generator.addPattern ("Loop", 3.0, nullptr);
        for (const auto offset : { 0, 4, 7 })
            pattern.addNote (0.0, drums ? 0.25 : 0.75, root + (drums ? offset / 2 : offset), 100 - offset * 3, nullptr);
        pattern.addNote (0.999, 0.25, root + 2, 70, nullptr);
        auto onChange = pattern.addNote (1.0, 0.5, root + 5, 120, nullptr);
        pattern.addNote (2.5, 1.0, root + 3, 90, nullptr);
        pattern.addNote (2.999, 0.25, root + 12, 60, nullptr);
        if (generator.readsTechniques())
            onChange.setTechnique (model::Note::Technique::slide, nullptr);
        // A break's play modes, a tune, and a note past its last slice.
        if (generator.readsPlayModes())
        {
            using Mode = model::Note::PlayMode;
            onChange.setPlayMode (g % 2 == 0 ? Mode::tapeStop : Mode::reverse, nullptr);
            pattern.addNote (0.25, 0.5, root + 1, 100, nullptr).setPlayMode (Mode::buzz, nullptr);
            pattern.addNote (1.5, 0.5, root + 6, 90, nullptr).setPlayMode (Mode::fadeOut, nullptr);
            auto tuned = pattern.addNote (2.0, 0.25, root + 4, 110, nullptr);
            tuned.setPlayMode (Mode::fadeIn, nullptr);
            tuned.setTune (-5, nullptr);
            pattern.addNote (2.25, 0.25, root + 40, 100, nullptr);
        }
        if (generator.getTypeInfo().readsPitchBend)
            pattern.replaceControllerPoints (model::Pattern::Controller::pitchBend, 0.0, 3.0,
                                             { { 0.5, 0.0f }, { 1.5, 0.8f }, { 2.5, -0.5f } }, nullptr);
        model::ClipPlacement looped;
        looped.length = 13.5;
        song.getPlaylist().addClip (generator, pattern, 0.0, looped, nullptr);

        if (automated)
            automate (generator, model::AutomationLane::instrumentTarget, type, salt++);

        // After every other instrument, a latent effect, then an automated
        // one: their time trails the instrument's by the latency.
        if (g % 2 == 1)
        {
            generator.getEffectChain().addEffect (g % 4 == 1 ? "carvePitchShifter" : "carveLimiter", nullptr, nullptr);
            auto filter = generator.getEffectChain().addEffect ("carveFilter", nullptr, nullptr);
            automate (generator, filter, salt++);
        }
    }

    // Switches the trees hold beside the knobs: the Electric Bass's, and the
    // Acoustic Drums' compressor and two pads' knobs.
    for (auto& generator : generators)
    {
        const juce::String type = sync::findInstrumentPluginType (generator.getType());
        auto state = generator.getInternalState (type);
        if (generator.getType() == juce::StringRef (model::Generator::electricBassType))
        {
            state.setProperty ("technique", "pluck", nullptr);
            state.setProperty ("mono", false, nullptr);
            state.setProperty ("ampOn", true, nullptr);
        }
        if (generator.getType() == juce::StringRef (model::Generator::acousticDrumsType))
        {
            using Param = plugins::AcousticDrumsPlugin::Param;
            state.setProperty ("compOn", true, nullptr);
            state.setProperty (plugins::AcousticDrumsPlugin::getPropertyId (0, Param::tune), 3.0f, nullptr);
            state.setProperty (plugins::AcousticDrumsPlugin::getPropertyId (1, Param::decay), 0.4f, nullptr);
        }
        // The Kick Designer's patch, another factory preset's (its stages
        // through the tree's JSON) with a knob of its own moved.
        if (generator.getType() == juce::StringRef (model::Generator::gabberKickType))
        {
            auto patch = plugins::gabber::getFactoryPreset (3);
            patch.base = 47.25;
            for (const auto& [id, value] : plugins::GabberKickPlugin::patchProperties (patch))
                state.setProperty (id, value, nullptr);
        }
        // The Wavetable's choices: unison, a warp, a filter, LFO 1 synced to
        // the tempo and routed to the cutoff, and osc B on, playing a table
        // imported from a file.
        if (generator.getType() == juce::StringRef (model::Generator::wavetableType))
        {
            namespace ids = kernels::wt::ids;
            state.setProperty (ids::oscVoices (0), 3, nullptr);
            state.setProperty (ids::oscWarp (0), 2, nullptr);
            state.setProperty (ids::filterType, 2, nullptr);
            state.setProperty (ids::lfoSync (0), 6, nullptr);
            state.setProperty (ids::modSource (0), 3, nullptr);
            state.setProperty (ids::modDest (0), 13, nullptr);
            state.setProperty (kernels::wt::getParamDef (kernels::wt::mod1Amount).id, 0.6f, nullptr);
            state.setProperty (ids::oscOn (1), true, nullptr);
            const auto file = writeWavetableFile();
            const auto error = kernels::wt::importTable (state, 1, file, nullptr);
            jassert (error.isEmpty());
            file.deleteFile();
        }
    }

    // The samplers' sounds, from files in three formats at three rates: the
    // Sampler's over overlapping key ranges, one an excerpt (and played
    // shorter than it), one of a file that is not there; the drum kit's on
    // its pads, two cut from the same file.
    {
        juce::WavAudioFormat wav;
        juce::AiffAudioFormat aiff;
        juce::FlacAudioFormat flac;
        const auto low = writeSoundFile ("low.wav", wav, 44100.0, false, 1.5, 110.0);
        const auto mid = writeSoundFile ("mid.aiff", aiff, 48000.0, true, 1.2, 330.0);
        const auto high = writeSoundFile ("high.flac", flac, 32000.0, false, 0.9, 660.0);
        const auto missing = soundFolder().getChildFile ("not-there.wav");
        missing.deleteFile();
        for (auto& generator : generators)
        {
            if (generator.getType() == juce::StringRef (model::Generator::samplerType))
            {
                addSound (generator, low, 55, 0, 60, -3.0f, -0.4f);
                addSound (generator, mid, 62, 58, 66, 0.0f, 0.5f, 0.05, 0.3);
                generator.getSounds().back().setLengthSeconds (0.2, nullptr);
                addSound (generator, missing, 60, 0, 127, 0.0f, 0.0f);
                addSound (generator, high, 69, 65, 127, 2.5f, 0.0f, 0.1);
            }
            if (generator.getType() == juce::StringRef (model::Generator::drumKitType))
            {
                addSound (generator, low, 36, 36, 36, 0.0f, 0.0f);
                addSound (generator, mid, 38, 38, 38, -2.0f, 0.3f, 0.02, 0.25);
                addSound (generator, low, 39, 39, 39, 1.0f, -0.6f, 0.4, 0.3);
                addSound (generator, missing, 41, 41, 41, 0.0f, 0.0f);
                addSound (generator, high, 48, 48, 48, -6.0f, 0.0f);
            }
        }

        // Three breaks: a stereo WAV loop repitched to the song's opening
        // tempo over cuts of its own (two closer than a note, one past the
        // loop's end); a mono AIFF at 48 kHz in even slices as recorded;
        // and a file that is not there.
        {
            const auto loopA = writeSoundFile ("break-a.wav", wav, 44100.0, true, 1.7, 180.0);
            const auto loopB = writeSoundFile ("break-b.aiff", aiff, 48000.0, false, 1.1, 260.0);
            int made = 0;
            for (auto& generator : generators)
                if (generator.isBreak())
                {
                    const int which = made++;
                    const auto file = which == 0 ? loopA : which == 1 ? loopB : missing;
                    const auto seconds = which == 0 ? 1.7 : 1.1;
                    generator.setBreakFile (file, seconds, 4.0, nullptr);
                    if (which == 0)
                    {
                        generator.setBreakSlices ({ 0.0, 0.1, 0.1003, 0.31, 0.5, 0.77, 0.9, 1.2, 1.45, 1.69 }, seconds, nullptr);
                        generator.setBreakBars (1, nullptr);
                        generator.setBreakRepitched (true, nullptr);
                    }
                    else if (which == 1)
                        generator.divideBreakEvenly (8, seconds, nullptr);
                }
        }

        // The UTAU singer on the voicebank made up above, singing a lyric
        // on every note.
        {
            const auto bank = writeVoicebank();
            const char* const lyrics[] = { "\xe3\x81\x8b", "\xe3\x81\x82", "\xe3\x81\x95", "\xe3\x81\x84",
                                           "\xe3\x82\x89", "\xe3\x81\x86" };   // か あ さ い ら う
            for (auto& generator : generators)
                if (generator.isUtau())
                {
                    generator.setVoicebankFolder (bank, nullptr);
                    int n = 0;
                    for (const auto& pattern : generator.getPatterns())
                        for (auto note : pattern.getNotes())
                            note.setLyric (juce::String (juce::CharPointer_UTF8 (lyrics[n++ % (int) std::size (lyrics)])), nullptr);
                }
        }

        // The Modelled Voice, in Japanese and in English: a lyric on every
        // note (contracted sounds, ん, っ, ー, a lyric that reads as nothing;
        // English clusters, codas, a word carried on with "+"), and a live
        // lyric for the keys played while it plays.
        {
            const char* const japanese[] = { "\xe3\x81\x8d\xe3\x82\x83", "\xe3\x82\x93", "\xe3\x81\x95",
                                             "\xe3\x81\xa3", "\xe3\x81\x9f", "\xe3\x83\xbc", "...",
                                             "\xe3\x81\xb0", "\xe3\x82\x89" };   // きゃ ん さ っ た ー ... ば ら
            const char* const english[] = { "strengths", "twin", "+", "kle", "star", "world", "+", "love", "this" };
            for (auto& generator : generators)
                if (generator.isVocalModel())
                {
                    const bool en = generator.isEnglishVocalModel();
                    int n = 0;
                    for (const auto& pattern : generator.getPatterns())
                        for (auto note : pattern.getNotes())
                        {
                            const auto* lyric = en ? english[n % (int) std::size (english)] : japanese[n % (int) std::size (japanese)];
                            note.setLyric (juce::String (juce::CharPointer_UTF8 (lyric)), nullptr);
                            ++n;
                        }
                    generator.getInternalState (sync::findInstrumentPluginType (generator.getType()))
                        .setProperty ("liveLyric", juce::String (juce::CharPointer_UTF8 (en ? "sing a song" : "\xe3\x81\x8b\xe3\x81\x82\xe3\x81\x97")),
                                      nullptr);   // かあし
                }
        }

        // Two SF2 players on one font: one on a preset it has, one on a
        // preset it lacks, which falls back to its first.
        bool first = true;
        for (auto& generator : generators)
            if (generator.getType() == juce::StringRef (model::Generator::soundFontType))
            {
                generator.setSoundFontFile (juce::File (CARVE_TEST_SOUNDFONT), nullptr);
                generator.setSoundFontPreset (0, first ? 40 : 3, nullptr);
                first = false;
            }
    }

    song.addTempoChange (4.0, 140.0, nullptr);
    song.addTempoChange (10.0, 90.0, nullptr);
    return song;
}

int runNativeInstrumentsCheck (const juce::File& dumpFolder)
{
    int failures = 0;
    {
        const auto song = buildNativeInstrumentsStressSong (true);
        for (const auto& generator : song.getGenerators())
            if (plugins::nativeInstrument (sync::findInstrumentPluginType (generator.getType())) == nullptr)
            {
                std::cout << "FAIL " << generator.getType() << ": not played natively\n";
                ++failures;
            }
    }

    struct Song
    {
        juce::String name;
        std::function<model::Song()> build;
        std::vector<double> rates;
    };
    std::vector<Song> songs { { "demo", [] { return model::buildDemoSong(); }, { 44100.0 } } };
    const auto names = model::sampleSongNames();
    for (int i = 0; i < names.size(); ++i)
        songs.push_back ({ names[i], [i] { return model::buildSampleSong (i); }, { 44100.0 } });
    songs.push_back ({ "native instruments stress", [] { return buildNativeInstrumentsStressSong (true); }, { 44100.0, 96000.0 } });

    for (const auto& entry : songs)
    {
        const auto song = entry.build();
        if (dumpFolder != juce::File() && entry.name == "native instruments stress")
        {
            dumpFolder.createDirectory();
            song.saveToFile (dumpFolder.getChildFile ("native-instruments.carve"));
        }
        for (const auto rate : entry.rates)
        {
            sync::fillLiveShared (song, nullptr, rate);
            juce::String error;
            const auto native = render (song, rate, true, error, Moved::instruments);
            const auto hosted = native ? render (song, rate, false, error, Moved::instruments) : std::nullopt;
            const auto label = entry.name + " at " + juce::String (rate / 1000.0, 1) + " kHz";
            if (! native || ! hosted)
            {
                std::cout << "FAIL " << label << ": " << error << "\n";
                ++failures;
                continue;
            }
            const auto c = compare (*native, *hosted);
            const bool same = c.differing == 0 && c.peak > 0.0f;
            std::cout << (same ? "ok   " : "FAIL ") << label << ": "
                      << (c.differing == SIZE_MAX ? juce::String ("lengths differ")
                                                  : juce::String ((juce::int64) c.differing) + " of " + juce::String ((juce::int64) c.samples)
                                                        + " samples differ, by up to " + decibels (c.largest) + "; peak "
                                                        + decibels (c.peak))
                      << "\n";
            failures += same ? 0 : 1;
        }
    }

    // That the instruments' automation is heard: without it the stress song
    // must sound otherwise (else the comparison proved nothing of it).
    {
        juce::String error;
        const auto a = render (buildNativeInstrumentsStressSong (true), 44100.0, true, error, Moved::instruments);
        const auto b = a ? render (buildNativeInstrumentsStressSong (false), 44100.0, true, error, Moved::instruments) : std::nullopt;
        const auto c = a && b ? compare (*a, *b) : Compared { SIZE_MAX };
        const bool heard = c.differing != SIZE_MAX && c.differing > c.samples / 10;
        std::cout << (heard ? "ok   " : "FAIL ") << "the stress song's instrument automation is heard: "
                  << (a && b ? juce::String ((juce::int64) c.differing) + " of " + juce::String ((juce::int64) c.samples)
                                   + " samples differ from the song without it"
                             : error)
                  << "\n";
        failures += heard ? 0 : 1;
    }

    // That the samplers and the SF2 players are heard, each: without its
    // sounds (or font) the stress song must sound otherwise.
    {
        juce::String error;
        const auto all = buildNativeInstrumentsStressSong (true);
        const auto a = render (all, 44100.0, true, error, Moved::instruments);
        const auto generators = all.getGenerators();
        for (size_t g = 0; g < generators.size(); ++g)
        {
            const auto& silenced = generators[g];
            const bool sings = silenced.getVoicebankFolder() != juce::File();
            const bool modelled = silenced.isVocalModel();
            if ((silenced.getSounds().empty() && ! sings && ! modelled) || (silenced.isBreak() && ! silenced.getBreakFile().existsAsFile()))
                continue;
            // The same song made again (its ids are new), less this one's
            // sounds (or voicebank, or a modelled singer's notes).
            auto without = buildNativeInstrumentsStressSong (true);
            auto generator = without.getGenerators()[g];
            for (const auto& sound : generator.getSounds())
                generator.removeSound (sound, nullptr);
            if (sings)
                generator.setVoicebankFolder (juce::File(), nullptr);
            if (modelled)
                for (auto pattern : generator.getPatterns())
                    for (const auto& note : pattern.getNotes())
                        pattern.removeNote (note, nullptr);
            const auto b = a ? render (without, 44100.0, true, error, Moved::instruments) : std::nullopt;
            const auto c = a && b ? compare (*a, *b) : Compared { SIZE_MAX };
            const bool heard = c.differing != SIZE_MAX && c.differing > c.samples / 20;
            std::cout << (heard ? "ok   " : "FAIL ") << "the stress song's " << silenced.getName() << " is heard: "
                      << (a && b ? juce::String ((juce::int64) c.differing) + " of " + juce::String ((juce::int64) c.samples)
                                       + " samples differ from the song without its sounds"
                                 : error)
                      << "\n";
            failures += heard ? 0 : 1;
        }
    }
    return failures;
}

}

// The Wavetable synth's sound (src/kernels/wavetable/WavetableDsp), free of the engine:
// the tables and their band-limited ladders, the aliasing a high note leaves,
// pitch, unison width, the filter, voice handling, and what it costs.
//
// The aliasing check is the one that matters most for how it sounds: a saw
// at 2.6 kHz is where a naive oscillator falls apart, and what folds back
// below 16 kHz there is measured against what was meant to be played.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <juce_dsp/juce_dsp.h>

#include "kernels/wavetable/WavetableDsp.h"
#include "kernels/wavetable/WavetableEngine.h"
#include "kernels/wavetable/WavetableParams.h"

using namespace carve::kernels::wt;

namespace
{
    constexpr double fs = 48000.0;

    struct Stereo
    {
        std::vector<float> l, r;
        explicit Stereo (int n) : l ((size_t) n, 0.0f), r ((size_t) n, 0.0f) {}

        bool finite() const
        {
            for (size_t i = 0; i < l.size(); ++i)
                if (! std::isfinite (l[i]) || ! std::isfinite (r[i]))
                    return false;
            return true;
        }

        double rms (int from, int to) const
        {
            double sum = 0.0;
            for (int i = from; i < to; ++i)
                sum += 0.5 * ((double) l[(size_t) i] * l[(size_t) i] + (double) r[(size_t) i] * r[(size_t) i]);
            return std::sqrt (sum / std::max (1, to - from));
        }
    };

    void render (Synth& s, Stereo& out, int from, int to)
    {
        // In blocks, the way a host calls it.
        for (int i = from; i < to; i += 512)
            s.process (out.l.data() + i, out.r.data() + i, std::min (512, to - i));
    }

    // Init sound: osc A on the saw of Basic Shapes, everything else off.
    Settings sawSettings()
    {
        Settings s;
        s.osc[0].position = 2.0f / 3.0f;
        s.osc[0].randomPhase = 0.0f;
        s.osc[1].on = false;
        s.amp = { 0.001f, 0.1f, 1.0f, 0.05f };
        return s;
    }

    // Power spectrum of a windowed stretch, bins of fs / size.
    std::vector<double> powerSpectrum (const std::vector<float>& x, int start, int order)
    {
        const int size = 1 << order;
        juce::dsp::FFT fft (order);
        std::vector<float> buffer ((size_t) size * 2, 0.0f);

        for (int i = 0; i < size; ++i)
        {
            // Blackman-Harris: sidelobes 92 dB down, so a harmonic's skirt
            // is not mistaken for aliasing beside it.
            const double a = 2.0 * juce::MathConstants<double>::pi * i / (size - 1);
            const double w = 0.35875 - 0.48829 * std::cos (a) + 0.14128 * std::cos (2.0 * a) - 0.01168 * std::cos (3.0 * a);
            buffer[(size_t) i] = (float) (x[(size_t) (start + i)] * w);
        }

        fft.performFrequencyOnlyForwardTransform (buffer.data(), true);
        std::vector<double> power ((size_t) size / 2);

        for (int i = 0; i < size / 2; ++i)
            power[(size_t) i] = (double) buffer[(size_t) i] * buffer[(size_t) i];

        return power;
    }

    double dB (double powerRatio)  { return 10.0 * std::log10 (std::max (1.0e-30, powerRatio)); }
} // namespace

TEST_CASE ("Wavetable: a table's ladder reproduces a sine and band-limits a saw", "[wavetable]")
{
    std::vector<float> sine ((size_t) frameSize);

    for (int i = 0; i < frameSize; ++i)
        sine[(size_t) i] = (float) std::sin (2.0 * juce::MathConstants<double>::pi * i / frameSize);

    const auto table = Table::build ("sine", sine);
    REQUIRE (table->numFrames == 1);

    for (int level = 0; level < numLevels; ++level)
    {
        const float* t = table->get (0, level);
        double error = 0.0;

        for (int i = -1; i < frameSize + 3; ++i)
            error = std::max (error, (double) std::abs (t[i] - sine[(size_t) ((i + frameSize) % frameSize)]));

        CHECK (error < 1.0e-4);
    }

    // A naive saw keeps every harmonic; the top level keeps one.
    std::vector<float> saw ((size_t) frameSize);

    for (int i = 0; i < frameSize; ++i)
        saw[(size_t) i] = 2.0f * (float) i / frameSize - 1.0f;

    const auto sawTable = Table::build ("saw", saw);
    const float* top = sawTable->get (0, numLevels - 1);
    double error = 0.0;

    for (int i = 0; i < frameSize; ++i)
    {
        const double expected = -std::sin (2.0 * juce::MathConstants<double>::pi * i / frameSize) * (2.0 / juce::MathConstants<double>::pi);
        error = std::max (error, std::abs (top[i] - expected));
    }

    CHECK (error < 0.02);
}

TEST_CASE ("Wavetable: the level read keeps every harmonic under the limit", "[wavetable]")
{
    const double limit = std::max (0.5 * fs, fs - 18000.0);

    for (double hz = 10.0; hz < 20000.0; hz *= 1.07)
    {
        const int level = levelForIncrement (hz / fs, fs);
        const double top = (double) (512 >> level) * hz;

        if (level < numLevels - 1)
            CHECK (top <= limit);

        if (level > 0)
            CHECK ((double) (512 >> (level - 1)) * hz > limit);   // and no more cut than that
    }
}

TEST_CASE ("Wavetable: every factory table builds", "[wavetable]")
{
    REQUIRE (getNumFactoryTables() == 64);
    std::set<juce::String> names;

    for (int i = 0; i < getNumFactoryTables(); ++i)
    {
        const auto table = getFactoryTable (i);
        REQUIRE (table != nullptr);
        CHECK (table->numFrames >= 1);
        names.insert (getFactoryTableName (i));

        float peak = 0.0f;
        bool finite = true;

        for (auto x : table->raw)
        {
            peak = std::max (peak, std::abs (x));
            finite = finite && std::isfinite (x);
        }

        INFO (getFactoryTableName (i));
        CHECK (finite);
        CHECK (std::abs (peak - 1.0f) < 1.0e-3f);
    }

    CHECK (names.size() == 64);
}

TEST_CASE ("Wavetable: a high saw leaves almost nothing aliased below 16 kHz", "[wavetable]")
{
    Synth synth;
    synth.prepare (fs);
    const auto table = getFactoryTable (0);
    synth.setTables (table.get(), nullptr);
    synth.setSettings (sawSettings());

    const int note = 100;   // 2637 Hz
    const double f0 = 440.0 * std::pow (2.0, (note - 69) / 12.0);
    Stereo out (48000);
    synth.noteOn (note, 1.0f);
    render (synth, out, 0, (int) out.l.size());
    REQUIRE (out.finite());

    constexpr int order = 15;
    const auto power = powerSpectrum (out.l, 8000, order);
    const double binHz = fs / (1 << order);
    double wanted = 0.0, aliased = 0.0;

    for (size_t b = 1; b < power.size(); ++b)
    {
        const double hz = (double) b * binHz;

        if (hz > 16000.0)
            break;

        const double nearest = std::round (hz / f0) * f0;

        if (std::abs (hz - nearest) <= 8.0 * binHz)
            wanted += power[b];
        else
            aliased += power[b];
    }

    const auto ratio = dB (aliased / wanted);
    WARN ("2.6 kHz saw, aliasing below 16 kHz: " << ratio << " dB");
    CHECK (ratio < -85.0);
}

TEST_CASE ("Wavetable: notes sound at their pitch", "[wavetable]")
{
    Synth synth;
    synth.prepare (fs);
    const auto table = getFactoryTable (0);
    synth.setTables (table.get(), nullptr);
    auto settings = sawSettings();
    settings.osc[0].position = 0.0f;   // the sine
    synth.setSettings (settings);

    Stereo out (48000);
    synth.noteOn (69, 1.0f);
    render (synth, out, 0, (int) out.l.size());

    // Upward zero crossings over the second half second, interpolated.
    double first = -1.0, last = -1.0;
    int crossings = 0;

    for (int i = 24000; i < 48000; ++i)
    {
        const float a = out.l[(size_t) i - 1], b = out.l[(size_t) i];

        if (a < 0.0f && b >= 0.0f)
        {
            const double at = i - 1 + a / (a - b);

            if (first < 0.0)
                first = at;
            else
                ++crossings;

            last = at;
        }
    }

    const double hz = crossings * fs / (last - first);
    CHECK (std::abs (1200.0 * std::log2 (hz / 440.0)) < 0.5);
}

TEST_CASE ("Wavetable: unison spreads wide, and Width 0 keeps it mono", "[wavetable]")
{
    auto correlation = [] (float width)
    {
        Synth synth;
        synth.prepare (fs);
        const auto table = getFactoryTable (0);
        synth.setTables (table.get(), nullptr);
        auto settings = sawSettings();
        settings.osc[0].voices = 7;
        settings.osc[0].detune = 0.35f;
        settings.osc[0].randomPhase = 1.0f;
        settings.osc[0].width = width;
        synth.setSettings (settings);

        Stereo out (24000);
        synth.noteOn (48, 1.0f);
        render (synth, out, 0, (int) out.l.size());

        double lr = 0.0, ll = 0.0, rr = 0.0;

        for (size_t i = 4000; i < out.l.size(); ++i)
        {
            lr += out.l[i] * out.r[i];
            ll += out.l[i] * out.l[i];
            rr += out.r[i] * out.r[i];
        }

        return lr / std::sqrt (ll * rr);
    };

    CHECK (correlation (0.0f) > 0.9999);
    CHECK (correlation (1.0f) < 0.8);
}

TEST_CASE ("Wavetable: the low pass takes the top off", "[wavetable]")
{
    auto rmsWith = [] (FilterType type, float cutoff)
    {
        Synth synth;
        synth.prepare (fs);
        const auto table = getFactoryTable (0);
        synth.setTables (table.get(), nullptr);
        auto settings = sawSettings();
        settings.filter = type;
        settings.cutoff = cutoff;
        settings.resonance = 0.0f;
        synth.setSettings (settings);

        Stereo out (24000);
        synth.noteOn (60, 1.0f);
        render (synth, out, 0, (int) out.l.size());
        REQUIRE (out.finite());
        return out.rms (4000, 24000);
    };

    const auto open = rmsWith (FilterType::off, 20000.0f);
    CHECK (rmsWith (FilterType::lp24, 20000.0f) > 0.9 * open);
    CHECK (rmsWith (FilterType::lp24, 150.0f) < 0.25 * open);
    CHECK (rmsWith (FilterType::hp24, 5000.0f) < 0.25 * open);
}

TEST_CASE ("Wavetable: released notes end, and the voice count follows", "[wavetable]")
{
    Synth synth;
    synth.prepare (fs);
    const auto table = getFactoryTable (5);
    synth.setTables (table.get(), table.get());
    auto settings = sawSettings();
    settings.osc[1].on = true;
    settings.osc[1].voices = 5;
    settings.subOn = true;
    settings.noiseOn = true;
    settings.filter = FilterType::lp12;
    settings.cutoff = 3000.0f;
    settings.resonance = 0.9f;
    settings.amp.release = 0.2f;
    synth.setSettings (settings);

    Stereo out (48000);
    synth.noteOn (60, 0.8f);
    synth.noteOn (64, 0.8f);
    synth.noteOn (67, 0.8f);
    render (synth, out, 0, 12000);
    CHECK (synth.getVoiceCount() == 3);

    synth.noteOff (60);
    synth.noteOff (64);
    synth.noteOff (67);
    render (synth, out, 12000, 48000);

    REQUIRE (out.finite());
    CHECK (out.rms (2000, 12000) > 0.01);
    CHECK (out.rms (44000, 48000) < 1.0e-5);
    CHECK (synth.getVoiceCount() == 0);
}

TEST_CASE ("Wavetable: mono and legato keep one voice; polyphony is a ceiling", "[wavetable]")
{
    Synth synth;
    synth.prepare (fs);
    const auto table = getFactoryTable (0);
    synth.setTables (table.get(), nullptr);
    auto settings = sawSettings();
    settings.polyphony = 1;
    settings.legato = true;
    settings.glide = 0.05f;
    synth.setSettings (settings);

    Stereo out (24000);
    synth.noteOn (48, 1.0f);
    render (synth, out, 0, 4000);
    synth.noteOn (55, 1.0f);
    render (synth, out, 4000, 8000);
    CHECK (synth.getVoiceCount() == 1);

    // Letting go of the top note goes back to the one still held.
    synth.noteOff (55);
    render (synth, out, 8000, 12000);
    CHECK (synth.getVoiceCount() == 1);
    CHECK (out.rms (10000, 12000) > 0.01);

    settings.polyphony = 4;
    settings.legato = false;
    synth.setSettings (settings);
    synth.allNotesOff();

    for (int n = 0; n < 8; ++n)
        synth.noteOn (48 + n, 1.0f);

    render (synth, out, 12000, 24000);   // the stolen ones fade out within it
    CHECK (synth.getVoiceCount() == 4);
}

// Every order and the pedal are tried on the Rust port (carve-core's
// wavetable/engine.rs).
TEST_CASE ("Wavetable: a note let go after Polyphony was turned does not come back", "[wavetable]")
{
    Synth synth;
    synth.prepare (fs);
    const auto table = getFactoryTable (0);
    synth.setTables (table.get(), nullptr);
    auto mono = sawSettings(), poly = sawSettings();
    mono.polyphony = 1;
    poly.polyphony = 8;
    Stereo out (48000);

    SECTION ("held in mono, let go in poly, and mono again")
    {
        synth.setSettings (mono);
        synth.noteOn (48, 1.0f);
        synth.noteOn (55, 1.0f);
        render (synth, out, 0, 4000);
        synth.setSettings (poly);
        synth.noteOff (48);
        synth.noteOff (55);
        render (synth, out, 4000, 24000);
        CHECK (synth.getVoiceCount() == 0);

        synth.setSettings (mono);
        synth.noteOn (60, 1.0f);
        render (synth, out, 24000, 28000);
        synth.noteOff (60);
        render (synth, out, 28000, 48000);
        CHECK (synth.getVoiceCount() == 0);
    }

    SECTION ("a chord turned mono keeps its newest note, and goes back to the rest")
    {
        synth.setSettings (poly);
        for (int note : { 48, 52, 55 })
            synth.noteOn (note, 1.0f);
        render (synth, out, 0, 4000);
        synth.setSettings (mono);
        render (synth, out, 4000, 24000);
        CHECK (synth.getVoiceCount() == 1);

        synth.noteOff (55);
        synth.noteOff (48);
        render (synth, out, 24000, 28000);
        CHECK (synth.getVoiceCount() == 1);
        synth.noteOff (52);
        render (synth, out, 28000, 48000);
        CHECK (synth.getVoiceCount() == 0);
    }
}

TEST_CASE ("Wavetable: imported audio comes apart into its cycles", "[wavetable]")
{
    // WaveEdit's layout: 64 cycles of 256.
    std::vector<float> bank (64 * 256);

    for (int f = 0; f < 64; ++f)
        for (int i = 0; i < 256; ++i)
            bank[(size_t) (f * 256 + i)] = (float) std::sin (2.0 * juce::MathConstants<double>::pi * i / 256.0 * (1 + f % 3));

    CHECK (framesFromAudio (bank.data(), (int) bank.size()).size() == (size_t) 64 * frameSize);

    // Serum's: cycles of 2048 that do not join up at 256.
    std::vector<float> serum (8 * 2048);

    for (int f = 0; f < 8; ++f)
        for (int i = 0; i < 2048; ++i)
            serum[(size_t) (f * 2048 + i)] = 2.0f * (float) i / 2048.0f - 1.0f + 0.1f * (float) f;

    CHECK (framesFromAudio (serum.data(), (int) serum.size()).size() == (size_t) 8 * frameSize);

    // An AKWF single cycle of 600 samples: one frame, the same shape.
    std::vector<float> cycle (600);

    for (int i = 0; i < 600; ++i)
        cycle[(size_t) i] = (float) std::sin (2.0 * juce::MathConstants<double>::pi * i / 600.0);

    const auto frames = framesFromAudio (cycle.data(), (int) cycle.size());
    REQUIRE (frames.size() == (size_t) frameSize);
    CHECK (std::abs (frames[(size_t) frameSize / 4] - 1.0f) < 1.0e-3f);
}

TEST_CASE ("Wavetable: what a thick patch costs", "[wavetable][!benchmark]")
{
    Synth synth;
    synth.prepare (fs);
    const auto a = getFactoryTable (0), b = getFactoryTable (14);
    synth.setTables (a.get(), b.get());

    auto settings = sawSettings();
    settings.osc[0].voices = 7;
    settings.osc[1].on = true;
    settings.osc[1].voices = 7;
    settings.osc[1].warp = Warp::fm;
    settings.osc[1].warpAmount = 0.3f;
    settings.subOn = true;
    settings.filter = FilterType::lp24;
    settings.cutoff = 2000.0f;
    settings.mod[0] = { srcLfo1, dstAPosition, 0.3f };
    settings.mod[1] = { srcEnv2, dstCutoff, 0.4f };
    synth.setSettings (settings);

    for (int n : { 48, 52, 55, 59, 60, 64, 67, 71 })
        synth.noteOn (n, 0.9f);

    Stereo out (96000);
    const auto started = std::chrono::steady_clock::now();
    render (synth, out, 0, (int) out.l.size());
    const auto seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count();
    const auto percent = 100.0 * seconds / (out.l.size() / fs);

    // 8 notes x 2 oscillators x 7 unison: 112 table readers.
    WARN ("8 notes x 2 osc x 7 unison: " << percent << "% of one core in real time");
    CHECK (out.finite());
    CHECK (percent < 60.0);   // a Debug build; Release is several times faster
}

//==============================================================================
// The kernel around the synth (WavetableParams.h, WavetableEngine.h): what the
// plugin, the dev hosts and the renderer all read the state through.

TEST_CASE ("Wavetable: an empty state reads as the defaults", "[wavetable]")
{
    const juce::ValueTree empty ("PLUGIN");
    const auto values = readParamValues (empty);
    const auto defaults = getDefaultParamValues();

    for (int p = 0; p < numParams; ++p)
    {
        INFO (getParamDef ((Param) p).id);
        CHECK (values[(size_t) p] == defaults[(size_t) p]);
        CHECK (defaults[(size_t) p] >= getParamDef ((Param) p).minimum);
        CHECK (defaults[(size_t) p] <= getParamDef ((Param) p).maximum);
    }

    const auto choices = readChoices (empty);
    const Choices fallback;
    CHECK (choices.oscOn == fallback.oscOn);
    CHECK (choices.table == fallback.table);
    CHECK (choices.polyphony == fallback.polyphony);
    CHECK (choices.subOctave == fallback.subOctave);

    // What the editor and a fresh plugin show: A on, B off.
    CHECK (choices.oscOn[0]);
    CHECK (! choices.oscOn[1]);
}

TEST_CASE ("Wavetable: the state's values reach the synth's settings", "[wavetable]")
{
    juce::ValueTree state ("PLUGIN");
    state.setProperty (getParamDef (cutoff).id, 640.0f, nullptr);
    state.setProperty (getParamDef (oscParam (1, aSemitones)).id, 6.6f, nullptr);
    state.setProperty (ids::filterType, 2, nullptr);
    state.setProperty (ids::oscVoices (0), 99, nullptr);
    state.setProperty (ids::lfoSync (0), 5, nullptr);   // 1/4

    const auto s = makeSettings (readParamValues (state), readChoices (state), 150.0);
    CHECK (s.cutoff == 640.0f);
    CHECK (s.osc[1].semitones == 7.0f);                 // whole semitones
    CHECK (s.filter == FilterType::lp24);
    CHECK (s.osc[0].voices == maxUnison);               // held to the range
    CHECK (s.lfo[0].rateHz == Catch::Approx (2.5f));    // a quarter note at 150 bpm
}

TEST_CASE ("Wavetable: the engine holds notes under the sustain pedal", "[wavetable]")
{
    Engine engine;
    engine.prepare (fs);
    const auto table = getFactoryTable (0);
    engine.setTables (table.get(), nullptr);

    auto settings = sawSettings();
    settings.amp.release = 0.01f;
    engine.setSettings (settings);

    std::vector<float> l (4800), r (4800);
    auto block = [&] { engine.render (l.data(), r.data(), (int) l.size()); };

    engine.handle (juce::MidiMessage::controllerEvent (1, 64, 127));
    engine.handle (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    engine.handle (juce::MidiMessage::noteOff (1, 60));
    block();
    block();
    CHECK (engine.getVoiceCount() == 1);    // let go of, but the pedal is down

    engine.handle (juce::MidiMessage::controllerEvent (1, 64, 0));
    block();
    block();
    CHECK (engine.getVoiceCount() == 0);
}

TEST_CASE ("Wavetable: the engine writes its block, mono as the two sides mixed", "[wavetable]")
{
    auto run = [] (bool stereo)
    {
        Engine engine;
        engine.prepare (fs);
        const auto table = getFactoryTable (0);
        engine.setTables (table.get(), nullptr);
        engine.setSettings (sawSettings());

        // Garbage in the buffer: render writes, it does not add.
        std::vector<float> l (2000, 7.0f), r (2000, 7.0f);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 57, (juce::uint8) 100), 500);
        engine.render (l.data(), stereo ? r.data() : nullptr, (int) l.size(), midi);
        return std::make_pair (l, r);
    };

    const auto [sl, sr] = run (true);
    const auto [ml, unused] = run (false);

    for (int i = 0; i < 500; ++i)
        REQUIRE (sl[(size_t) i] == 0.0f);   // nothing before the note

    double worst = 0.0;

    for (size_t i = 0; i < sl.size(); ++i)
        worst = std::max (worst, (double) std::abs (ml[i] - 0.5f * (sl[i] + sr[i])));

    CHECK (worst < 1.0e-6);
}

#include "kernels/wavetable/RustWavetableEngine.h"

// With carve-core playing, the editor draws views of its tables instead of
// tables of its own: they must show what the C++ table would, and keep
// carve-core's table alive by themselves. Not bit for bit: the C++ recipes
// are built with FMA contraction here and carve-core's are not, which moves
// the last bits (carve-core matches a -ffp-contract=off build exactly).
TEST_CASE ("Wavetable: views of carve-core's tables show the C++ tables' frames", "[wavetable]")
{
    for (int i = 0; i < getNumFactoryTables(); ++i)
    {
        juce::ValueTree state ("PLUGIN");
        state.setProperty (ids::oscTable (0), i, nullptr);

        auto view = rust::loadTable (state, 0).view;   // the Rust table is held by the view alone
        const auto cpp = getFactoryTable (i);

        INFO (cpp->name);
        REQUIRE (view != nullptr);
        CHECK (view->name == cpp->name);
        REQUIRE (view->numFrames == cpp->numFrames);
        CHECK (! view->canPlay());
        float worst = 0.0f;

        for (size_t k = 0; k < cpp->raw.size(); ++k)
            worst = std::max (worst, std::abs (view->raw[k] - cpp->raw[k]));

        CHECK (worst < 1.0e-4f);   // -80 dB: nothing a drawing can show
    }
}

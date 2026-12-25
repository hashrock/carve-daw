// The modelled singer: the app's plans (src/voice/VocalScore) sung by
// carve-core's voice (plugins::VocalModelEngine), put to the main checks of
// the web-voice prototype's tools/selftest.mjs. The folds have to
// start by themselves and land on the pitch, a voiceless stop has to close to
// silence, the voice has to stop when the song does, and nothing may blow up.
// Offline and deterministic (the noise is a seeded xorshift), so here rather
// than through the engine.

#include <cmath>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "TestDictionary.h"
#include "plugins/VocalModelEngine.h"
#include "voice/VocalModel.h"
#include "voice/VocalScore.h"

using namespace carve::voice::vocal;

namespace
{
    constexpr double fs = 48000.0;
    constexpr double start = 0.8;   // where the score starts, as in the selftest

    double power (const std::vector<float>& x, double t0, double t1)
    {
        const auto a = (size_t) std::lround (t0 * fs), b = (size_t) std::lround (t1 * fs);
        double s = 0;

        for (size_t i = a; i < b && i < x.size(); ++i)
            s += (double) x[i] * (double) x[i];

        return s / (double) (b - a);
    }

    double dB (double p)  { return 10.0 * std::log10 (p + 1.0e-30); }

    int noteNumber (const std::string& s)
    {
        static const int semi[] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
        size_t i = 1;
        int accidental = 0;

        if (s[i] == '#') { accidental = 1; ++i; }
        else if (s[i] == 'b') { accidental = -1; ++i; }

        return semi[s[0] - 'A'] + accidental + 12 * (std::stoi (s.substr (i)) + 1);
    }

    // The prototype's score text: "lyric:note:beats", r:beats for a rest.
    std::vector<SungNote> parseScore (const std::string& text, double bpm, double& lengthSec)
    {
        std::vector<SungNote> notes;
        std::istringstream in (text);
        std::string token;
        double beat = 0;
        const double beatSec = 60 / bpm;

        while (in >> token)
        {
            std::vector<std::string> parts;
            std::istringstream ts (token);

            for (std::string p; std::getline (ts, p, ':');)
                parts.push_back (p);

            if (parts[0] == "r")
            {
                beat += std::stod (parts[1]);
                continue;
            }

            const auto beats = std::stod (parts[2]);
            const auto moras = parseLyrics (parts[0]);
            const double len = beats * beatSec;

            for (size_t i = 0; i < moras.size(); ++i)
            {
                SungNote n;
                n.t = beat * beatSec + (double) i * len / (double) moras.size();
                n.dur = len / (double) moras.size();
                n.midi = noteNumber (parts[1]);
                n.mora = moras[i];
                notes.push_back (n);
            }

            beat += beats;
        }

        lengthSec = beat * beatSec;
        return notes;
    }

    // The voice, dry and mono, with the body moved directly as the
    // prototype's selftest does.
    struct Voice : carve::plugins::VocalModelEngine
    {
        explicit Voice (const Options& options = {}) : VocalModelEngine (fs, options) {}

        void process (float* out, int n)  { render (out, nullptr, n, 0.0f); }

        void add (Event::Kind kind, int target, double value, double duration)
        {
            Event e;
            e.t = time();
            e.kind = kind;
            e.target = (std::uint8_t) target;
            e.value = value;
            e.duration = duration;
            schedule (&e, 1);
        }

        void hold (Vowel v, char name, int midi)
        {
            add (Event::vowel, v, midi, 0.01);
            add (Event::ramp, pitch, midi, 0.0);
            add (Event::ramp, ps, pressureFor (midi, name, getCenter()), 0.07);
        }
    };

    double hertz (int midi)  { return 440.0 * std::exp2 ((midi - 69) / 12.0); }

    struct Sung
    {
        std::vector<float> out;
        std::vector<bool> voiced;           // every 5ms
        std::vector<bool> hissing;          // every 5ms: noise loud at the top, which no vowel is
    };

    // Whether a stretch is mostly its top octaves: a differentiated noise is
    // as loud as the noise, a differentiated vowel much quieter (measured
    // here: a vowel up to 0.10 of it, a し 0.21 and more).
    bool hisses (const std::vector<float>& x, size_t from, size_t to)
    {
        double whole = 0, top = 0;

        for (size_t i = std::max (from, (size_t) 1); i < to; ++i)
        {
            whole += (double) x[i] * x[i];
            top += ((double) x[i] - x[i - 1]) * ((double) x[i] - x[i - 1]);
        }

        return whole / (double) (to - from) > 1.0e-6 && top > 0.15 * whole;
    }

    Sung sing (const std::string& score, double bpm = 60, Options options = {})
    {
        options.vibrato = 0;
        options.drift = 0;
        Voice synth (options);
        double length = 0;
        const auto notes = parseScore (score, bpm, length);
        const auto events = planScore (notes, start, synth.getCenter());
        synth.schedule (events.data(), (int) events.size());

        Sung result;
        result.out.resize ((size_t) std::lround ((length + start + 0.9) * fs));
        const size_t hop = (size_t) std::lround (fs * 0.005);

        for (size_t i = 0; i < result.out.size(); i += hop)
        {
            synth.process (result.out.data() + i, (int) std::min (hop, result.out.size() - i));
            result.voiced.push_back (synth.isVoiced());
            result.hissing.push_back (hisses (result.out, i, std::min (i + hop, result.out.size())));
        }

        return result;
    }

    // A vowel held at a pitch with the pressure the singer would use; the
    // pitch error in cents, or 999 if the folds never started. The pitch is
    // read off one period, so the periods' jitter and shimmer are off (their
    // amount is checked on its own).
    double heldVowelCents (Options options, Vowel v, int midi, double* levelDb = nullptr)
    {
        options.drift = 0;
        options.vibrato = 0;
        options.jitter = 0;
        options.shimmer = 0;
        Voice synth (options);
        static const char names[] = { 'a', 'i', 'u', 'e', 'o' };
        synth.hold (v, names[v], midi);
        std::vector<float> out ((size_t) (fs * 0.9));
        synth.process (out.data(), (int) out.size());

        if (levelDb != nullptr)
            *levelDb = dB (power (out, 0.6, 0.9));

        return synth.isVoiced() ? std::abs (1200.0 * std::log2 (synth.getMeasuredHz() / hertz (midi))) : 999.0;
    }

    std::string read (const std::string& lyric)
    {
        static const char* names[] = { "", "k", "g", "t", "d", "p", "b", "s", "z", "sh", "hy", "f", "h", "ch", "ts",
                                       "j", "m", "n", "ny", "r", "y", "w" };
        std::string out;

        for (const auto& m : parseLyrics (lyric))
        {
            if (! out.empty())
                out += ' ';

            out += names[(int) m.c];
            out += m.pal ? "y" : "";
            out += m.v;
        }

        return out;
    }
}

TEST_CASE ("kana, katakana and romaji read as the prototype reads them", "[voice]")
{
    CHECK (read ("\xe3\x81\x8d\xe3\x82\x83\xe3\x81\x97\xe3\x82\x85\xe3\x81\xa1\xe3\x82\x87") == "kya shu cho");   // きゃしゅちょ
    CHECK (read ("\xe3\x81\x8c\xe3\x81\xa3\xe3\x81\x93\xe3\x81\x86") == "ga Q ko u");                           // がっこう
    CHECK (read ("\xe3\x81\x97\xe3\x82\x93\xe3\x81\xb6\xe3\x82\x93") == "shi N bu N");                          // しんぶん
    CHECK (read ("\xe3\x81\xb5\xe3\x81\x81\xe3\x81\xa6\xe3\x81\x83") == "fa ti");                               // ふぁてぃ
    CHECK (read ("\xe3\x82\xb5\xe3\x82\xaf\xe3\x83\xa9") == "sa ku ra");                                        // サクラ
    CHECK (read ("\xe3\x81\xb2\xe3\x83\xbc\xe3\x82\x8d\xe3\x83\xbc") == "hyi - ro -");                          // ひーろー
    CHECK (read ("\xe3\x81\x98\xe3\x82\x83 \xe3\x81\xab\xe3\x82\x85") == "ja nyu");                              // じゃ にゅ
    CHECK (read ("ka sa") == "ka sa");
    CHECK (read ("\xef\xbd\x8b\xef\xbd\x81") == "ka");                                                          // full-width ｋａ
    CHECK (read ("?!") == "");
}

TEST_CASE ("the five vowels start by themselves and sing in tune", "[voice]")
{
    for (int preset = 0; preset < numVowelPresets; ++preset)
    {
        Options options;
        options.vowelPreset = preset;
        double worst = 0;

        for (int v = 0; v < 5; ++v)
            for (int midi = 55; midi <= 77; midi += 3)   // G3 to E5, across the comfortable range
            {
                double level = 0;
                const auto cents = heldVowelCents (options, (Vowel) v, midi, &level);
                INFO ("preset " << preset << " vowel " << v << " midi " << midi << ": " << cents << " cents, " << level << " dB");
                CHECK (cents < 10.0);
                CHECK (level > -32.0);
                worst = std::max (worst, cents);
            }

        INFO ("worst " << worst << " cents");
        CHECK (worst < 10.0);
    }
}

TEST_CASE ("every character sings its range", "[voice]")
{
    for (int c = 0; c < numCharacters; ++c)
    {
        const auto& character = getCharacter (c);
        const int bottom = std::string (character.key) == "anime" ? 58 : 55;
        const int top = std::string (character.key) == "mature" ? 76 : 77;

        for (int v = 0; v < 5; ++v)
            for (int midi : { bottom, (bottom + top) / 2, top })
            {
                INFO (character.name << " vowel " << v << " midi " << midi);
                CHECK (heldVowelCents (character.toOptions(), (Vowel) v, midi) < 15.0);
            }
    }
}

TEST_CASE ("jitter shakes the periods by about the knob's percent, and leaves the pitch alone", "[voice]")
{
    auto options = getCharacter (defaultCharacter).toOptions();
    options.drift = 0;
    options.vibrato = 0;
    options.jitter = 0.8;
    Voice synth (options);
    synth.hold (va, 'a', 69);

    std::vector<double> periods;
    double last = 0;
    float y = 0;

    for (int i = 0; i < (int) (fs * 1.5); ++i)
    {
        synth.process (&y, 1);

        if (synth.getMeasuredHz() < last || synth.getMeasuredHz() > last)
        {
            last = synth.getMeasuredHz();

            if (i > (int) (fs * 0.5))
                periods.push_back (1 / last);
        }
    }

    double diff = 0, mean = 0;

    for (size_t i = 1; i < periods.size(); ++i)
        diff += std::abs (periods[i] - periods[i - 1]);

    for (auto p : periods)
        mean += p;

    mean /= (double) periods.size();
    const double jitter = diff / (double) (periods.size() - 1) / mean * 100, off = 1200 * std::log2 (1 / mean / 440);
    INFO ("jitter " << jitter << "%, mean pitch " << off << " cents, " << periods.size() << " periods, voiced " << synth.isVoiced() << ", " << synth.getMeasuredHz() << " Hz");
    CHECK (jitter > 0.8 * 0.5);
    CHECK (jitter < 0.8 * 1.6);
    CHECK (std::abs (off) < 8.0);
}

TEST_CASE ("a song sings through without blowing up, and stops when it ends", "[voice]")
{
    const std::string sakura = "\xe3\x81\x95:A4:1 \xe3\x81\x8f:A4:1 \xe3\x82\x89:B4:2 "      // さくら
                               "\xe3\x82\x84:A4:1 \xe3\x82\x88:B4:1 \xe3\x81\x84:C5:1 \xe3\x81\xae:B4:1 "   // やよいの
                               "\xe3\x81\x9d:A4:1 \xe3\x82\x89:B4:0.5 \xe3\x83\xbc:A4:0.5 \xe3\x81\xaf:F4:2";   // そらーは

    // The synth's neutral defaults (what the selftest sings the demos with),
    // and some characters. The output's soft clipper ends at 1; the neutral
    // voice stays clear of it, a bright character (Bell) can touch it.
    for (int c = -1; c < numCharacters; c += 3)
    {
        const auto options = c < 0 ? Options {} : getCharacter (c).toOptions();
        const auto sung = sing (sakura, 76, options);
        double peak = 0;
        bool finite = true;

        for (auto s : sung.out)
        {
            finite = finite && std::isfinite (s);
            peak = std::max (peak, (double) std::abs (s));
        }

        const auto end = (double) sung.out.size() / fs;
        INFO ((c < 0 ? "neutral" : getCharacter (c).name) << ": peak " << peak << ", tail " << dB (power (sung.out, end - 0.1, end - 0.01)) << " dB");
        CHECK (finite);
        CHECK (peak < (c < 0 ? 0.98 : 1.0));
        CHECK (peak > 0.05);
        CHECK (dB (power (sung.out, end - 0.1, end - 0.01)) < -50.0);

        // Voiced through most of it: every note's vowel sounds.
        size_t voiced = 0;
        const auto first = (size_t) (start / 0.005), last = (size_t) ((end - 0.9) / 0.005);

        for (size_t i = first; i < last && i < sung.voiced.size(); ++i)
            voiced += sung.voiced[i] ? 1 : 0;

        CHECK ((double) voiced / (double) (last - first) > 0.6);
    }
}

TEST_CASE ("a voiceless stop closes to silence, a nasal hums, a fricative hisses", "[voice]")
{
    // "あ, then the consonant": the stretch before the second vowel.
    auto consonant = [] (const std::string& kana, double& low, double& middle)
    {
        const auto sung = sing ("\xe3\x81\x82:A4:1 " + kana + ":A4:1");
        const auto vowel = power (sung.out, start + 0.4, start + 0.7);
        const double t = start + 1;
        low = 1.0e30;

        for (double s = t - 0.16; s < t - 0.005; s += 0.005)
            low = std::min (low, power (sung.out, s, s + 0.01));

        middle = dB (power (sung.out, t - 0.08, t - 0.06) / vowel);
        low = dB (low / vowel);
        return sung;
    };

    double low = 0, middle = 0;

    for (const auto* kana : { "\xe3\x81\x8b", "\xe3\x81\x9f", "\xe3\x81\xb1" })   // か た ぱ
    {
        consonant (kana, low, middle);
        INFO (kana << ": closure " << low << " dB");
        CHECK (low < -25.0);
    }

    consonant ("\xe3\x81\x82", low, middle);   // あ あ: no gap
    CHECK (low > -16.0);

    for (const auto* kana : { "\xe3\x81\xaa", "\xe3\x81\xbe" })   // な ま
    {
        consonant (kana, low, middle);
        INFO (kana << ": " << low << " dB at its quietest");
        CHECK (low > -30.0);
        CHECK (low < -2.0);
    }

    const auto sa = consonant ("\xe3\x81\x95", low, middle);   // さ
    int hissing = 0;

    for (size_t i = (size_t) ((start + 0.8) / 0.005); i < (size_t) ((start + 1.0) / 0.005); ++i)
        hissing += sa.hissing[i] ? 1 : 0;

    INFO ("hisses for " << hissing * 5 << " ms");
    CHECK (hissing > 6);
}

TEST_CASE ("a small tsu lengthens the fricative after it", "[voice]")
{
    auto fricativeMs = [] (const std::string& score)
    {
        const auto sung = sing (score, 120);
        int ms = 0;
        bool started = false;

        for (size_t i = 0; i < sung.hissing.size(); ++i)
        {
            const double t = (double) (i + 1) * 0.005;
            started = started || sung.voiced[i];

            if (started && t <= start + 1.6 && sung.hissing[i])
                ms += 5;
        }

        return ms;
    };

    const auto issho = fricativeMs ("\xe3\x81\x84:A4:1 \xe3\x81\xa3:A4:1 \xe3\x81\x97\xe3\x82\x87:A4:1");   // い っ しょ
    const auto isho = fricativeMs ("\xe3\x81\x84:A4:1 \xe3\x81\x97\xe3\x82\x87:A4:1");                      // い しょ
    INFO ("issho " << issho << "ms, isho " << isho << "ms");
    CHECK (issho > isho + 250);
}

TEST_CASE ("a held key sings, and letting go of it stops the voice", "[voice]")
{
    Voice synth (getCharacter (defaultCharacter).toOptions());
    PlanState state;
    EventList events;

    SungNote key;
    key.t = 0.1;
    key.dur = 1;
    key.midi = 69;
    key.open = true;
    planNote (key, nullptr, nullptr, state, synth.getCenter(), events);
    synth.schedule (events.events, events.size);

    std::vector<float> held ((size_t) (fs * 1.0));
    synth.process (held.data(), (int) held.size());
    REQUIRE (synth.isVoiced());
    CHECK (std::abs (1200.0 * std::log2 (synth.getMeasuredHz() / 440.0)) < 60.0);   // vibrato and drift on

    events.size = 0;
    planRelease (synth.time() + 0.12, 0.6, 9, state, events);
    synth.schedule (events.events, events.size);

    std::vector<float> after ((size_t) (fs * 1.5));
    synth.process (after.data(), (int) after.size());
    CHECK_FALSE (synth.isVoiced());
    CHECK (dB (power (after, 1.3, 1.5)) < -50.0);
}

TEST_CASE ("silence stops a song part way through", "[voice]")
{
    Voice synth;
    double length = 0;
    const auto notes = parseScore ("\xe3\x81\x82:A4:4", 60, length);
    const auto events = planScore (notes, 0.2, synth.getCenter());
    synth.schedule (events.data(), (int) events.size());

    std::vector<float> out ((size_t) (fs * 1.5));
    synth.process (out.data(), (int) out.size());
    REQUIRE (synth.isVoiced());

    synth.silence();
    synth.process (out.data(), (int) out.size());
    CHECK_FALSE (synth.isVoiced());
    CHECK (dB (power (out, 1.0, 1.5)) < -50.0);
}

TEST_CASE ("the voice carries through a voiced consonant into the next note", "[voice]")
{
    // あ then the consonant, as above: how quiet the stretch between the two
    // vowels gets. A voiced stop and じ used to fall as silent as a voiceless
    // stop's closure -- every note of a line like だんだん cut off from the
    // next. (ら is left out: its flick was tuned by ear in the prototype's
    // phoneme lab to shut, a brief break being part of its sound.)
    auto quietest = [] (const std::string& kana)
    {
        const auto sung = sing ("\xe3\x81\x82:A4:1 " + kana + ":A4:1");
        const auto vowel = power (sung.out, start + 0.4, start + 0.7);
        const double t = start + 1;
        double low = 1.0e30;

        for (double s = t - 0.2; s < t - 0.005; s += 0.005)
            low = std::min (low, power (sung.out, s, s + 0.01));

        return dB (low / vowel);
    };

    for (const auto* kana : { "\xe3\x81\x8c", "\xe3\x81\xa0", "\xe3\x81\xb0",     // が だ ば
                              "\xe3\x81\x98" })                                       // じ
    {
        const auto low = quietest (kana);
        INFO (kana << ": " << low << " dB at its quietest");
        CHECK (low > -25.0);
    }

    // ...while a voiceless one still stops it.
    CHECK (quietest ("\xe3\x81\x8b") < -25.0);   // か
}

TEST_CASE ("a part is planned a note at a time, unreadable lyrics silent", "[voice]")
{
    std::vector<PartNote> part (3);
    part[0] = { 1.0, 0.5, 69, 100, "\xe3\x81\x95" };   // さ
    part[1] = { 1.5, 0.5, 71, 100, "?" };
    part[2] = { 2.0, 1.0, 72, 100, "" };               // the default lyric

    const auto planned = planPart (part, centerFor (0.75), 1.0);
    REQUIRE (planned.size() == 3);
    CHECK_FALSE (planned[0].empty());
    CHECK (planned[1].empty());
    CHECK_FALSE (planned[2].empty());

    // Every movement of the first note's consonant comes before its beat; a
    // phrase opens with a breath in, well ahead of it.
    double earliest = 1.0e9;

    for (const auto& e : planned[0])
        earliest = std::min (earliest, e.t);

    CHECK (earliest < 1.0 - 0.4);
    CHECK (earliest > 1.0 - 0.8);
}

TEST_CASE ("speed quickens the move into a note and leaves the rest of it alone", "[voice]")
{
    // あ, then さ: the second note's consonant digs into the first.
    std::vector<PartNote> part (2);
    part[0] = { 1.0, 1.0, 69, 100, "\xe3\x81\x82" };
    part[1] = { 2.0, 1.5, 72, 100, "\xe3\x81\x95" };

    const auto center = centerFor (0.75);
    const auto normal = planPart (part, center, 1.0);
    const auto fast = planPart (part, center, 1.0, 2.0);
    const auto slow = planPart (part, center, 1.0, 0.5);

    REQUIRE (planPart (part, center, 1.0, 1.0).size() == normal.size());

    auto earliest = [] (const std::vector<Event>& events)
    {
        double t = 1.0e9;

        for (const auto& e : events)
            t = std::min (t, e.t);

        return t;
    };

    auto latest = [] (const std::vector<Event>& events)
    {
        double t = -1.0e9;

        for (const auto& e : events)
            t = std::max (t, e.t + e.duration);

        return t;
    };

    const double lead = 2.0 - earliest (normal[1]);
    CHECK (lead > 0.1);
    CHECK (std::abs ((2.0 - earliest (fast[1])) - lead / 2) < 1.0e-12);    // twice as quick
    CHECK (2.0 - earliest (slow[1]) > lead * 1.5);   // slower, still within the note before
    CHECK (2.0 - earliest (slow[1]) <= 0.6 + 1.0e-9);

    // The swell, the vibrato and the end of the phrase are the note's own.
    CHECK (latest (fast[1]) == latest (normal[1]));
    CHECK (fast[1].size() == normal[1].size());
}

//==============================================================================
// English (Modelled Voice (EN)): words through the pronouncing dictionary, a
// syllable per vowel, clusters and final consonants, "+" carrying a word on.

namespace
{
    using carve::tests::useTestDictionary;
}

TEST_CASE ("English lyrics read as syllables, from words or ARPAbet", "[voice]")
{
    useTestDictionary();

    const auto hello = parseEnglish ("hello");
    REQUIRE (hello.size() == 2);
    CHECK (hello[0].c == Cons::h);
    CHECK (hello[0].v == enVowelChar (vAX));   // a weak AH is the reduced vowel
    CHECK (hello[0].stress == 0);
    CHECK (hello[1].c == Cons::l);
    CHECK (hello[1].v == enVowelChar (vOWs));
    CHECK (hello[1].v2 == enVowelChar (vUH));  // ou glides

    const auto friends = parseEnglish ("[friends]");
    REQUIRE (friends.size() == 1);
    CHECK (friends[0].nPre == 1);
    CHECK (friends[0].pre[0] == Cons::f);
    CHECK (friends[0].c == Cons::rr);
    CHECK (friends[0].nCoda == 3);              // n d z

    CHECK (parseEnglish ("my friends").size() == 2);
    CHECK (parseEnglish ("s.t.aa1.r")[0].nPre == 1);
    CHECK (parseEnglish ("+")[0].cont);
    CHECK (parseEnglish ("xyzzy").empty());     // not in the dictionary, and not ARPAbet
}

TEST_CASE ("an English part sings through, a word shared out over + notes", "[voice]")
{
    useTestDictionary();

    // twin-kle twin-kle lit-tle star / hel-lo my friends
    const char* lyrics[] = { "twinkle", "+", "twinkle", "+", "little", "+", "star", "hello", "+", "my", "friends" };
    const int pitches[] = { 60, 60, 67, 67, 69, 69, 67, 64, 67, 69, 67 };
    std::vector<PartNote> part;
    double t = 0.5;

    for (size_t i = 0; i < std::size (lyrics); ++i)
    {
        const double len = i == 6 ? 1.2 : 0.6;
        part.push_back ({ t, len, pitches[i], 100, lyrics[i] });
        t += len;
    }

    const auto options = getCharacter (defaultCharacter).toOptions();
    Voice synth (options);
    const auto planned = planPart (part, synth.getCenter(), 1.0, 1.0, true);
    REQUIRE (planned.size() == part.size());

    for (size_t i = 0; i < planned.size(); ++i)
    {
        INFO ("note " << i << " (" << lyrics[i] << ")");
        CHECK (! planned[i].empty());   // every note, + included, has its syllable
    }

    std::vector<Event> all;

    for (const auto& e : planned)
        all.insert (all.end(), e.begin(), e.end());

    std::stable_sort (all.begin(), all.end(), [] (const Event& a, const Event& b) { return a.t < b.t; });
    synth.schedule (all.data(), (int) all.size());

    std::vector<float> out ((size_t) ((t + 1.0) * fs));
    std::vector<bool> voiced;
    const size_t hop = (size_t) (fs * 0.005);

    for (size_t i = 0; i < out.size(); i += hop)
    {
        synth.process (out.data() + i, (int) std::min (hop, out.size() - i));
        voiced.push_back (synth.isVoiced());
    }

    bool finite = true;
    double peak = 0;

    for (auto s : out)
    {
        finite = finite && std::isfinite (s);
        peak = std::max (peak, (double) std::abs (s));
    }

    CHECK (finite);
    CHECK (peak > 0.05);
    CHECK (peak < 1.0);

    // Each note's vowel sounds: voiced at its middle.
    for (size_t i = 0; i < part.size(); ++i)
    {
        const auto at = (size_t) ((part[i].start + part[i].length * 0.5) / 0.005);
        INFO ("note " << i << " (" << lyrics[i] << ") voiced at its middle");
        CHECK (voiced[at]);
    }

    // ...and it stops at the end.
    CHECK (dB (power (out, t + 0.6, t + 0.95)) < -50.0);
}

TEST_CASE ("English: +~ holds the vowel before, as the UTAU singer's does", "[voice]")
{
    useTestDictionary();

    CHECK (parseEnglish ("+~").size() == 1);
    CHECK (parseEnglish ("+~")[0].cont);

    // hello + +~: hel, lo, and lo's vowel held on (nothing new sung on it).
    const std::vector<PartNote> part { { 0.5, 0.4, 60, 100, "hello" }, { 0.9, 0.4, 62, 100, "+" }, { 1.3, 0.6, 64, 100, "+~" } };
    const auto spans = describePart (part, 60.0, 1.0, 1.0, true);
    REQUIRE (spans.size() == 3);

    auto names = [] (const std::vector<PhoneSpan>& s)
    {
        std::string out;

        for (const auto& p : s)
            out += (out.empty() ? "" : " ") + phoneName (p, true) + (p.kind == PhoneSpan::Kind::held ? "~" : "");

        return out;
    };

    CHECK (names (spans[0]) == "hh ax");
    CHECK (names (spans[1]) == "l ow");
    CHECK (names (spans[2]) == "ow~");

    const auto planned = planPart (part, 60.0, 1.0, 1.0, true);
    CHECK (! planned[2].empty());

    // A "+~" with no word before it sings nothing.
    CHECK (planPart ({ { 0.5, 0.4, 60, 100, "+~" } }, 60.0, 1.0, 1.0, true)[0].empty());
}

TEST_CASE ("English: ARPAbet beyond the dictionary's sings as the nearest the body has", "[voice]")
{
    useTestDictionary();

    // el: the reduced vowel and an l.
    const auto bottle = parseEnglish ("b.aa1.dx.el");
    REQUIRE (bottle.size() == 2);
    CHECK (bottle[1].c == Cons::fl);                 // dx, the flap
    CHECK (bottle[1].v == enVowelChar (vAX));
    CHECK (bottle[1].stress == 0);
    REQUIRE (bottle[1].nCoda == 1);
    CHECK (bottle[1].coda[0] == Cons::l);

    CHECK (parseEnglish ("[b axr]")[0].v == enVowelChar (vER));
    CHECK (parseEnglish ("[q aa]").size() == 1);     // the glottal stop is let go of
    CHECK (parseEnglish ("[q aa]")[0].c == Cons::none);
}

TEST_CASE ("English: each sound described where the singer puts it", "[voice]")
{
    useTestDictionary();

    // star, a breath, then friends: consonants ahead of the beat, the vowel
    // on it, the final consonants at the end of the note.
    const std::vector<PartNote> part { { 0.5, 0.6, 60, 100, "star" }, { 1.6, 0.6, 62, 100, "friends" } };
    const auto spans = describePart (part, 60.0, 1.0, 1.0, true);
    REQUIRE (spans.size() == 2);

    for (size_t i = 0; i < part.size(); ++i)
    {
        INFO ("note " << i);
        const auto& s = spans[i];
        REQUIRE (! s.empty());

        size_t vowel = s.size();

        for (size_t k = 0; k < s.size(); ++k)
        {
            CHECK (s[k].end >= s[k].start);

            if (k > 0)
                CHECK (s[k].start >= s[k - 1].start);

            if (s[k].kind == PhoneSpan::Kind::vowel && vowel == s.size())
                vowel = k;
        }

        REQUIRE (vowel < s.size());
        CHECK (s[vowel].start == part[i].start);              // the vowel on the beat
        CHECK (s.front().start < part[i].start);              // the consonants before it
        CHECK (s.back().end <= part[i].start + part[i].length + 1.0e-9);
    }

    CHECK (phoneName (spans[0][0], true) == "s");
    CHECK (phoneName (spans[0][1], true) == "t");
    CHECK (phoneName (spans[0].back(), true) == "r");
    CHECK (phoneName (spans[1].back(), true) == "z");

    // Describing is planning: the same events whether or not the sounds are written down.
    SungNote note;
    note.t = 0.5;
    note.dur = 0.6;
    note.mora = parseEnglish ("friends")[0];
    PlanState plainState, describedState;
    EventList plain, described;
    std::vector<PhoneSpan> sounds;
    planNote (note, nullptr, nullptr, plainState, 60.0, plain);
    planNote (note, nullptr, nullptr, describedState, 60.0, described, &sounds);
    REQUIRE (plain.size == described.size);

    for (int i = 0; i < plain.size; ++i)
    {
        CHECK (plain.events[i].t == described.events[i].t);
        CHECK (plain.events[i].kind == described.events[i].kind);
        CHECK (plain.events[i].target == described.events[i].target);
        CHECK (plain.events[i].value == described.events[i].value);
        CHECK (plain.events[i].duration == described.events[i].duration);
    }

    CHECK (sounds.size() == 6);   // f r eh n d z

    // Faster or slower moves into the notes move the consonants with them.
    const auto quick = describePart (part, 60.0, 1.0, 2.0, true);
    CHECK (quick[1].front().start > spans[1].front().start);
    CHECK (quick[1].front().start < part[1].start);
}

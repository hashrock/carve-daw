// The singer's planning (planNote, planRelease, leadTime, pressureFor) is in
// the app twice, and both play: VocalScore.cpp plans a pattern's notes, and
// carve-core (instruments/vocal_model/score.rs) the keys played live. Here the
// two are held together: event for event and to the bit, with the state each
// leaves. Moras read from kana, from English words (clusters, codas,
// diphthongs, weak syllables) and made up field by field; notes alone and in
// chains, with and without the notes around them, held or not, at any speed,
// with an expression or the live one; states carried over or made up.

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <juce_core/juce_core.h>

#include <carve_vocal.h>

#include "voice/VocalScore.h"

using namespace carve;

TEST_CASE ("The live keys' planner plans what the pattern's planner does", "[vocal][planner]")
{
    namespace vocal = voice::vocal;
    static_assert (sizeof (vocal::Mora) == sizeof (CarveMora));
    static_assert (sizeof (vocal::Expression) == sizeof (CarveVocalExpression)
                   && offsetof (vocal::Expression, end) == offsetof (CarveVocalExpression, end)
                   && offsetof (vocal::Expression, over) == offsetof (CarveVocalExpression, over));
    static_assert (sizeof (vocal::SungNote) == sizeof (CarveVocalSungNote)
                   && offsetof (vocal::SungNote, midi) == offsetof (CarveVocalSungNote, midi)
                   && offsetof (vocal::SungNote, mora) == offsetof (CarveVocalSungNote, mora)
                   && offsetof (vocal::SungNote, dyn) == offsetof (CarveVocalSungNote, dyn)
                   && offsetof (vocal::SungNote, open) == offsetof (CarveVocalSungNote, open)
                   && offsetof (vocal::SungNote, speed) == offsetof (CarveVocalSungNote, speed)
                   && offsetof (vocal::SungNote, hasExpression) == offsetof (CarveVocalSungNote, has_expression)
                   && offsetof (vocal::SungNote, x) == offsetof (CarveVocalSungNote, x));
    static_assert (sizeof (vocal::PlanState) == sizeof (CarveVocalPlanState)
                   && offsetof (vocal::PlanState, nasal) == offsetof (CarveVocalPlanState, nasal)
                   && offsetof (vocal::PlanState, abdOpen) == offsetof (CarveVocalPlanState, abd_open)
                   && offsetof (vocal::PlanState, hold) == offsetof (CarveVocalPlanState, hold));

    juce::Random random (20261214);

    static const char* const kana[] = { "あ", "い", "う", "え", "お", "か", "き", "さ", "し", "た", "ち", "つ", "な", "に",
                                        "は", "ひ", "ふ", "ま", "や", "ゆ", "ら", "り", "わ", "ん", "きゃ", "しゅ", "ちょ",
                                        "が", "ざ", "じ", "だ", "ば", "ぱ", "ぴゃ", "っ", "ー", "にゃ", "りょ", "ヴぁ",
                                        "てぃ", "ka", "shi", "tsu", "n" };
    static const char* const words[] = { "twinkle", "little", "star", "strengths", "world", "sixths", "spring", "love",
                                         "this", "the", "measure", "sing", "singing", "found", "hold", "time", "fire",
                                         "boy", "you", "we", "child", "jump", "ask", "voice", "oh", "rhythm", "bottle",
                                         "water", "dancing", "+", "+~", "+*" };
    std::vector<vocal::Mora> pool;
    for (const auto* k : kana)
        for (const auto& m : vocal::parseLyrics (k))
            pool.push_back (m);
    for (const auto* w : words)
        for (const auto& m : vocal::parseEnglish (w))
            pool.push_back (m);

    const char vowels[] = { 'a', 'i', 'u', 'e', 'o', 'N', 'Q', '-', 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
    auto anyMora = [&]
    {
        if (random.nextInt (3) != 0)
            return pool[(size_t) random.nextInt ((int) pool.size())];
        vocal::Mora m;
        m.c = (vocal::Cons) random.nextInt (32);
        m.pal = random.nextBool();
        m.v = vowels[random.nextInt ((int) std::size (vowels))];
        m.en = random.nextBool();
        m.nPre = (std::uint8_t) random.nextInt (4);
        m.nCoda = (std::uint8_t) random.nextInt (5);
        for (auto& c : m.pre)
            c = (vocal::Cons) random.nextInt (32);
        for (auto& c : m.coda)
            c = (vocal::Cons) random.nextInt (32);
        m.v2 = random.nextInt (3) == 0 ? (char) (1 + random.nextInt (13)) : (char) 0;
        m.stress = (std::uint8_t) random.nextInt (3);
        return m;
    };
    auto anyNote = [&] (double t)
    {
        vocal::SungNote n;
        n.t = t;
        n.dur = random.nextInt (8) == 0 ? 0.01 + random.nextDouble() * 0.1 : 0.05 + random.nextDouble() * 1.8;
        n.midi = 36 + random.nextInt (48);
        n.mora = anyMora();
        n.dyn = 0.3 + random.nextDouble() * 1.2;
        n.open = random.nextInt (3) == 0;
        n.speed = random.nextBool() ? 1.0 : random.nextInt (10) == 0 ? -0.5 * random.nextDouble() : 0.4 + random.nextDouble() * 2.1;
        n.hasExpression = random.nextBool();
        if (n.hasExpression)
        {
            auto& x = n.x;
            x.scoop = random.nextBool() ? 0.0 : random.nextDouble() * 1.5;
            x.accent = random.nextDouble();
            x.end = (vocal::Expression::End) random.nextInt (3);
            x.endDepth = random.nextDouble() * 1.5;
            x.vib = random.nextInt (4) == 0 ? 0.0 : random.nextDouble() * 1.2;
            x.g = 0.5 + random.nextDouble() * 0.8;
            x.bounce = random.nextDouble() * 1.5;
            x.over = random.nextBool() ? 0.0 : random.nextDouble();
        }
        return n;
    };
    auto anyState = [&]
    {
        vocal::PlanState st;
        st.vowel = random.nextInt (4) == 0 ? -1 : (int) (unsigned char) vowels[random.nextInt ((int) std::size (vowels))];
        st.nasal = random.nextBool() ? -1 : random.nextInt (10);
        st.abdOpen = random.nextBool();
        for (auto& h : st.hold)
            h = (std::int8_t) (random.nextBool() ? -1 : random.nextInt (10));
        return st;
    };

    size_t calls = 0, events = 0, differing = 0;
    auto sameEvents = [] (const vocal::EventList& a, const CarveVocalEvent* b, int nb)
    {
        if (a.size != nb)
            return false;
        for (int i = 0; i < nb; ++i)
        {
            const auto& x = a.events[i];
            const auto& y = b[i];
            if (std::bit_cast<std::uint64_t> (x.t) != std::bit_cast<std::uint64_t> (y.t) || (int) x.kind != (int) y.kind
                || x.target != y.target || std::bit_cast<std::uint64_t> (x.value) != std::bit_cast<std::uint64_t> (y.value)
                || std::bit_cast<std::uint64_t> (x.duration) != std::bit_cast<std::uint64_t> (y.duration))
                return false;
        }
        return true;
    };
    auto sameState = [] (const vocal::PlanState& a, const CarveVocalPlanState& b)
    {
        return a.vowel == b.vowel && a.nasal == b.nasal && a.abdOpen == (b.abd_open != 0)
               && std::equal (a.hold.begin(), a.hold.end(), b.hold);
    };
    auto asCarve = [] (const vocal::SungNote* n) { return reinterpret_cast<const CarveVocalSungNote*> (n); };

    // One planNote both ways, from the same state; the C++'s state carried on.
    std::array<CarveVocalEvent, vocal::EventList::capacity> out {};
    auto planBoth = [&] (const vocal::SungNote& n, const vocal::SungNote* prev, const vocal::SungNote* next,
                         vocal::PlanState& st, double center)
    {
        CarveVocalPlanState rustState;
        std::memcpy (&rustState, &st, sizeof (rustState));
        vocal::EventList list;
        vocal::planNote (n, prev, next, st, center, list);
        const auto count = carve_vocal_plan_note (asCarve (&n), asCarve (prev), asCarve (next), &rustState, center, out.data());
        ++calls;
        events += (size_t) list.size;
        if (! sameEvents (list, out.data(), count) || ! sameState (st, rustState))
            ++differing;
    };

    // Notes alone, with made-up neighbours and states.
    for (int i = 0; i < 40000; ++i)
    {
        const auto n = anyNote (2.0 + random.nextDouble() * 6.0);
        auto prev = anyNote (0.0);
        prev.t = n.t - prev.dur - (random.nextInt (3) == 0 ? random.nextDouble() * 1.2 : random.nextDouble() * 0.15 - 0.03);
        auto next = anyNote (n.t + n.dur + (random.nextInt (3) == 0 ? random.nextDouble() * 1.2 : random.nextDouble() * 0.15));
        auto st = anyState();
        planBoth (n, random.nextInt (4) == 0 ? nullptr : &prev, random.nextInt (4) == 0 ? nullptr : &next, st,
                  45.0 + random.nextDouble() * 25.0);
    }

    // Chains, the state carried along: live keys (held, joined to the
    // one before as the kernel joins them, released) and a part's notes
    // (each with the next, and an expression).
    for (int chain = 0; chain < 4000; ++chain)
    {
        vocal::PlanState st;
        const auto center = 45.0 + random.nextDouble() * 25.0;
        const bool live = random.nextBool();
        double t = random.nextDouble();
        std::vector<vocal::SungNote> notes;
        for (int k = 0, count = 2 + random.nextInt (12); k < count; ++k)
        {
            auto n = anyNote (t);
            if (live)
            {
                n.open = true;
                n.dur = 1.0;
                n.hasExpression = false;
            }
            notes.push_back (n);
            t += (live ? 0.05 + random.nextDouble() * 0.6 : n.dur) + (random.nextInt (3) == 0 ? random.nextDouble() * 0.9 : 0.0);
        }
        for (size_t k = 0; k < notes.size(); ++k)
        {
            const auto* prev = k > 0 ? &notes[k - 1] : nullptr;
            const auto* next = ! live && k + 1 < notes.size() ? &notes[k + 1] : nullptr;
            planBoth (notes[k], prev, next, st, center);

            // A live key let go: the short release, from where the state is.
            if (live && random.nextBool())
            {
                CarveVocalPlanState rustState;
                std::memcpy (&rustState, &st, sizeof (rustState));
                vocal::EventList list;
                const auto te = notes[k].t + 0.15 + random.nextDouble() * 0.5;
                vocal::planRelease (te, 0.6, 9, st, list);
                const auto count = carve_vocal_plan_release (te, 0.6, 9, &rustState, -1, 0, out.data());
                ++calls;
                events += (size_t) list.size;
                if (! sameEvents (list, out.data(), count) || ! sameState (st, rustState))
                    ++differing;
            }
        }
    }

    // planRelease in full, leadTime and pressureFor.
    for (int i = 0; i < 20000; ++i)
    {
        auto st = anyState();
        CarveVocalPlanState rustState;
        std::memcpy (&rustState, &st, sizeof (rustState));
        const auto te = random.nextDouble() * 8.0, dur = random.nextDouble() * 2.5;
        const auto gap = random.nextInt (5) == 0 ? 9.0 : random.nextDouble() * 1.5;
        const bool narrow = random.nextBool(), quick = random.nextBool();
        vocal::EventList list;
        vocal::planRelease (te, dur, gap, st, narrow, quick, list);
        const auto count = carve_vocal_plan_release (te, dur, gap, &rustState, narrow ? 1 : 0, quick ? 1 : 0, out.data());
        ++calls;
        events += (size_t) list.size;
        if (! sameEvents (list, out.data(), count) || ! sameState (st, rustState))
            ++differing;

        const auto mora = anyMora();
        ++calls;
        if (std::bit_cast<std::uint64_t> (vocal::leadTime (mora))
            != std::bit_cast<std::uint64_t> (carve_vocal_lead_time (reinterpret_cast<const CarveMora*> (&mora))))
            ++differing;

        const auto midi = 30 + random.nextInt (60);
        const auto center = 40.0 + random.nextDouble() * 30.0, dyn = random.nextDouble() * 1.5;
        const auto vowel = vowels[random.nextInt ((int) std::size (vowels))];
        ++calls;
        if (std::bit_cast<std::uint64_t> (vocal::pressureFor (midi, vowel, center, dyn))
            != std::bit_cast<std::uint64_t> (carve_vocal_pressure_for (midi, (std::uint8_t) vowel, center, dyn)))
            ++differing;
    }

    INFO (calls << " calls, " << events << " events");
    CHECK (events > 0);
    CHECK (differing == 0);
}

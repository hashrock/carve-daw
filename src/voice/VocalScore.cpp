#include "VocalScore.h"

#include <carve_vocal.h>

#include <memory>

namespace carve::voice::vocal
{

namespace
{
    CarveText text (const std::string& s)  { return { s.data(), s.size() }; }

    // The app's types cross as they are, laid out the same.
    static_assert (sizeof (Mora) == sizeof (CarveMora) && alignof (Mora) == alignof (CarveMora));
    static_assert (offsetof (Mora, coda) == offsetof (CarveMora, coda) && offsetof (Mora, cont) == offsetof (CarveMora, cont));
    static_assert (sizeof (Event) == sizeof (CarveVocalEvent) && offsetof (Event, value) == offsetof (CarveVocalEvent, value));
    static_assert (sizeof (PhoneSpan) == sizeof (CarveVocalSound) && offsetof (PhoneSpan, v2) == offsetof (CarveVocalSound, v2)
                   && offsetof (PhoneSpan, start) == offsetof (CarveVocalSound, start));

    std::vector<Mora> read (const std::string& utf8, bool english)
    {
        std::vector<Mora> moras (16);

        // Again, with the room it needs, for a lyric longer than that.
        for (;;)
        {
            const auto count = (size_t) carve_vocal_read_lyric (text (utf8), english, reinterpret_cast<CarveMora*> (moras.data()),
                                                                (int) moras.size());
            const auto fits = count <= moras.size();
            moras.resize (count);

            if (fits)
                return moras;
        }
    }

    // A part planned, kept while its events or sounds are read out.
    struct Planned
    {
        Planned (const std::vector<PartNote>& notes, double center, double strength, double speed, bool english, bool describe)
            : count (notes.size())
        {
            std::vector<CarveVocalPartNote> in;

            for (const auto& n : notes)
                in.push_back ({ n.start, n.length, n.midi, n.velocity, text (n.lyric) });

            part.reset (carve_vocal_plan_part (in.data(), (int) in.size(), center, strength, speed, english, describe, nullptr, 0));
        }

        // Each note's, by `get`.
        template <typename T, typename C>
        std::vector<std::vector<T>> lists (int (*get) (const CarveVocalPart*, int, const C**)) const
        {
            std::vector<std::vector<T>> out (count);

            for (size_t i = 0; i < count; ++i)
            {
                const C* first = nullptr;

                if (const auto size = get (part.get(), (int) i, &first); size > 0)
                {
                    const auto* from = reinterpret_cast<const T*> (first);
                    out[i].assign (from, from + size);
                }
            }

            return out;
        }

        struct Free { void operator() (CarveVocalPart* p) const { carve_vocal_part_free (p); } };
        std::unique_ptr<CarveVocalPart, Free> part;
        size_t count;
    };
}

std::vector<Mora> parseLyrics (const std::string& utf8)   { return read (utf8, false); }
std::vector<Mora> parseEnglish (const std::string& utf8)  { return read (utf8, true); }

std::vector<std::vector<Event>> planPart (const std::vector<PartNote>& notes, double center, double strength, double speed,
                                          bool english)
{
    return Planned (notes, center, strength, speed, english, false).lists<Event> (carve_vocal_part_events);
}

std::vector<std::vector<PhoneSpan>> describePart (const std::vector<PartNote>& notes, double center, double strength,
                                                  double speed, bool english)
{
    return Planned (notes, center, strength, speed, english, true).lists<PhoneSpan> (carve_vocal_part_sounds);
}

std::string phoneName (const PhoneSpan& span, bool english)
{
    char name[8] {};
    carve_vocal_phone_name (reinterpret_cast<const CarveVocalSound*> (&span), english, name, sizeof (name));
    return name;
}

} // namespace carve::voice::vocal

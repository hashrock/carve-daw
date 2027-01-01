#include "Arpasing.h"

#include <memory>

#include "CoreText.h"

namespace carve::voice::arpasing
{

bool sings (const juce::String& lyric)  { return carve_arpasing_sings (core::text (lyric)); }

std::vector<NotePhones> phonesFor (const std::vector<SungNote>& notes, const CarveVoicebank* bank)
{
    std::vector<CarvePhraseNote> asked;

    for (const auto& note : notes)
        asked.push_back ({ core::text (note.lyric), note.startMs, note.lengthMs, note.followsOn, note.midiNote, note.colour });

    const std::unique_ptr<CarvePhones, void (*) (CarvePhones*)> phones (carve_phones_new (bank, asked.data(), (int) asked.size()),
                                                                       carve_phones_free);

    auto phoneAt = [&phones] (int note, int i) -> std::optional<Phone>
    {
        CarvePhone p {};

        if (! carve_phones_get (phones.get(), note, i, &p))
            return {};

        return Phone { core::string (p.previous), core::string (p.symbol), p.anchor_ms, p.holds, core::string (p.alias) };
    };

    std::vector<NotePhones> result (notes.size());

    for (int n = 0; n < (int) result.size(); ++n)
    {
        auto& note = result[(size_t) n];
        const auto count = carve_phones_count (phones.get(), n);

        for (int i = 0; i < count; ++i)
            note.phones.push_back (*phoneAt (n, i));

        note.before = phoneAt (n, -1);
        note.after = phoneAt (n, count);
    }

    return result;
}

} // namespace carve::voice::arpasing

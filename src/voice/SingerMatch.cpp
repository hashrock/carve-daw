#include "SingerMatch.h"

#include <algorithm>
#include <set>
#include <string_view>

#include "Voicebank.h"

namespace carve::voice::singers
{

namespace
{
    // Half-width katakana and its punctuation, U+FF61 to U+FF9D, in full width.
    constexpr juce::juce_wchar fullWidth[] = {
        0x3002, 0x300c, 0x300d, 0x3001, 0x30fb, 0x30f2, 0x30a1, 0x30a3, 0x30a5, 0x30a7, 0x30a9, 0x30e3, 0x30e5, 0x30e7, 0x30c3,
        0x30fc, 0x30a2, 0x30a4, 0x30a6, 0x30a8, 0x30aa, 0x30ab, 0x30ad, 0x30af, 0x30b1, 0x30b3, 0x30b5, 0x30b7, 0x30b9, 0x30bb,
        0x30bd, 0x30bf, 0x30c1, 0x30c4, 0x30c6, 0x30c8, 0x30ca, 0x30cb, 0x30cc, 0x30cd, 0x30ce, 0x30cf, 0x30d2, 0x30d5, 0x30d8,
        0x30db, 0x30de, 0x30df, 0x30e0, 0x30e1, 0x30e2, 0x30e4, 0x30e6, 0x30e8, 0x30e9, 0x30ea, 0x30eb, 0x30ec, 0x30ed, 0x30ef,
        0x30f3
    };
    static_assert (std::size (fullWidth) == 0xff9d - 0xff61 + 1);

    // A kana with its (semi-)voiced mark, or 0 for one that takes none.
    juce::juce_wchar marked (juce::juce_wchar kana, bool semiVoiced)
    {
        const bool katakana = kana >= 0x30a1;
        const auto hiragana = katakana ? kana - 0x60 : kana;
        const bool isHa = hiragana >= 0x306f && hiragana <= 0x307b && (hiragana - 0x306f) % 3 == 0;

        if (semiVoiced)
            return isHa ? kana + 2 : 0;

        const bool isKaToChi = hiragana >= 0x304b && hiragana <= 0x3061 && (hiragana - 0x304b) % 2 == 0;
        const bool isTsuToTo = hiragana == 0x3064 || hiragana == 0x3066 || hiragana == 0x3068;

        if (hiragana == 0x3046)
            return katakana ? 0x30f4 : 0x3094;

        return isHa || isKaToChi || isTsuToTo ? kana + 1 : 0;
    }

    // Letters with a mark, by the mark: each letter, then the two as one. From
    // Unicode's own decompositions, for Latin (Vietnamese included).
    struct Mark
    {
        juce::juce_wchar mark;
        std::u32string_view pairs;
    };

    constexpr Mark latinMarks[] = {
        { 0x0300, U"AÀEÈIÌOÒUÙaàeèiìoòuùÂẦâầĂẰăằÊỀêềÔỒôồƠỜơờƯỪưừYỲyỳ" },
        { 0x0301, U"AÁEÉIÍOÓUÚYÝaáeéiíoóuúyýCĆcćLĹlĺNŃnńRŔrŕSŚsśZŹzźÂẤâấĂẮăắÊẾêếÔỐôốƠỚơớƯỨưứ" },
        { 0x0302, U"AÂEÊIÎOÔUÛaâeêiîoôuûCĈcĉGĜgĝHĤhĥJĴjĵSŜsŝWŴwŵYŶyŷẠẬạậẸỆẹệỌỘọộ" },
        { 0x0303, U"AÃNÑOÕaãnñoõIĨiĩUŨuũÂẪâẫĂẴăẵEẼeẽÊỄêễÔỖôỗƠỠơỡƯỮưữYỸyỹ" },
        { 0x0304, U"AĀaāEĒeēIĪiīOŌoōUŪuū" },
        { 0x0306, U"AĂaăEĔeĕGĞgğIĬiĭOŎoŏUŬuŭẠẶạặ" },
        { 0x0307, U"CĊcċEĖeėGĠgġIİZŻzż" },
        { 0x0308, U"AÄEËIÏOÖUÜaäeëiïoöuüyÿYŸ" },
        { 0x0309, U"AẢaảÂẨâẩĂẲăẳEẺeẻÊỂêểIỈiỉOỎoỏÔỔôổƠỞơởUỦuủƯỬưửYỶyỷ" },
        { 0x030a, U"AÅaåUŮuů" },
        { 0x030b, U"OŐoőUŰuű" },
        { 0x030c, U"CČcčDĎdďEĚeěLĽlľNŇnňRŘrřSŠsšTŤtťZŽzž" },
        { 0x031b, U"OƠoơUƯuư" },
        { 0x0323, U"AẠaạEẸeẹIỊiịOỌoọƠỢơợUỤuụƯỰưựYỴyỵ" },
        { 0x0327, U"CÇcçGĢgģKĶkķLĻlļNŅnņRŖrŗSŞsşTŢtţ" },
        { 0x0328, U"AĄaąEĘeęIĮiįUŲuų" }
    };

    // Two characters that are written as one, or 0: what Unicode's composed
    // form (NFC) does, for the scripts singers are named in. By hand, as JUCE
    // composes on Apple's systems only.
    juce::juce_wchar composed (juce::juce_wchar first, juce::juce_wchar second)
    {
        if (second == 0x3099 || second == 0xff9e || second == 0x309a || second == 0xff9f)
            return marked (first, second == 0x309a || second == 0xff9f);

        // Hangul: a leading consonant and a vowel, then that and a trailing one.
        if (first >= 0x1100 && first <= 0x1112 && second >= 0x1161 && second <= 0x1175)
            return 0xac00 + ((first - 0x1100) * 21 + (second - 0x1161)) * 28;

        if (first >= 0xac00 && first <= 0xd7a3 && (first - 0xac00) % 28 == 0 && second >= 0x11a8 && second <= 0x11c2)
            return first + (second - 0x11a7);

        for (const auto& [mark, pairs] : latinMarks)
            if (mark == second)
                for (size_t i = 0; i + 1 < pairs.size(); i += 2)
                    if ((juce::juce_wchar) pairs[i] == first)
                        return (juce::juce_wchar) pairs[i + 1];

        return 0;
    }

    // A path's parts, folded. Split first: a full-width slash is a character
    // of a name, and folds to one that is not.
    std::vector<juce::String> partsOf (const juce::String& path)
    {
        std::vector<juce::String> parts;

        for (const auto& part : juce::StringArray::fromTokens (path.replaceCharacter ('\\', '/'), "/", {}))
            if (auto name = folded (part); name.isNotEmpty())
                parts.push_back (std::move (name));

        return parts;
    }

    // How many parts two paths have in common, back from the one before the
    // last.
    int sharedParents (const std::vector<juce::String>& a, const std::vector<juce::String>& b)
    {
        int shared = 0;

        for (size_t back = 2; back <= a.size() && back <= b.size() && a[a.size() - back] == b[b.size() - back]; ++back)
            ++shared;

        return shared;
    }

    struct Folder
    {
        juce::File file;
        int parent = -1, depth = 0;
        bool hasOto = false, isNamed = false;      // an oto.ini, a character.txt or .yaml, of its own
        bool otoNear = false, namedBelow = false;  // the same within what Voicebank::load reads
    };
} // namespace

juce::String folded (const juce::String& name)
{
    std::vector<juce::juce_wchar> out;

    for (auto p = name.getCharPointer(); ! p.isEmpty();)
    {
        auto c = p.getAndAdvance();

        if (c >= 0xff01 && c <= 0xff5e)              c -= 0xfee0;
        else if (c == 0x3000)                        c = ' ';
        else if (c == 0x301c)                        c = '~';   // Shift_JIS has one of each of these, and
        else if (c == 0x2212)                        c = '-';   // decoders differ over which it is
        else if (c >= 0xff61 && c <= 0xff9d)         c = fullWidth[c - 0xff61];

        if (! out.empty())
            if (const auto one = composed (out.back(), c); one != 0)
            {
                out.back() = one;
                continue;
            }

        out.push_back (c);
    }

    out.push_back (0);
    return juce::String (juce::CharPointer_UTF32 (out.data())).toLowerCase().trim();
}

juce::File openUtauFolder()
{
   #if JUCE_WINDOWS
    const auto data = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
   #else
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    #if JUCE_LINUX || JUCE_BSD
    const auto stated = juce::SystemStats::getEnvironmentVariable ("XDG_DATA_HOME", {});
    const auto data = juce::File::isAbsolutePath (stated) ? juce::File (stated) : home.getChildFile (".local/share");
    #else
    const auto data = home.getChildFile ("Library");
    #endif
   #endif

    return data.getChildFile ("OpenUtau").getChildFile ("Singers");
}

std::vector<juce::File> findVoicebanks (const juce::Array<juce::File>& places, const std::function<bool()>& shouldStop)
{
    // <place>/<what the zip was called>/<singer>/<voicebank>, and the two
    // levels below that where its recordings may be.
    constexpr int maxVoicebankDepth = 3, levelsRead = 2;
    constexpr size_t maxFolders = 5000;

    std::vector<juce::File> found;
    std::set<juce::String> known;
    size_t numLeft = maxFolders;

    for (const auto& place : places)
    {
        if (! place.isDirectory())
            continue;

        std::vector<Folder> folders { { place } };

        for (size_t i = 0; i < folders.size() && numLeft > 0; ++i, --numLeft)
        {
            if (shouldStop && shouldStop())
                return {};

            const auto file = folders[i].file;
            const auto depth = folders[i].depth;
            folders[i].hasOto = file.getChildFile ("oto.ini").existsAsFile();
            folders[i].isNamed = file.getChildFile ("character.txt").existsAsFile() || file.getChildFile ("character.yaml").existsAsFile();

            for (int level = 0, at = (int) i; level <= levelsRead && at >= 0; ++level, at = folders[(size_t) at].parent)
            {
                auto& above = folders[(size_t) at];
                above.otoNear = above.otoNear || folders[i].hasOto;
                above.namedBelow = above.namedBelow || (level > 0 && folders[i].isNamed);
            }

            if (depth == maxVoicebankDepth + levelsRead)
                continue;

            auto inside = file.findChildFiles (juce::File::findDirectories | juce::File::ignoreHiddenFiles, false);
            inside.sort();

            for (const auto& child : inside)
                folders.push_back ({ child, (int) i, depth + 1 });
        }

        for (const auto& folder : folders)
        {
            const bool isOne = folder.otoNear && (folder.hasOto || folder.isNamed || (folder.depth > 0 && ! folder.namedBelow));

            if (isOne && folder.depth <= maxVoicebankDepth && known.insert (folder.file.getFullPathName()).second)
                found.push_back (folder.file);
        }
    }

    return found;
}

std::optional<juce::File> match (const juce::String& singer, const std::vector<juce::File>& voicebanks)
{
    // UTAU's own word for its voice folder, written with no slash after it.
    const auto wanted = partsOf (singer.replace ("%VOICE%", {}, true));

    if (wanted.empty())
        return std::nullopt;

    const auto best = [&] (const std::function<juce::String (const juce::File&)>& nameOf)
    {
        std::optional<juce::File> closest;
        int mostShared = -1;

        for (const auto& voicebank : voicebanks)
        {
            if (folded (nameOf (voicebank)) != wanted.back())
                continue;

            if (const auto shared = sharedParents (wanted, partsOf (voicebank.getFullPathName())); shared > mostShared)
            {
                mostShared = shared;
                closest = voicebank;
            }
        }

        return closest;
    };

    if (auto byFolder = best ([] (const juce::File& folder) { return folder.getFileName(); }))
        return byFolder;

    return best (Voicebank::readName);
}

} // namespace carve::voice::singers

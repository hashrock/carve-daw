#include "PortraitGuess.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace carve::visual
{

bool PortraitLook::hasMouth() const
{
    return std::any_of (mouths.begin(), mouths.end(), [] (int part) { return part >= 0; });
}

namespace guess
{

namespace
{
    juce::String u8 (const char* text)  { return juce::String (juce::CharPointer_UTF8 (text)); }

    bool isAny (const juce::String& name, std::initializer_list<const char*> names)
    {
        for (const auto* each : names)
            if (name.equalsIgnoreCase (u8 (each)))
                return true;

        return false;
    }

    bool hasAny (const juce::String& name, std::initializer_list<const char*> pieces)
    {
        for (const auto* each : pieces)
            if (name.containsIgnoreCase (u8 (each)))
                return true;

        return false;
    }

    bool isMouthGroup (const juce::String& name)
    {
        return name.startsWith (u8 ("口")) || name.startsWith (u8 ("くち")) || name.startsWithIgnoreCase ("mouth");
    }

    bool isEyeGroup (const juce::String& name)
    {
        if (name.startsWithIgnoreCase ("eye"))
            return ! name.startsWithIgnoreCase ("eyebrow");

        return name == u8 ("め") || (name.startsWith (u8 ("目")) && ! name.startsWith (u8 ("目パチ")));
    }

    // "00a", "3": one of a row of them.
    bool isNumbered (const juce::String& name)
    {
        const auto digits = name.initialSectionContainingOnly ("0123456789");
        const auto after = name.substring (digits.length());
        return digits.isNotEmpty() && (after.isEmpty() || (after.length() == 1 && after.containsOnly ("abcdefghijklmnopqrstuvwxyz")));
    }

    int closedMouthRank (const juce::String& name)
    {
        if (isAny (name, { "閉じ", "口閉じ", "閉口", "とじ", "closed", "close" }))   return 0;
        if (name == u8 ("普通・閉じ"))                                               return 1;
        if (hasAny (name, { "閉じ" }) && ! hasAny (name, { "八重歯" }))              return 2;

        int rank = 3;

        for (const auto* each : { "ん", "んー", "む", "むー", "へ", "n" })
        {
            if (name.equalsIgnoreCase (u8 (each)))
                return rank;

            ++rank;
        }

        return -1;
    }

    // A face made rather than a vowel sung: no use for one by its shape.
    bool isGrimace (const juce::String& name)
    {
        return name == u8 ("ん")
            || hasAny (name, { "べ", "ぺ", "ペ", "舌", "よだれ", "じゅる", "吐", "歯", "あわわ", "おほ", "はへ", "いしし", "きしし",
                               "ぷく", "モグ", "もぐ", "ロボ", "うぬぬ", "閉じ", "ω", "Д" });
    }

    struct Tree
    {
        Tree (const std::vector<PortraitPart>& p, const std::vector<bool>& s) : parts (p), shown (s), children (p.size() + 1)
        {
            for (size_t i = 0; i < parts.size(); ++i)
            {
                names.push_back (plainName (parts[i].name));
                children[parts[i].parent < 0 ? parts.size() : (size_t) parts[i].parent].push_back ((int) i);
            }
        }

        const juce::String& name (int i) const           { return names[(size_t) i]; }
        bool isGroup (int i) const                       { return parts[(size_t) i].isGroup; }
        bool isShown (int i) const                       { return shown[(size_t) i]; }
        bool isTurnedOver (int i) const                  { return parts[(size_t) i].name.contains (":flip"); }
        const std::vector<int>& inside (int i) const     { return children[(size_t) i]; }
        const std::vector<int>& top() const              { return children.back(); }

        // Every group whose name `wanted` takes and with more in it than a
        // pair of layers, from the back, one before those inside it.
        template <typename Wanted>
        std::vector<int> groups (Wanted&& wanted) const
        {
            std::vector<int> found, open (top().rbegin(), top().rend());

            while (! open.empty())
            {
                const auto i = open.back();
                open.pop_back();

                if (! isGroup (i))
                    continue;

                if (wanted (name (i)) && countInside (i) > 3)
                    found.push_back (i);

                open.insert (open.end(), inside (i).rbegin(), inside (i).rend());
            }

            return found;
        }

        int countInside (int group) const
        {
            int count = 0;
            auto open = inside (group);

            while (! open.empty() && count < 16)
            {
                const auto i = open.back();
                open.pop_back();
                ++count;
                open.insert (open.end(), inside (i).begin(), inside (i).end());
            }

            return count;
        }

        // The group the faces are really in: a file may have 口 in 口 in 口,
        // one for each way they are drawn.
        template <typename Wanted>
        int findGroup (Wanted&& wanted) const
        {
            const auto found = groups (wanted);

            if (found.empty())
                return -1;

            for (auto group = found.front();;)
            {
                // One beside plain layers is one more face among them, not the way in.
                const auto& beside = inside (group);

                if (std::any_of (beside.begin(), beside.end(),
                                 [this] (int i) { return ! isGroup (i) && ! hasAny (name (i), { "非表示", "なし" }); }))
                    return group;

                int next = -1;

                for (const auto i : found)
                    if (parts[(size_t) i].parent == group && (next < 0 || (! isShown (next) && isShown (i))))
                        next = i;

                if (next < 0)
                    return group;

                group = next;
            }
        }

        std::vector<int> layersIn (int group) const
        {
            std::vector<int> layers;

            for (const auto i : inside (group))
                if (! isGroup (i) && ! isTurnedOver (i))
                    layers.push_back (i);

            return layers;
        }

        const std::vector<PortraitPart>& parts;
        const std::vector<bool>& shown;
        std::vector<juce::String> names;
        std::vector<std::vector<int>> children;     // the last: of the drawing itself
    };

    // The best by `rank`, the front one of two alike; -1 for none.
    template <typename Rank>
    int best (const std::vector<int>& from, Rank&& rank)
    {
        int found = -1, foundRank = 0;

        for (const auto i : from)
            if (const auto r = rank (i); r >= 0 && (found < 0 || r <= foundRank))
            {
                found = i;
                foundRank = r;
            }

        return found;
    }

    void guessMouths (PortraitLook& look, const Tree& tree, int group, const OutlineOf& outlineOf)
    {
        const auto layers = tree.layersIn (group);

        for (const auto i : layers)
            if (const auto vowel = vowelNamed (tree.name (i)))
                look.mouths[(size_t) *vowel] = i;

        look.mouths[(size_t) MouthShape::closed] = best (layers, [&] (int i) { return closedMouthRank (tree.name (i)); });

        if (std::count (look.mouths.begin(), look.mouths.end(), -1) == 0)
            return;

        // A group of numbered ones is one mouth opening.
        for (auto i = tree.inside (group).rbegin(); i != tree.inside (group).rend(); ++i)
        {
            if (! tree.isGroup (*i))
                continue;

            auto stages = tree.layersIn (*i);

            if (std::count_if (stages.begin(), stages.end(), [&] (int s) { return isNumbered (tree.name (s)); }) < 2)
                continue;

            std::vector<std::pair<int, int>> byHeight;

            for (const auto s : stages)
                byHeight.emplace_back (outlineOf (s).height, s);

            std::stable_sort (byHeight.begin(), byHeight.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });
            std::transform (byHeight.begin(), byHeight.end(), stages.begin(), [] (const auto& s) { return s.second; });
            fillByStages (look, stages);
            return;
        }

        fillByOutline (look, layers, tree.parts, outlineOf);
    }

    void guessEyes (PortraitLook& look, const Tree& tree, int group)
    {
        // Blinking, picture by picture.
        for (const auto i : tree.inside (group))
        {
            if (! tree.isGroup (i) || ! hasAny (tree.name (i), { "目パチ", "まばたき", "瞬き", "blink" }))
                continue;

            auto stages = tree.layersIn (i);

            if (stages.size() < 2)
                continue;

            std::stable_sort (stages.begin(), stages.end(), [&] (int a, int b) { return tree.name (a) < tree.name (b); });
            look.eyesOpen = stages.front();
            look.eyesClosed = stages.back();
            return;
        }

        const auto layers = tree.layersIn (group);

        for (const auto i : tree.inside (group))
            if (tree.isShown (i) && ! tree.isTurnedOver (i))
                look.eyesOpen = i;

        if (look.eyesOpen < 0 && ! layers.empty())
            look.eyesOpen = layers.back();

        look.eyesClosed = best (layers, [&] (int i) { return closedEyesRank (tree.name (i)); });
    }
}

juce::String plainName (const juce::String& name)
{
    auto plain = name;

    while (const auto end = plain.endsWith (":flipxy") ? 7 : plain.endsWith (":flipx") || plain.endsWith (":flipy") ? 6 : 0)
        plain = plain.dropLastCharacters (end);

    if (plain.startsWithChar ('*') || (plain.startsWithChar ('!') && ! plain.startsWith ("!?")))
        plain = plain.substring (1);

    juce::String narrow;

    for (auto p = plain.getCharPointer(); ! p.isEmpty();)
    {
        const auto c = p.getAndAdvance();
        narrow += (juce::juce_wchar) (c == 0x3000 ? ' ' : c >= 0xff01 && c <= 0xff5e ? c - 0xfee0 : c);
    }

    return narrow.trim();
}

std::optional<MouthShape> vowelNamed (const juce::String& plain)
{
    static const std::array<std::array<const char*, 3>, 5> names { { { "あ", "ア", "a" }, { "い", "イ", "i" }, { "う", "ウ", "u" },
                                                                   { "え", "エ", "e" }, { "お", "オ", "o" } } };

    // "口あ", "mouth_a": the group's name again.
    auto name = plain;

    for (const auto* group : { "口", "くち", "mouth" })
        if (name.startsWithIgnoreCase (u8 (group)))
            name = name.substring (u8 (group).length()).trimCharactersAtStart ("_- ");

    for (size_t v = 0; v < names.size(); ++v)
        for (const auto* each : names[v])
            if (name.equalsIgnoreCase (u8 (each)))
                return (MouthShape) v;

    return {};
}

int closedEyesRank (const juce::String& plain)
{
    if (isAny (plain, { "閉じ", "目閉じ", "閉じた目", "閉じ目", "目閉じ1", "つぶり", "つむり", "closed", "close" }))   return 0;
    if (hasAny (plain, { "閉じ" }) && ! hasAny (plain, { "涙" }))                                                      return 1;
    if (isAny (plain, { "伏せ", "伏せ目" }))                                                                           return 2;
    if (isAny (plain, { "- -", "━ ━", "ー ー", "--", "線目" }))                                                       return 3;
    if (isAny (plain, { "UU", "∪∪", "なごみ", "なごみ目", "∩∩", "にっこり", "笑顔目" }))                               return 4;

    return -1;
}

void fillByOutline (PortraitLook& look, const std::vector<int>& from, const std::vector<PortraitPart>& parts, const OutlineOf& outlineOf)
{
    struct Drawn { int part; float width, height; };
    std::vector<Drawn> drawn;
    float widest = 0.0f, tallest = 0.0f;

    for (const auto i : from)
    {
        if (isGrimace (plainName (parts[(size_t) i].name)))
            continue;

        // One that is only a line is shut, however far it bends.
        const auto outline = outlineOf (i);

        if (outline.width <= 0 || outline.filled < 0.5f)
            continue;

        drawn.push_back ({ i, (float) outline.width, (float) outline.height });
        widest = juce::jmax (widest, (float) outline.width);
        tallest = juce::jmax (tallest, (float) outline.height);
    }

    if (drawn.empty())
        return;

    // As wide and as tall as each is, of the widest and the tallest there.
    static constexpr std::array<std::pair<float, float>, 5> wanted { { { 0.9f, 1.0f }, { 0.8f, 0.4f }, { 0.35f, 0.45f },
                                                                      { 0.75f, 0.55f }, { 0.45f, 0.75f } } };

    for (size_t v = 0; v < wanted.size(); ++v)
    {
        if (look.mouths[v] >= 0)
            continue;

        const auto distance = [&] (const Drawn& d)
        {
            return std::abs (d.width / widest - wanted[v].first) + std::abs (d.height / tallest - wanted[v].second);
        };
        look.mouths[v] = std::min_element (drawn.begin(), drawn.end(),
                                           [&] (const Drawn& a, const Drawn& b) { return distance (a) < distance (b); })->part;
    }

    if (auto& closed = look.mouths[(size_t) MouthShape::closed]; closed < 0)
        closed = std::min_element (drawn.begin(), drawn.end(),
                                   [] (const Drawn& a, const Drawn& b) { return a.height < b.height; })->part;
}

void fillByStages (PortraitLook& look, const std::vector<int>& stages)
{
    if (stages.empty())
        return;

    static constexpr std::array<float, numMouthShapes> open { 1.0f, 0.4f, 0.3f, 0.6f, 0.7f, 0.0f };

    for (size_t v = 0; v < open.size(); ++v)
        if (look.mouths[v] < 0)
            look.mouths[v] = stages[(size_t) juce::roundToInt (open[v] * (float) (stages.size() - 1))];
}

Result fromLayers (const std::vector<PortraitPart>& parts, const std::vector<bool>& shown, const OutlineOf& outlineOf)
{
    const Tree tree (parts, shown);
    Result result;
    result.mouthGroup = tree.findGroup (isMouthGroup);
    result.eyeGroup = tree.findGroup (isEyeGroup);

    if (result.mouthGroup >= 0)
        guessMouths (result.look, tree, result.mouthGroup, outlineOf);

    if (result.eyeGroup >= 0)
        guessEyes (result.look, tree, result.eyeGroup);

    return result;
}

} // namespace guess

} // namespace carve::visual

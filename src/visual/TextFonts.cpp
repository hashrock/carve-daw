#include "TextFonts.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

namespace carve::visual
{

namespace
{
    std::mutex listLock;
    std::optional<juce::StringArray> listed;
    std::map<juce::String, juce::StringArray> stylesListed;   // by the family: a panel asks on every step of a knob

    juce::StringArray findFonts()
    {
        auto names = juce::Font::findAllTypefaceNames();

        for (int i = names.size(); --i >= 0;)
        {
            const auto& name = names[i];

            // The system's own are hidden behind a dot, Windows' for upright
            // columns are marked with an @, and a colour emoji has no outline
            // to fill.
            if (name.isEmpty() || name.startsWithChar ('.') || name.startsWithChar ('@') || name.containsIgnoreCase ("Color Emoji"))
                names.remove (i);
        }

        names.sortNatural();
        names.removeDuplicates (false);
        return names;
    }

    juce::StringArray getStyleNames (const juce::String& family)
    {
        const std::scoped_lock held (listLock);

        if (const auto found = stylesListed.find (family); found != stylesListed.end())
            return found->second;

        return stylesListed[family] = juce::Font::findAllTypefaceStyles (family);
    }

    // 0 for a style that says none. The W numbers are Hiragino's, whose W3 and
    // W6 are what the Mac calls regular and bold. Thin is lighter than Google's
    // Extra Light and heavier than Apple's Ultra Light.
    int weightOf (const juce::String& style)
    {
        static const std::map<juce::String, int> weights {
            { "ultralight", 100 }, { "hairline", 100 }, { "w0", 100 },
            { "thin", 150 },
            { "extralight", 200 }, { "w1", 200 },
            { "light", 300 }, { "w2", 300 },
            { "regular", 400 }, { "roman", 400 }, { "book", 400 }, { "normal", 400 }, { "plain", 400 }, { "w3", 400 },
            { "medium", 500 }, { "w4", 500 },
            { "semibold", 600 }, { "demibold", 600 }, { "demi", 600 }, { "w5", 600 },
            { "bold", 700 }, { "w6", 700 },
            { "extrabold", 800 }, { "ultrabold", 800 }, { "w7", 800 },
            { "heavy", 850 }, { "w8", 850 },
            { "black", 900 }, { "w9", 900 }
        };
        const auto found = weights.find (style.toLowerCase().removeCharacters (" -"));
        return found != weights.end() ? found->second : 0;
    }

    const std::vector<TextStyle>& usualStyles()
    {
        // Asked of every system by these two alone: what the usual font is
        // called, and so what else it has, is not known on all of them.
        static const std::vector<TextStyle> styles { { "Regular", 400 }, { "Bold", 700 } };
        return styles;
    }

    int nearestStyle (const std::vector<TextStyle>& styles, int weight)
    {
        const auto nearest = std::min_element (styles.begin(), styles.end(), [weight] (const TextStyle& a, const TextStyle& b)
        {
            return std::abs (a.weight - weight) < std::abs (b.weight - weight);
        });
        return nearest != styles.end() ? (int) std::distance (styles.begin(), nearest) : -1;
    }
}

juce::StringArray getTextFonts()
{
    const std::scoped_lock held (listLock);

    if (! listed)
        listed = findFonts();

    return *listed;
}

void refreshTextFonts()
{
    auto found = findFonts();
    const std::scoped_lock held (listLock);
    listed = std::move (found);
    stylesListed.clear();
}

bool hasTextFont (const juce::String& name)  { return name.isNotEmpty() && getTextFonts().contains (name); }

std::vector<TextStyle> weighTextStyles (const juce::StringArray& styles)
{
    std::vector<TextStyle> weighed;

    for (const auto& style : styles)
        if (const auto weight = weightOf (style); weight > 0)
            weighed.push_back ({ style, weight });

    std::stable_sort (weighed.begin(), weighed.end(), [] (const TextStyle& a, const TextStyle& b) { return a.weight < b.weight; });
    weighed.erase (std::unique (weighed.begin(), weighed.end(), [] (const TextStyle& a, const TextStyle& b) { return a.weight == b.weight; }),
                   weighed.end());
    return weighed;
}

std::vector<TextStyle> getTextStyles (const juce::String& name)
{
    return hasTextFont (name) ? weighTextStyles (getStyleNames (name)) : usualStyles();
}

juce::String chooseTextStyle (const juce::StringArray& styles, int weight)
{
    if (weight != model::VisualLook::defaultWeight)
    {
        const auto weighed = weighTextStyles (styles);

        if (const auto index = nearestStyle (weighed, weight); index >= 0)
            return weighed[(size_t) index].name;
    }

    // Best first. The W numbers are Hiragino's, whose W6 is what the Mac
    // calls bold.
    for (const auto* wanted : { "Bold", "W6", "Semibold", "Semi Bold", "Demi Bold", "DemiBold", "Demi", "W7", "Heavy", "ExtraBold", "Black",
                                "Medium", "W5", "Regular", "Roman", "Book", "Normal", "W4", "W3" })
        if (const auto index = styles.indexOf (juce::String (wanted), true); index >= 0)
            return styles[index];

    for (const auto& style : styles)
        if (! style.containsIgnoreCase ("Italic") && ! style.containsIgnoreCase ("Oblique"))
            return style;

    return styles[0];
}

int findTextStyle (const juce::String& name, int weight)
{
    if (! hasTextFont (name))
        return nearestStyle (usualStyles(), weight);

    // By weight: of two styles of one weight, the list has the first.
    const auto drawn = weightOf (chooseTextStyle (getStyleNames (name), weight));
    const auto styles = getTextStyles (name);
    const auto found = std::find_if (styles.begin(), styles.end(), [drawn] (const TextStyle& style) { return style.weight == drawn; });
    return found != styles.end() ? (int) std::distance (styles.begin(), found) : -1;
}

juce::Font makeTextFont (const juce::String& name, int weight, float height)
{
    if (hasTextFont (name))
        return juce::Font (juce::FontOptions (name, chooseTextStyle (getStyleNames (name), weight), height));

    const bool isBold = usualStyles()[(size_t) nearestStyle (usualStyles(), weight)].weight == 700;
    return juce::Font (juce::FontOptions (height, isBold ? juce::Font::bold : juce::Font::plain));
}

} // namespace carve::visual

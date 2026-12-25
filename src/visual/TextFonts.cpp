#include "TextFonts.h"

#include <mutex>
#include <optional>

namespace carve::visual
{

namespace
{
    std::mutex listLock;
    std::optional<juce::StringArray> listed;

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
}

bool hasTextFont (const juce::String& name)  { return name.isNotEmpty() && getTextFonts().contains (name); }

juce::String chooseTextStyle (const juce::StringArray& styles)
{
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

juce::Font makeTextFont (const juce::String& name, float height)
{
    if (! hasTextFont (name))
        return juce::Font (juce::FontOptions (height, juce::Font::bold));

    return juce::Font (juce::FontOptions (name, chooseTextStyle (juce::Font::findAllTypefaceStyles (name)), height));
}

} // namespace carve::visual

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "plugins/EditorLayouts.h"

namespace carve::app
{

// The interactive help: a page per generator and effect on the web, with the
// type's own editor running beside an article on what it does
// (carve-core/web/www/help). A type has a page when its layout table names
// one (EditorLayout::helpPage).
inline const char* const helpSite = "https://hashrock.github.io/carve-daw/docs/help/";

// The page for a plugin type, or an empty URL when it has none.
inline juce::URL helpPageFor (const juce::String& pluginType)
{
    if (const auto* layout = plugins::findEditorLayout (pluginType); layout != nullptr && layout->helpPage != nullptr)
        return juce::URL (juce::String (helpSite) + layout->helpPage);

    return {};
}

} // namespace carve::app

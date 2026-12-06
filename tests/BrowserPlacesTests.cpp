// The browser's top pane: the app's own places above the user's favourites,
// which of them are shown, and in what order.

#include <catch2/catch_test_macros.hpp>

#include "app/BrowserPlaces.h"

using namespace carve::app::browserplaces;

namespace
{
// Folders of its own under the temp folder, gone again at the end.
struct Folders
{
    Folders()  { root.createDirectory(); }
    ~Folders() { root.deleteRecursively(); }

    juce::File make (const juce::String& name) const
    {
        const auto folder = root.getChildFile (name);
        folder.createDirectory();
        return folder;
    }

    juce::File missing (const juce::String& name) const  { return root.getChildFile (name); }

    juce::File root = juce::File::createTempFile ("carve-browser-places");
};

std::vector<juce::File> foldersOf (const std::vector<Place>& rows)
{
    std::vector<juce::File> result;

    for (const auto& row : rows)
        result.push_back (row.folder);

    return result;
}
} // namespace

TEST_CASE ("The app's places come first, then the favourites in the user's order", "[browser]")
{
    Folders folders;
    const auto content = folders.make ("Content"), library = folders.make ("Sound Library");
    const auto loops = folders.make ("Loops"), drums = folders.make ("Drums");

    const auto result = rows ({ { content, "Factory Content", true }, { library, "Sound Library", true } },
                              { loops, drums });

    CHECK (foldersOf (result) == std::vector { content, library, loops, drums });
    CHECK (result[0].builtIn);
    CHECK (result[1].builtIn);
    CHECK_FALSE (result[2].builtIn);
    CHECK_FALSE (result[3].builtIn);
}

TEST_CASE ("A place shows its own name, a favourite its folder's", "[browser]")
{
    Folders folders;
    const auto content = folders.make ("Content"), loops = folders.make ("Loops");

    const auto result = rows ({ { content, "Factory Content", true } }, { loops });

    CHECK (result[0].getDisplayName() == "Factory Content");
    CHECK (result[1].getDisplayName() == "Loops");
}

TEST_CASE ("A place that is not there is left out; a favourite that is not there stays", "[browser]")
{
    Folders folders;
    const auto library = folders.make ("Sound Library");
    const auto noContent = folders.missing ("Content");
    const auto unplugged = folders.missing ("External/Samples");

    const auto result = rows ({ { noContent, "Factory Content", true }, { library, "Sound Library", true } },
                              { unplugged });

    // A half-built tree has no factory content; a drive comes back.
    CHECK (foldersOf (result) == std::vector { library, unplugged });
}

TEST_CASE ("A favourite that is also a place shows once, as the place", "[browser]")
{
    Folders folders;
    const auto content = folders.make ("Content"), loops = folders.make ("Loops");

    // Favourited before the app had places, or the same folder twice.
    const auto result = rows ({ { content, "Factory Content", true } }, { content, loops, loops });

    CHECK (foldersOf (result) == std::vector { content, loops });
    CHECK (result[0].builtIn);
    CHECK (result[0].getDisplayName() == "Factory Content");
}

TEST_CASE ("Only the places themselves count as built in, not folders inside them", "[browser]")
{
    Folders folders;
    const auto content = folders.make ("Content");
    const auto drums = folders.make ("Content/Drums");
    const std::vector<Place> places { { content, "Factory Content", true } };

    CHECK (isBuiltIn (places, content));
    CHECK_FALSE (isBuiltIn (places, drums));
    CHECK_FALSE (isBuiltIn (places, juce::File()));

    // So the factory kit can still be a favourite of its own.
    CHECK (foldersOf (rows (places, { drums })) == std::vector { content, drums });
}

TEST_CASE ("An empty path is never a row", "[browser]")
{
    Folders folders;
    const auto loops = folders.make ("Loops");

    CHECK (foldersOf (rows ({}, { juce::File(), loops })) == std::vector { loops });
    CHECK (rows ({}, {}).empty());
}

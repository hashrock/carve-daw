// The sound library's list: which of its entries the app will act on. An
// entry decides a folder name, a path inside it, and what is downloaded and
// unpacked there, so the list is held to rules before any of that happens.

#include <catch2/catch_test_macros.hpp>

#include "app/SoundLibraryPack.h"

using carve::app::LibraryCategory;
using carve::app::LibraryKind;
using carve::app::LibraryPack;
namespace library = carve::app::library;

namespace
{
const juce::String goodSha = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";

// An entry as scripts/package-library.py writes it.
juce::DynamicObject::Ptr entry()
{
    juce::DynamicObject::Ptr o = new juce::DynamicObject();
    o->setProperty ("id", "generaluser-gs");
    o->setProperty ("kind", "soundfont");
    o->setProperty ("name", "GeneralUser GS");
    o->setProperty ("nameEn", "GeneralUser GS");
    o->setProperty ("version", "2.0.3-1");
    o->setProperty ("entry", "GeneralUser GS/GeneralUser-GS.sf2");
    o->setProperty ("url", "https://carve-library.hashrock.workers.dev/v1/packs/generaluser-gs/2.0.3-1/generaluser-gs-2.0.3-1.zip");
    o->setProperty ("readmeUrl", "https://carve-library.hashrock.workers.dev/v1/packs/generaluser-gs/2.0.3-1/README.txt");
    o->setProperty ("size", 31'000'000);
    o->setProperty ("installedSize", 32'000'000);
    o->setProperty ("sha256", goodSha);
    return o;
}

std::optional<LibraryPack> with (const juce::Identifier& key, const juce::var& value)
{
    auto o = entry();
    o->setProperty (key, value);
    return LibraryPack::fromVar (juce::var (o.get()));
}

std::optional<LibraryPack> without (const juce::Identifier& key)
{
    auto o = entry();
    o->removeProperty (key);
    return LibraryPack::fromVar (juce::var (o.get()));
}
} // namespace

TEST_CASE ("A well-formed entry is read, and written back the same", "[library]")
{
    const auto pack = LibraryPack::fromVar (juce::var (entry().get()));

    REQUIRE (pack.has_value());
    CHECK (pack->id == "generaluser-gs");
    CHECK (pack->kind == LibraryKind::soundFont);
    CHECK (pack->sha256 == goodSha);
    CHECK (pack->size == 31'000'000);

    // pack.json is this, read back by the same rules when the app starts.
    const auto again = LibraryPack::fromVar (pack->toVar());
    REQUIRE (again.has_value());
    CHECK (again->url == pack->url);
    CHECK (again->readmeUrl == pack->readmeUrl);
    CHECK (again->sha256 == pack->sha256);
    CHECK (again->entry == pack->entry);
}

TEST_CASE ("An SFZ entry is read as one, and a kind this build does not know is dropped", "[library]")
{
    const auto sfz = with ("kind", "sfz");
    REQUIRE (sfz.has_value());
    CHECK (sfz->kind == LibraryKind::sfz);

    const auto again = LibraryPack::fromVar (sfz->toVar());
    REQUIRE (again.has_value());
    CHECK (again->kind == LibraryKind::sfz);

    // Not a voicebank by default: an entry of an unknown kind would install a
    // file where a folder is looked for.
    CHECK_FALSE (with ("kind", "kontakt").has_value());
    CHECK_FALSE (without ("kind").has_value());
}

TEST_CASE ("A pack's category is the one the list names, or else its kind's", "[library]")
{
    const auto guitar = with ("category", "guitar");
    REQUIRE (guitar.has_value());
    CHECK (guitar->category == LibraryCategory::guitar);

    const auto again = LibraryPack::fromVar (guitar->toVar());
    REQUIRE (again.has_value());
    CHECK (again->category == LibraryCategory::guitar);

    // Unnamed, or named by a newer list: by what the pack is, and kept.
    CHECK (without ("category")->category == LibraryCategory::multi);
    CHECK (with ("category", "orchestra")->category == LibraryCategory::multi);

    auto o = entry();
    o->setProperty ("kind", "voicebank");
    CHECK (LibraryPack::fromVar (juce::var (o.get()))->category == LibraryCategory::voice);
    o->setProperty ("kind", "sfz");
    CHECK (LibraryPack::fromVar (juce::var (o.get()))->category == LibraryCategory::other);

    for (const auto category : carve::app::library::allCategories)
        CHECK (carve::app::library::categoryOf (LibraryKind::sfz, carve::app::library::categoryName (category)) == category);
}

TEST_CASE ("An entry without a SHA-256 is dropped", "[library]")
{
    CHECK_FALSE (without ("sha256").has_value());
    CHECK_FALSE (with ("sha256", "").has_value());
    CHECK_FALSE (with ("sha256", goodSha.dropLastCharacters (1)).has_value());
    CHECK_FALSE (with ("sha256", goodSha + "0").has_value());
    CHECK_FALSE (with ("sha256", goodSha.replaceSection (0, 1, "g")).has_value());

    // Either case; it is compared in lower case.
    const auto upper = with ("sha256", goodSha.toUpperCase());
    REQUIRE (upper.has_value());
    CHECK (upper->sha256 == goodSha);
}

TEST_CASE ("A pack is fetched over https only", "[library]")
{
    CHECK_FALSE (without ("url").has_value());
    CHECK_FALSE (with ("url", "").has_value());
    CHECK_FALSE (with ("url", "http://carve-library.hashrock.workers.dev/v1/a.zip").has_value());
    CHECK_FALSE (with ("url", "ftp://example.com/a.zip").has_value());
    CHECK_FALSE (with ("url", "file:///etc/passwd").has_value());
    CHECK_FALSE (with ("url", "/v1/a.zip").has_value());
    CHECK_FALSE (with ("url", "https:///a.zip").has_value());

    CHECK (with ("url", "HTTPS://example.com/a.zip").has_value());
}

TEST_CASE ("Its README is https too, or absent", "[library]")
{
    CHECK (without ("readmeUrl").has_value());
    CHECK (with ("readmeUrl", "").has_value());
    CHECK_FALSE (with ("readmeUrl", "http://example.com/README.txt").has_value());
    CHECK_FALSE (with ("readmeUrl", "file:///etc/passwd").has_value());
}

TEST_CASE ("Plain http is for a library served from this machine", "[library]")
{
    CHECK (library::isAllowedUrl ("http://localhost:8000/v1/a.zip"));
    CHECK (library::isAllowedUrl ("http://LOCALHOST/v1/a.zip"));
    CHECK (library::isAllowedUrl ("http://127.0.0.1:8787/v1/a.zip"));
    CHECK (library::isAllowedUrl ("http://[::1]:8000/v1/a.zip"));

    // Names that only start like it, and a user name in front of a host.
    CHECK_FALSE (library::isAllowedUrl ("http://localhost.example.com/a.zip"));
    CHECK_FALSE (library::isAllowedUrl ("http://127.0.0.1.example.com/a.zip"));
    CHECK_FALSE (library::isAllowedUrl ("http://localhost@example.com/a.zip"));
    CHECK_FALSE (library::isAllowedUrl ("https://localhost@example.com/a.zip"));
    CHECK_FALSE (library::isAllowedUrl ("http://example.com/localhost/a.zip"));
    CHECK_FALSE (library::isAllowedUrl ("https://example.com/a zip"));
}

TEST_CASE ("An id or an entry that could leave the library's folder is dropped", "[library]")
{
    CHECK_FALSE (with ("id", "../evil").has_value());
    CHECK_FALSE (with ("id", "Upper").has_value());
    CHECK_FALSE (with ("id", "").has_value());
    CHECK_FALSE (with ("entry", "../../.bashrc").has_value());
    CHECK_FALSE (with ("entry", "/etc/passwd").has_value());
    CHECK_FALSE (with ("entry", "C:\\x").has_value());
    CHECK_FALSE (with ("version", "").has_value());
    CHECK_FALSE (with ("size", 0).has_value());
}

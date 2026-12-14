#include <catch2/catch_test_macros.hpp>

#include "base/LiveTweaks.h"

using namespace carve::live;

namespace
{
juce::StringArray arguments (const juce::String& source)
{
    juce::StringArray out;

    for (auto& o : findOccurrences (source))
        out.add (o.argument);

    return out;
}

// A source file the test rewrites, and a registry of its own that collects
// what it logs. The modification time is moved by hand after each write, so
// poll() sees the change however fast the test runs.
struct WatchedFile
{
    juce::TemporaryFile temp { ".cpp" };
    Registry registry; // not the global one: each test watches its own file
    juce::StringArray logged;

    explicit WatchedFile (const juce::String& source)
    {
        registry.log = [this] (const juce::String& m) { logged.add (m); };
        write (source);
    }

    juce::File file() const { return temp.getFile(); }
    std::string path() const { return file().getFullPathName().toStdString(); }

    void write (const juce::String& source)
    {
        const auto before = file().getLastModificationTime();
        REQUIRE (file().replaceWithText (source));
        file().setLastModificationTime (before + juce::RelativeTime::seconds (10));
    }
};
} // namespace

TEST_CASE ("LIVE: occurrences are found in order with their lines", "[live]")
{
    const auto found = findOccurrences ("int a = LIVE (12);\n"
                                        "\n"
                                        "float b = LIVE(6.0f), c = 0;\n"
                                        "auto col = juce::Colour (LIVE ( 0xff333333 ));\n");
    REQUIRE (found.size() == 3);
    CHECK (found[0].line == 1);
    CHECK (found[0].argument == "12");
    CHECK (found[1].line == 3);
    CHECK (found[1].argument == "6.0f");
    CHECK (found[2].line == 4);
    CHECK (found[2].argument == " 0xff333333 ");
}

TEST_CASE ("LIVE: comments, strings, the #define and other names are skipped", "[live]")
{
    const auto source = juce::String (
        "#define LIVE(x) (x)\n"
        "#if 0 // LIVE(99)\n"
        "#endif\n"
        "#define CONTINUED \\\n"
        "    LIVE(98)\n"
        "// LIVE(1)\n"
        "/* LIVE(2)\n"
        "   LIVE(3) */\n"
        "auto s = \"LIVE(4)\";\n"
        "auto e = \"\\\"LIVE(5)\";\n"
        "auto r = R\"x(LIVE(6) )\" )x\";\n"
        "auto c = ')';\n"
        "auto n = 1'000 + JUCE_LIVE_CONSTANT (7) + NOT_LIVE (8) + LIVEX (9);\n"
        "auto ok = LIVE (10);\n");

    CHECK (arguments (source) == juce::StringArray { "10" });
    CHECK (findOccurrences (source)[0].line == 14);
}

TEST_CASE ("LIVE: an unclosed LIVE( is not an occurrence", "[live]")
{
    CHECK (arguments ("auto a = LIVE (1);\nauto b = LIVE (2").size() == 1);
}

TEST_CASE ("LIVE: number literals", "[live]")
{
    const auto integer = [] (const char* text) { const auto n = parseNumber (text); REQUIRE (n.has_value()); CHECK (n->isInteger); return n->integer; };
    const auto real = [] (const char* text) { const auto n = parseNumber (text); REQUIRE (n.has_value()); CHECK_FALSE (n->isInteger); return n->real; };

    CHECK (integer ("12") == 12);
    CHECK (integer (" 12 ") == 12);
    CHECK (integer ("-3") == -3);
    CHECK (integer ("- 3") == -3);
    CHECK (integer ("+4") == 4);
    CHECK (integer ("12u") == 12);
    CHECK (integer ("1'000") == 1000);
    CHECK (integer ("0xff333333") == 0xff333333LL);
    CHECK (integer ("0XFF333333u") == 0xff333333LL);

    CHECK (real ("6.0f") == 6.0);
    CHECK (real ("6.5") == 6.5);
    CHECK (real ("-0.25f") == -0.25);
    CHECK (real (".5") == 0.5);
    CHECK (real ("2.") == 2.0);
    CHECK (real ("1e3") == 1000.0);
    CHECK (real ("2.5e-1f") == 0.25);

    for (const auto* bad : { "", "-", "abc", "1.2.3", "0x", "0xzz", "12f", "1e", "a + b", "(12)" })
        CHECK_FALSE (parseNumber (bad).has_value());

    // What the macro hands back: the literal's own type.
    CHECK (Number::of (0xff333333).as<unsigned int>() == 0xff333333u);
    CHECK (Number::of (-7).as<int>() == -7);
    CHECK (Number::of (6.5f).as<float>() == 6.5f);
    CHECK (parseNumber ("16")->as<float>() == 16.0f); // an int written where a float was
}

TEST_CASE ("LIVE: a save that keeps the count updates each slot by index", "[live]")
{
    WatchedFile f ("int a = LIVE (12);\n"
                   "float b = LIVE (6.0f);\n"
                   "unsigned c = LIVE (0xff333333);\n");

    Slot a (f.registry, f.path().c_str(), 1, 12);
    Slot b (f.registry, f.path().c_str(), 2, 6.0f);
    Slot c (f.registry, f.path().c_str(), 3, 0xff333333);

    CHECK_FALSE (f.registry.poll()); // nothing saved yet
    CHECK (a.get<int>() == 12);

    // Lines added above and between: the values still go to the right slots.
    f.write ("// a comment that pushes everything down\n"
             "\n"
             "int a = LIVE (16);\n"
             "int other = 3;\n"
             "float b = LIVE (-2.5f);\n"
             "unsigned c = LIVE (0xff112233);\n");

    CHECK (f.registry.poll());
    CHECK (a.get<int>() == 16);
    CHECK (b.get<float>() == -2.5f);
    CHECK (c.get<unsigned int>() == 0xff112233u);
    CHECK (f.logged.contains ("LIVE: " + f.file().getFileName() + ":3 = 16"));

    // Saved again with the same values: nothing to redraw.
    f.write ("int a = LIVE (16);\nfloat b = LIVE (-2.5f);\nunsigned c = LIVE (0xff112233);\n");
    CHECK_FALSE (f.registry.poll());
}

TEST_CASE ("LIVE: a save that changes the count keeps the values and says so once", "[live]")
{
    WatchedFile f ("int a = LIVE (12);\nint b = LIVE (20);\n");
    Slot a (f.registry, f.path().c_str(), 1, 12);
    Slot b (f.registry, f.path().c_str(), 2, 20);

    f.write ("int x = LIVE (1);\nint a = LIVE (13);\nint b = LIVE (21);\n");
    CHECK_FALSE (f.registry.poll());
    CHECK (f.logged.isEmpty()); // could be a file caught half written: looked at again
    CHECK_FALSE (f.registry.poll());
    CHECK (a.get<int>() == 12);
    CHECK (b.get<int>() == 20);
    CHECK (f.logged.size() == 1);
    CHECK (f.logged[0].contains ("changed shape"));

    f.write ("int x = LIVE (2);\nint a = LIVE (14);\nint b = LIVE (22);\n");
    CHECK_FALSE (f.registry.poll());
    CHECK (f.logged.size() == 1); // once, not on every save

    // Back to the shape it was built with: picked up again.
    f.write ("int a = LIVE (15);\nint b = LIVE (23);\n");
    CHECK (f.registry.poll());
    CHECK (a.get<int>() == 15);
    CHECK (b.get<int>() == 23);
}

TEST_CASE ("LIVE: what can't be watched keeps the built value", "[live]")
{
    WatchedFile f ("int a = LIVE (1); int b = LIVE (2);\nint c = 3;\nint d = LIVE (4);\n");

    Slot twoOnALine (f.registry, f.path().c_str(), 1, 1);
    Slot noLiveThere (f.registry, f.path().c_str(), 2, 3);
    Slot d (f.registry, f.path().c_str(), 3, 4);
    CHECK (f.logged.size() == 2);

    f.write ("int a = LIVE (10); int b = LIVE (20);\nint c = 30;\nint d = LIVE (nonsense);\n");
    CHECK_FALSE (f.registry.poll());
    CHECK (twoOnALine.get<int>() == 1);
    CHECK (noLiveThere.get<int>() == 3);
    CHECK (d.get<int>() == 4); // not a number: the last good value stays
    CHECK (f.logged[f.logged.size() - 1].contains ("can't read"));

    Registry elsewhere;
    juce::StringArray logged;
    elsewhere.log = [&logged] (const juce::String& m) { logged.add (m); };
    Slot missing (elsewhere, "no/such/File.cpp", 1, 5);
    CHECK_FALSE (elsewhere.poll());
    CHECK (missing.get<int>() == 5);
    CHECK (logged.size() == 1);
}

TEST_CASE ("LIVE: a relative __FILE__ is found under the source root", "[live]")
{
    // What ccache's base_dir makes of the path: relative to the build folder.
    const juce::TemporaryFile rootHolder;
    const auto root = rootHolder.getFile();
    const auto source = root.getChildFile ("src/app/Thing.cpp");
    REQUIRE (source.create().wasOk());
    REQUIRE (source.replaceWithText ("int a = LIVE (1);\n"));

    Registry tweaks;
    tweaks.log = nullptr;
    tweaks.setSourceRoot (root);
    Slot a (tweaks, "../src/app/Thing.cpp", 1, 1);

    REQUIRE (source.replaceWithText ("int a = LIVE (2);\n"));
    source.setLastModificationTime (source.getLastModificationTime() + juce::RelativeTime::seconds (10));
    CHECK (tweaks.poll());
    CHECK (a.get<int>() == 2);

    root.deleteRecursively();
}

TEST_CASE ("LIVE: a slot registered after a save starts from the saved value", "[live]")
{
    WatchedFile f ("int a = LIVE (1);\nint b = LIVE (2);\n");
    Slot a (f.registry, f.path().c_str(), 1, 1);

    f.write ("int a = LIVE (1);\nint b = LIVE (7);\n");
    CHECK_FALSE (f.registry.poll()); // b has no slot yet: nothing on screen changed

    // b's call site runs for the first time now, with the literal it was built with.
    Slot b (f.registry, f.path().c_str(), 2, 2);
    CHECK (b.get<int>() == 7);
}

TEST_CASE ("LIVE: the macro returns the literal's type", "[live]")
{
    // Without CARVE_LIVE_TWEAKS the macro is (x); with it, these register
    // with the global registry, whose source root nobody set here.
    registry().log = nullptr;

    const auto i = LIVE (12);
    const auto f = LIVE (6.0f);
    const auto d = LIVE (-0.5);
    const auto u = LIVE (0xff333333);

    STATIC_REQUIRE (std::is_same_v<decltype (i), const int>);
    STATIC_REQUIRE (std::is_same_v<decltype (f), const float>);
    STATIC_REQUIRE (std::is_same_v<decltype (d), const double>);
    STATIC_REQUIRE (std::is_same_v<decltype (u), const unsigned int>);
    CHECK (i == 12);
    CHECK (f == 6.0f);
    CHECK (d == -0.5);
    CHECK (u == 0xff333333u);
}

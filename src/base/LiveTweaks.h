#pragma once

// LIVE(x): a UI constant that a running dev build re-reads from its source.
//
//   auto padding = LIVE (12);
//   auto radius  = LIVE (6.0f);
//   auto colour  = juce::Colour (LIVE (0xff333333));
//
// Edit the number in the .cpp and save: within a fraction of a second the
// running app reads the new value and lays out and repaints every window
// (src/app/LiveTweaksWatcher.h polls the files). No recompile. Adding or
// removing a LIVE() needs a rebuild: until then the file's values stay as
// they were and the log says so once.
//
// Only with CARVE_LIVE_TWEAKS (a CMake option: on for local builds, off on
// CI, for the iPad and the App Store, and in scripts/release.sh). Without it
// LIVE(x) is (x), so the literal in the source is always the shipped value.
//
// Message thread only: the values are plain variables written by the
// watcher's timer. A Debug build asserts it once the watcher is installed.
//
// How a call site is found again: each expansion owns a function-local
// static Slot, registered with __FILE__ and __LINE__. The first slot of a
// file parses it and numbers its LIVE( occurrences in order (comments,
// strings and preprocessor lines skipped); the slot keeps the number of the
// occurrence on its line. After a save the file is parsed again and, if it
// still has as many occurrences, slot n takes occurrence n's value -- so
// lines added or removed elsewhere do not matter. If the count changed there
// is no safe way to pair them up, and nothing is guessed. One LIVE() per line:
// two on one line cannot be told apart by __LINE__, and are not watched.

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <optional>
#include <type_traits>
#include <vector>

namespace carve::live
{
// A literal as written: an integer (decimal or 0x hex, so a colour such as
// 0xff333333 stays exact) or a floating-point number.
struct Number
{
    bool isInteger = true;
    juce::int64 integer = 0;
    double real = 0.0;

    template <typename T>
    static Number of (T v)
    {
        static_assert (std::is_arithmetic_v<T>, "LIVE() takes a number literal");

        if constexpr (std::is_integral_v<T>)
            return { true, static_cast<juce::int64> (v), static_cast<double> (v) };
        else
            return { false, static_cast<juce::int64> (v), static_cast<double> (v) };
    }

    template <typename T>
    T as() const
    {
        return isInteger ? static_cast<T> (integer) : static_cast<T> (real);
    }

    bool operator== (const Number& o) const
    {
        return isInteger == o.isInteger && (isInteger ? integer == o.integer : juce::exactlyEqual (real, o.real));
    }

    bool operator!= (const Number& o) const { return ! (*this == o); }
};

// A number literal with an optional sign, as C++ writes it: 12, -3, 0xff333333,
// 6.0f, .5, 1e-3, 12u. Surrounding whitespace is fine; anything else is not.
inline std::optional<Number> parseNumber (const juce::String& source)
{
    auto s = source.trim().removeCharacters ("'"); // digit separators
    auto negative = false;

    if (s.startsWithChar ('-') || s.startsWithChar ('+'))
    {
        negative = s.startsWithChar ('-');
        s = s.substring (1).trimStart();
    }

    if (s.isEmpty())
        return std::nullopt;

    const auto isHex = s.startsWithIgnoreCase ("0x");

    if (isHex)
    {
        auto digits = s.substring (2);

        while (digits.endsWithChar ('u') || digits.endsWithChar ('U') || digits.endsWithChar ('l') || digits.endsWithChar ('L'))
            digits = digits.dropLastCharacters (1);

        if (digits.isEmpty() || ! digits.containsOnly ("0123456789abcdefABCDEF") || digits.length() > 16)
            return std::nullopt;

        const auto value = digits.getHexValue64();
        return Number::of (negative ? -value : value);
    }

    // Integer suffixes (u, l, ul, ll...) say nothing about the value.
    auto body = s;

    while (body.endsWithChar ('u') || body.endsWithChar ('U') || body.endsWithChar ('l') || body.endsWithChar ('L'))
        body = body.dropLastCharacters (1);

    if (body.isNotEmpty() && body.containsOnly ("0123456789"))
    {
        const auto value = body.getLargeIntValue();
        return Number::of (negative ? -value : value);
    }

    // Floating point: digits, at most one point, an optional exponent, then
    // an optional f / l suffix.
    body = s;

    if (body.endsWithChar ('f') || body.endsWithChar ('F') || body.endsWithChar ('l') || body.endsWithChar ('L'))
        body = body.dropLastCharacters (1);

    const auto mantissa = body.upToFirstOccurrenceOf ("e", false, true);
    auto exponent = body.fromFirstOccurrenceOf ("e", false, true);
    const auto hasExponent = mantissa.length() != body.length();

    if (exponent.startsWithChar ('-') || exponent.startsWithChar ('+'))
        exponent = exponent.substring (1);

    const auto points = mantissa.length() - mantissa.removeCharacters (".").length();
    const auto mantissaDigits = mantissa.removeCharacters (".");

    if (mantissaDigits.isEmpty() || ! mantissaDigits.containsOnly ("0123456789") || points > 1
        || (hasExponent && (exponent.isEmpty() || ! exponent.containsOnly ("0123456789")))
        || (points == 0 && ! hasExponent))
        return std::nullopt;

    const auto value = body.getDoubleValue();
    return Number::of (negative ? -value : value);
}

struct Occurrence
{
    int line = 0;          // 1-based, the line of the L
    juce::String argument; // what is between the parentheses
};

// Every LIVE( in a C++ source, in order. Not inside comments, string or
// character literals (raw strings too), and not on preprocessor lines -- the
// macro's own #define is one. A LIVE whose parentheses never close is left out.
inline std::vector<Occurrence> findOccurrences (const juce::String& source)
{
    std::vector<Occurrence> found;
    const auto text = source.toStdString();
    const auto n = text.size();
    const auto isIdent = [] (char c) { return std::isalnum (static_cast<unsigned char> (c)) != 0 || c == '_'; };

    auto line = 1;
    auto atLineStart = true; // nothing but whitespace yet on this line
    size_t i = 0;

    const auto skipTo = [&] (size_t end)
    {
        for (; i < end && i < n; ++i)
            if (text[i] == '\n')
                ++line;
    };

    while (i < n)
    {
        const auto c = text[i];
        const auto next = i + 1 < n ? text[i + 1] : '\0';

        if (c == '\n')
        {
            ++line;
            ++i;
            atLineStart = true;
            continue;
        }

        if (c == ' ' || c == '\t' || c == '\r')
        {
            ++i;
            continue;
        }

        if (c == '/' && next == '/')
        {
            while (i < n && text[i] != '\n')
                ++i;
            continue;
        }

        if (c == '/' && next == '*')
        {
            const auto end = text.find ("*/", i + 2);
            skipTo (end == std::string::npos ? n : end + 2);
            continue;
        }

        if (c == '#' && atLineStart)
        {
            // The directive and its continuation lines.
            while (i < n && text[i] != '\n')
            {
                if (text[i] == '\\' && i + 1 < n && text[i + 1] == '\n')
                {
                    ++line;
                    i += 2;
                    continue;
                }

                if (text[i] == '/' && i + 1 < n && text[i + 1] == '*')
                {
                    const auto end = text.find ("*/", i + 2);
                    skipTo (end == std::string::npos ? n : end + 2);
                    continue;
                }

                ++i;
            }

            continue;
        }

        atLineStart = false;

        // A ' after a digit or letter is a digit separator (1'000), not a
        // character literal.
        if (c == '"' || (c == '\'' && ! (i > 0 && isIdent (text[i - 1]))))
        {
            ++i;

            while (i < n && text[i] != c && text[i] != '\n')
                i += text[i] == '\\' ? 2 : 1;

            ++i;
            continue;
        }

        if (isIdent (c))
        {
            const auto start = i;

            while (i < n && isIdent (text[i]))
                ++i;

            const auto word = text.substr (start, i - start);

            // A raw string, R"delim( ... )delim", with any encoding prefix:
            // its body may hold quotes and anything else.
            if (i < n && text[i] == '"' && (word == "R" || word == "LR" || word == "uR" || word == "UR" || word == "u8R"))
            {
                const auto open = text.find ('(', i + 1);

                if (open != std::string::npos)
                {
                    const auto closing = ")" + text.substr (i + 1, open - i - 1) + "\"";
                    const auto close = text.find (closing, open);
                    skipTo (close == std::string::npos ? n : close + closing.size());
                    continue;
                }
            }

            if (word != "LIVE")
                continue;

            auto j = i;

            while (j < n && (text[j] == ' ' || text[j] == '\t'))
                ++j;

            if (j >= n || text[j] != '(')
                continue;

            auto depth = 0;
            size_t k = j;

            for (; k < n; ++k)
            {
                if (text[k] == '(')
                    ++depth;
                else if (text[k] == ')' && --depth == 0)
                    break;
            }

            if (k >= n)
                continue;

            found.push_back ({ line, juce::String (text.substr (j + 1, k - j - 1)) });
            skipTo (k + 1);
            continue;
        }

        ++i;
    }

    return found;
}

class Registry;

// One call site's value. A LIVE() expansion holds one as a function-local
// static; tests make their own against their own Registry.
class Slot
{
public:
    template <typename T>
    Slot (Registry& owner, const char* file, int line, T initial);
    ~Slot();

    Slot (const Slot&) = delete;
    Slot& operator= (const Slot&) = delete;

    template <typename T>
    T get() const;

    Number value;

private:
    Registry& registryRef;
};

class Registry
{
public:
    // Where a relative __FILE__ is looked for. ccache's base_dir makes the
    // compiler see paths relative to the build folder ("../src/app/X.cpp"),
    // so they mean nothing at run time without the checkout's root.
    void setSourceRoot (const juce::File& root) { sourceRoot = root; }

    // From now on, reading a value off this thread is a jassert.
    void setMessageThread (juce::Thread::ThreadID id) { messageThread = id; }

    bool isOnMessageThread() const
    {
        return messageThread == nullptr || juce::Thread::getCurrentThreadId() == messageThread;
    }

    // Where the messages go: changes picked up, files that changed shape.
    std::function<void (const juce::String&)> log = [] (const juce::String& m) { juce::Logger::writeToLog (m); };

    void add (Slot& slot, const char* fileName, int line)
    {
        auto& state = fileFor (fileName);
        auto index = -1;

        if (state.watched)
        {
            if (const auto it = state.lines.find (line); it == state.lines.end())
                say (state.name + ":" + juce::String (line) + ": no LIVE( on this line of the source as it is now; rebuild to watch it");
            else if (it->second < 0)
                say (state.name + ":" + juce::String (line) + ": more than one LIVE( on the line; not watched");
            else
                index = it->second;
        }

        // Saved since the file was first read: the source is ahead of the
        // compiled literal.
        if (index >= 0 && state.edited && state.values[(size_t) index].has_value())
            slot.value = *state.values[(size_t) index];

        state.slots.push_back ({ &slot, index });
    }

    void remove (Slot& slot)
    {
        for (auto& entry : files)
            entry.second.slots.erase (std::remove_if (entry.second.slots.begin(), entry.second.slots.end(),
                                               [&slot] (const Watched& w) { return w.slot == &slot; }),
                               entry.second.slots.end());
    }

    // Re-reads every watched file whose modification time moved. True if any
    // value changed, which is when the caller re-lays-out and repaints.
    bool poll()
    {
        auto changed = false;

        for (auto& entry : files)
        {
            auto& state = entry.second;

            if (! state.watched)
                continue;

            // Missing for a moment while an editor saves by renaming.
            if (! state.file.existsAsFile())
                continue;

            const auto modified = state.file.getLastModificationTime();

            if (modified == state.modified)
                continue;

            changed = reread (state, modified) || changed;
        }

        return changed;
    }

private:
    struct Watched
    {
        Slot* slot = nullptr;
        int index = -1; // its occurrence in the file, or -1 if not watched
    };

    struct FileState
    {
        juce::String name; // the file name, for messages
        juce::File file;
        bool watched = false;
        bool edited = false;
        bool shapeReported = false;
        int mismatches = 0;                            // reads in a row with another count
        juce::Time modified;
        size_t count = 0;                              // occurrences when first read
        std::map<int, int> lines;                      // line -> occurrence, -1 for a line with several
        std::vector<std::optional<Number>> values;     // as last read
        std::vector<Watched> slots;
    };

    void say (const juce::String& message) { if (log) log ("LIVE: " + message); }

    juce::File resolve (const juce::String& fileName) const
    {
        if (juce::File::isAbsolutePath (fileName))
            return juce::File (fileName);

        // "../src/app/X.cpp", or deeper if the build folder is: drop leading
        // parts until what is left exists under the root.
        auto parts = juce::StringArray::fromTokens (fileName.replaceCharacter ('\\', '/'), "/", {});
        parts.removeEmptyStrings();

        while (! parts.isEmpty() && sourceRoot != juce::File())
        {
            const auto candidate = sourceRoot.getChildFile (parts.joinIntoString ("/"));

            if (candidate.existsAsFile())
                return candidate;

            parts.remove (0);
        }

        return juce::File::getCurrentWorkingDirectory().getChildFile (fileName);
    }

    FileState& fileFor (const char* fileName)
    {
        const auto key = juce::String (fileName);

        if (const auto it = files.find (key); it != files.end())
            return it->second;

        auto& state = files[key];
        state.file = resolve (key);
        state.name = state.file.getFileName();

        if (! state.file.existsAsFile())
        {
            say ("can't find " + key + " (no source tree here?); its values stay as built");
            return state;
        }

        state.watched = true;
        state.modified = state.file.getLastModificationTime();

        const auto found = findOccurrences (state.file.loadFileAsString());
        state.count = found.size();

        for (size_t i = 0; i < found.size(); ++i)
        {
            const auto [it, isNew] = state.lines.emplace (found[i].line, static_cast<int> (i));

            if (! isNew)
                it->second = -1;

            state.values.push_back (parseNumber (found[i].argument));
        }

        return state;
    }

    bool reread (FileState& state, juce::Time modified)
    {
        const auto found = findOccurrences (state.file.loadFileAsString());

        if (found.size() != state.count)
        {
            // Not taken as read: the next poll reads it again. A file caught
            // half written looks like this once; only a second look in a row
            // is reported, and then once until the shape is back.
            if (state.mismatches++ > 0 && ! state.shapeReported)
            {
                say (state.name + " changed shape (" + juce::String ((int) state.count) + " LIVE() -> "
                     + juce::String ((int) found.size()) + "); rebuild to pick up its changes");
                state.shapeReported = true;
            }

            return false;
        }

        state.modified = modified;
        state.mismatches = 0;
        state.shapeReported = false;
        state.edited = true;

        for (size_t i = 0; i < found.size(); ++i)
        {
            const auto parsed = parseNumber (found[i].argument);

            if (! parsed.has_value() && state.values[i].has_value())
                say (state.name + ":" + juce::String (found[i].line) + ": can't read \"" + found[i].argument.trim()
                     + "\" as a number; keeping the last value");

            if (parsed.has_value())
                state.values[i] = parsed;
        }

        auto changed = false;

        for (auto& w : state.slots)
        {
            if (w.index < 0 || ! state.values[(size_t) w.index].has_value())
                continue;

            const auto& now = *state.values[(size_t) w.index];

            if (now != w.slot->value)
            {
                w.slot->value = now;
                changed = true;
                say (state.name + ":" + juce::String (found[(size_t) w.index].line) + " = " + found[(size_t) w.index].argument.trim());
            }
        }

        return changed;
    }

    juce::File sourceRoot;
    juce::Thread::ThreadID messageThread = nullptr;
    std::map<juce::String, FileState> files;
};

template <typename T>
Slot::Slot (Registry& owner, const char* file, int line, T initial)
    : value (Number::of (initial)), registryRef (owner)
{
    registryRef.add (*this, file, line);
}

inline Slot::~Slot() { registryRef.remove (*this); }

template <typename T>
T Slot::get() const
{
    // LIVE() is for UI code: the watcher writes the value on the message
    // thread with no synchronisation at all.
    jassert (registryRef.isOnMessageThread());
    return value.as<T>();
}

// The one the LIVE() macro registers with. A function-local static, so it is
// made before -- and outlives -- the first slot's static.
inline Registry& registry()
{
    static Registry instance;
    return instance;
}
} // namespace carve::live

#if CARVE_LIVE_TWEAKS
 // A lambda per expansion, so each call site has a static of its own; the
 // literal goes in as an argument (no capture), which works at namespace scope
 // and in member initialisers too. The result has the literal's type.
 #define LIVE(x)                                                                              \
     ([] (auto carveLiveInitial_) {                                                           \
         static ::carve::live::Slot carveLiveSlot_ (::carve::live::registry(), __FILE__,      \
                                                    __LINE__, carveLiveInitial_);             \
         return carveLiveSlot_.get<decltype (carveLiveInitial_)>();                           \
     } (x))
#else
 #define LIVE(x) (x)
#endif

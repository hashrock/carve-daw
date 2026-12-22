#include "SfzFile.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <utility>

namespace carve::kernels::sfz
{

namespace
{
    // How deep #include may nest: a file that includes itself stops here.
    constexpr int maxIncludeDepth = 8;

    // The longest line a #define may expand to, and the most text a file
    // and its #includes may come to (the largest libraries are a few MB).
    constexpr int maxLineLength = 1 << 16;
    constexpr size_t maxTextRead = 16u << 20;

    using Opcodes = std::vector<std::pair<juce::String, juce::String>>;

    bool isIdentifierChar (juce::juce_wchar c) noexcept
    {
        return juce::CharacterFunctions::isLetterOrDigit (c) || c == '_' || c == '$';
    }

    // The text with its /* */ comments gone (line comments are taken off
    // line by line: a path may hold a slash, never two).
    juce::String withoutBlockComments (const juce::String& text)
    {
        juce::String out;
        out.preallocateBytes (text.getNumBytesAsUTF8());
        auto p = text.getCharPointer();

        while (! p.isEmpty())
        {
            if (*p == '/' && p[1] == '*')
            {
                p += 2;
                while (! p.isEmpty() && ! (*p == '*' && p[1] == '/'))
                    ++p;
                if (! p.isEmpty())
                    p += 2;
                out << ' ';
                continue;
            }

            out << *p;
            ++p;
        }

        return out;
    }

    juce::String withoutLineComment (const juce::String& line)
    {
        const auto at = line.indexOf ("//");
        return at >= 0 ? line.substring (0, at) : line;
    }

    // Splits the text into lines, the #defines applied and the #includes
    // read in their place.
    struct Preprocessor
    {
        const IncludeReader& readInclude;
        std::vector<std::pair<juce::String, juce::String>> defines;   // longest name first
        juce::StringArray lines;

        // How much text has been read, includes and all: a file that
        // includes itself many times over would otherwise grow as a power.
        size_t textRead = 0;

        void define (const juce::String& name, const juce::String& value)
        {
            for (auto& d : defines)
                if (d.first == name)
                {
                    d.second = value;
                    return;
                }

            defines.emplace_back (name, value);
            std::stable_sort (defines.begin(), defines.end(), [] (const auto& a, const auto& b)
            {
                return a.first.length() > b.first.length();
            });
        }

        juce::String substitute (juce::String line) const
        {
            if (! line.containsChar ('$'))
                return line;

            for (const auto& [name, value] : defines)
            {
                line = line.replace (name, value);

                // A define of defines can double a line at every step: past
                // any real line's length, it is not one.
                if (line.length() > maxLineLength)
                    return {};
            }

            return line;
        }

        void read (const juce::String& text, int depth)
        {
            textRead += text.getNumBytesAsUTF8();
            if (textRead > maxTextRead)
                return;

            for (auto line : juce::StringArray::fromLines (withoutBlockComments (text)))
            {
                line = withoutLineComment (line).trim();

                if (line.startsWith ("#define"))
                {
                    const auto rest = line.substring (7).trim();
                    const auto name = rest.upToFirstOccurrenceOf (" ", false, false).trim();
                    if (name.startsWithChar ('$'))
                        define (name, rest.fromFirstOccurrenceOf (" ", false, false).trim());
                    continue;
                }

                if (line.startsWith ("#include"))
                {
                    const auto path = substitute (line.substring (8).trim()).unquoted().trim();
                    if (depth < maxIncludeDepth && readInclude != nullptr && path.isNotEmpty())
                        if (const auto included = readInclude (path.replaceCharacter ('\\', '/')))
                            read (*included, depth + 1);
                    continue;
                }

                if (line.isNotEmpty())
                    lines.add (substitute (line));
            }
        }
    };

    // A line as code points: juce::String indexes UTF-8 from its start, so
    // walking one by index would be quadratic in the line's length.
    using Codes = std::u32string;

    Codes codesOf (const juce::String& line)
    {
        Codes codes;
        for (auto p = line.getCharPointer(); ! p.isEmpty(); ++p)
            codes.push_back ((char32_t) *p);
        return codes;
    }

    juce::String textOf (const Codes& codes, size_t from, size_t to)
    {
        juce::String text;
        for (auto i = from; i < to && i < codes.size(); ++i)
            text << juce::String::charToString ((juce::juce_wchar) codes[i]);
        return text;
    }

    bool isSpace (char32_t c) noexcept  { return juce::CharacterFunctions::isWhitespace ((juce::juce_wchar) c); }

    // Where an opcode's value ends: at the next "name=" or "<header>" on the
    // line, or the line's end. Values may hold spaces (a sample's path, a
    // label), so the next opcode is the only reliable end.
    size_t valueEnd (const Codes& line, size_t from)
    {
        const auto length = line.size();

        for (auto i = from; i < length; ++i)
        {
            if (! isSpace (line[i]))
                continue;

            auto j = i;
            while (j < length && isSpace (line[j]))
                ++j;

            if (j < length && line[j] == U'<')
                return i;

            auto k = j;
            while (k < length && isIdentifierChar ((juce::juce_wchar) line[k]))
                ++k;

            if (k > j && k < length && line[k] == U'=')
                return i;

            // Past the run of spaces and the word after it: neither starts
            // anything, and looking at them again would only repeat this.
            i = k > j ? k - 1 : j - 1;
        }

        return length;
    }

    struct Header
    {
        juce::String name;
        Opcodes opcodes;
    };

    // Each header in turn with the opcodes that follow it. Opcodes before the
    // first header belong to an unnamed one, treated as a region's.
    std::vector<Header> tokenize (const juce::StringArray& lines)
    {
        std::vector<Header> headers;

        for (const auto& text : lines)
        {
            const auto line = codesOf (text);
            const auto length = line.size();
            size_t i = 0;

            while (i < length)
            {
                if (isSpace (line[i]))
                {
                    ++i;
                    continue;
                }

                if (line[i] == U'<')
                {
                    const auto close = line.find (U'>', i);
                    if (close == Codes::npos)
                        break;
                    headers.push_back ({ textOf (line, i + 1, close).trim().toLowerCase(), {} });
                    i = close + 1;
                    continue;
                }

                const auto equals = line.find (U'=', i);
                if (equals == Codes::npos)
                    break;

                const auto name = textOf (line, i, equals).trim();
                const auto end = valueEnd (line, equals + 1);
                const auto value = textOf (line, equals + 1, end).trim();

                if (headers.empty())
                    headers.push_back ({ {}, {} });

                if (name.isNotEmpty())
                    headers.back().opcodes.emplace_back (name.toLowerCase(), value);

                i = end;
            }
        }

        return headers;
    }

    float toFloat (const juce::String& s)  { return s.trim().getFloatValue(); }
    int toInt (const juce::String& s)      { return s.trim().getIntValue(); }
    juce::int64 toInt64 (const juce::String& s)  { return s.trim().getLargeIntValue(); }

    // The controller number at the end of an opcode such as "locc64", or -1.
    int controllerSuffix (const juce::String& name, const char* prefix)
    {
        if (! name.startsWith (prefix))
            return -1;

        const auto digits = name.substring ((int) std::strlen (prefix));
        if (digits.isEmpty() || ! digits.containsOnly ("0123456789"))
            return -1;

        const auto cc = digits.getIntValue();
        return cc >= 0 && cc < 128 ? cc : -1;
    }

    ControllerRange& controllerOf (Region& region, int cc)
    {
        for (auto& range : region.controllers)
            if (range.cc == cc)
                return range;

        region.controllers.push_back ({ cc, 0, 127 });
        return region.controllers.back();
    }

    struct Reader
    {
        Instrument instrument;
        juce::String defaultPath;
        int noteOffset = 0;
        std::map<int, juce::String> labels;   // sw_label, by switch key

        int key (const juce::String& value) const  { return parseKey (value, noteOffset); }

        void unsupported (const juce::String& what)
        {
            instrument.unsupported.addIfNotAlreadyThere (what);
        }

        void control (const Opcodes& opcodes)
        {
            for (const auto& [name, value] : opcodes)
            {
                if (name == "default_path")
                    defaultPath = value.replaceCharacter ('\\', '/');
                else if (name == "note_offset")
                    noteOffset += toInt (value);
                else if (name == "octave_offset")
                    noteOffset += 12 * toInt (value);
                else if (const auto cc = controllerSuffix (name, "set_cc"); cc >= 0)
                    instrument.initialControllers[(size_t) cc] = juce::jlimit (0, 127, toInt (value));
                else if (name.startsWith ("label_cc") || name.startsWith ("label_key"))
                    continue;   // names for a UI of controllers this reader does not draw
                else
                    unsupported (name);
            }
        }

        // One opcode onto a region. Headers above a region (global, master,
        // group) are applied the same way, in turn, before its own.
        void apply (Region& r, const juce::String& name, const juce::String& value)
        {
            if (name == "sample")
            {
                r.sample = (defaultPath + value.replaceCharacter ('\\', '/')).trim();
                while (r.sample.startsWith ("./"))
                    r.sample = r.sample.substring (2);
            }
            else if (name == "lokey")            r.loKey = key (value);
            else if (name == "hikey")            r.hiKey = key (value);
            else if (name == "key")              { r.loKey = r.hiKey = r.keyCenter = key (value); }
            else if (name == "lovel")            r.loVel = toInt (value);
            else if (name == "hivel")            r.hiVel = toInt (value);
            else if (name == "pitch_keycenter")  r.keyCenter = key (value);
            else if (name == "pitch_keytrack")   r.keyTrack = toFloat (value);
            else if (name == "transpose")        r.transpose = toInt (value);
            else if (name == "tune" || name == "pitch")  r.tune = toFloat (value);
            else if (name == "bend_up")          r.bendUp = toFloat (value);
            else if (name == "bend_down")        r.bendDown = toFloat (value);
            else if (name == "volume" || name == "gain")  r.volume = toFloat (value);
            else if (name == "amplitude")        r.amplitude = toFloat (value);
            else if (name == "pan")              r.pan = toFloat (value);
            else if (name == "amp_veltrack")     r.ampVelTrack = toFloat (value);
            else if (name == "offset")           r.offset = toInt64 (value);
            else if (name == "end")              r.end = toInt64 (value);
            else if (name == "loop_mode" || name == "loopmode")
            {
                r.loopMode = value == "no_loop"           ? LoopMode::noLoop
                           : value == "one_shot"          ? LoopMode::oneShot
                           : value == "loop_continuous"   ? LoopMode::loopContinuous
                           : value == "loop_sustain"      ? LoopMode::loopSustain
                                                          : LoopMode::unset;
            }
            else if (name == "loop_start" || name == "loopstart")  r.loopStart = toInt64 (value);
            else if (name == "loop_end" || name == "loopend")      r.loopEnd = toInt64 (value);
            else if (name == "ampeg_delay")      r.amp.delay = toFloat (value);
            else if (name == "ampeg_attack")     r.amp.attack = toFloat (value);
            else if (name == "ampeg_hold")       r.amp.hold = toFloat (value);
            else if (name == "ampeg_decay")      r.amp.decay = toFloat (value);
            else if (name == "ampeg_sustain")    r.amp.sustain = toFloat (value);
            else if (name == "ampeg_release")    r.amp.release = toFloat (value);
            else if (name == "trigger")
            {
                r.trigger = value == "release" || value == "release_key" ? Trigger::release
                          : value == "first"                             ? Trigger::first
                          : value == "legato"                            ? Trigger::legato
                                                                         : Trigger::attack;
            }
            else if (name == "seq_length")       r.seqLength = juce::jmax (1, toInt (value));
            else if (name == "seq_position")     r.seqPosition = juce::jmax (1, toInt (value));
            else if (name == "lorand")           r.loRand = toFloat (value);
            else if (name == "hirand")           r.hiRand = toFloat (value);
            else if (name == "sw_last")          r.swLast = key (value);
            else if (name == "sw_down")          r.swDown = key (value);
            else if (name == "sw_up")            r.swUp = key (value);
            else if (name == "sw_previous")      r.swPrevious = key (value);
            else if (name == "sw_lokey")         instrument.swLoKey = key (value);
            else if (name == "sw_hikey")         instrument.swHiKey = key (value);
            else if (name == "sw_default")       instrument.swDefault = key (value);
            else if (name == "sw_label")
            {
                if (r.swLast >= 0)
                    labels[r.swLast] = value;
                else
                    pendingLabel = value;
            }
            else if (name == "group")            r.group = toInt (value);
            else if (name == "off_by")           r.offBy = toInt (value);
            else if (name == "off_mode")         r.offMode = value == "normal" ? OffMode::normal : OffMode::fast;
            else if (const auto lo = controllerSuffix (name, "locc"); lo >= 0)
                controllerOf (r, lo).lo = toInt (value);
            else if (const auto hi = controllerSuffix (name, "hicc"); hi >= 0)
                controllerOf (r, hi).hi = toInt (value);
            else if (name == "lochan" || name == "hichan" || name == "polyphony" || name == "note_polyphony")
                return;   // one channel; voices are capped by the player
            else
                unsupported (name);
        }

        // Every value inside the range the format gives it (and finite), so
        // the player can trust what it reads: a tune of 1e30 cents would
        // otherwise step a voice to infinity.
        static void clampToRanges (Region& r)
        {
            const auto within = [] (float value, float lo, float hi, float fallback)
            {
                return std::isfinite (value) ? juce::jlimit (lo, hi, value) : fallback;
            };

            r.loKey = juce::jlimit (0, 127, r.loKey);
            r.hiKey = juce::jlimit (0, 127, r.hiKey);
            r.loVel = juce::jlimit (0, 127, r.loVel);
            r.hiVel = juce::jlimit (0, 127, r.hiVel);
            r.keyCenter = juce::jlimit (0, 127, r.keyCenter);
            r.keyTrack = within (r.keyTrack, -1200.0f, 1200.0f, 100.0f);
            r.transpose = juce::jlimit (-127, 127, r.transpose);
            r.tune = within (r.tune, -9600.0f, 9600.0f, 0.0f);
            r.bendUp = within (r.bendUp, -9600.0f, 9600.0f, 200.0f);
            r.bendDown = within (r.bendDown, -9600.0f, 9600.0f, -200.0f);
            r.volume = within (r.volume, -144.0f, 24.0f, 0.0f);
            r.amplitude = within (r.amplitude, 0.0f, 100.0f, 100.0f);
            r.pan = within (r.pan, -100.0f, 100.0f, 0.0f);
            r.ampVelTrack = within (r.ampVelTrack, -100.0f, 100.0f, 100.0f);
            // Frames: no file is longer than this, and adding one to it
            // must not overflow.
            constexpr juce::int64 maxFrame = juce::int64 (1) << 40;
            r.offset = juce::jlimit<juce::int64> (0, maxFrame, r.offset);
            for (auto* frame : { &r.end, &r.loopStart, &r.loopEnd })
                *frame = *frame < 0 ? -1 : juce::jmin (maxFrame, *frame);
            r.loRand = within (r.loRand, 0.0f, 1.0f, 0.0f);
            r.hiRand = within (r.hiRand, 0.0f, 1.0f, 1.0f);

            // Envelope times past a minute and a half are a typo, not a sound.
            for (auto* seconds : { &r.amp.delay, &r.amp.attack, &r.amp.hold, &r.amp.decay, &r.amp.release })
                *seconds = within (*seconds, 0.0f, 100.0f, 0.0f);
            r.amp.sustain = within (r.amp.sustain, 0.0f, 100.0f, 100.0f);
        }

        // A label written before the sw_last it names (sw_label=Mute sw_last=c1).
        juce::String pendingLabel;

        void addRegion (const std::vector<const Opcodes*>& levels)
        {
            Region r;
            pendingLabel = {};

            for (const auto* level : levels)
                for (const auto& [name, value] : *level)
                {
                    apply (r, name, value);

                    if (name == "sw_last" && pendingLabel.isNotEmpty())
                        labels[r.swLast] = std::exchange (pendingLabel, {});
                }

            clampToRanges (r);

            if (r.sample.isEmpty())
                return;

            // "*sine", "*silence" and the rest are the player's own
            // generators, not files.
            if (r.sample.startsWithChar ('*'))
            {
                unsupported ("sample=" + r.sample);
                return;
            }

            instrument.regions.push_back (std::move (r));
        }

        void finish()
        {
            std::vector<int> keys;
            for (const auto& r : instrument.regions)
                if (r.swLast >= 0 && std::find (keys.begin(), keys.end(), r.swLast) == keys.end())
                    keys.push_back (r.swLast);

            std::sort (keys.begin(), keys.end());

            for (const auto k : keys)
            {
                const auto found = labels.find (k);
                instrument.articulations.push_back ({ k, found != labels.end() ? found->second : juce::String() });
            }
        }
    };
} // namespace

juce::StringArray Instrument::samplePaths() const
{
    juce::StringArray paths;
    for (const auto& r : regions)
        paths.addIfNotAlreadyThere (r.sample);
    return paths;
}

bool Instrument::isSwitchKey (int key) const noexcept
{
    if (swLoKey >= 0 && swHiKey >= 0)
        return key >= swLoKey && key <= swHiKey;

    return std::any_of (articulations.begin(), articulations.end(), [key] (const Articulation& a) { return a.key == key; });
}

int Instrument::initialSwitch() const noexcept
{
    if (swDefault >= 0)
        return swDefault;

    return articulations.empty() ? -1 : articulations.front().key;
}

int parseKey (const juce::String& text, int noteOffset)
{
    const auto s = text.trim().toLowerCase();
    if (s.isEmpty())
        return -1;

    if (s.containsOnly ("-0123456789"))
        return juce::jlimit (-1, 127, s.getIntValue() + noteOffset);

    static constexpr int semitones[] = { 9, 11, 0, 2, 4, 5, 7 };   // a b c d e f g
    const auto letter = s[0];
    if (letter < 'a' || letter > 'g')
        return -1;

    int note = semitones[letter - 'a'];
    int i = 1;

    if (s[i] == '#')       { ++note; ++i; }
    else if (s[i] == 'b' && s.length() > 2)  { --note; ++i; }

    const auto octave = s.substring (i);
    if (octave.isEmpty() || ! octave.containsOnly ("-0123456789"))
        return -1;

    // c4 is 60: octave -1 starts at 0.
    const auto number = (octave.getIntValue() + 1) * 12 + note + noteOffset;
    return number >= 0 && number <= 127 ? number : -1;
}

Instrument parse (const juce::String& text, const IncludeReader& readInclude)
{
    Preprocessor pre { readInclude, {}, {}, 0 };
    pre.read (text, 0);

    Reader reader;
    Opcodes global, master, group;

    for (const auto& header : tokenize (pre.lines))
    {
        if (header.name == "control")
            reader.control (header.opcodes);
        else if (header.name == "global")
        {
            global = header.opcodes;
            master.clear();
            group.clear();
        }
        else if (header.name == "master")
        {
            master = header.opcodes;
            group.clear();
        }
        else if (header.name == "group")
            group = header.opcodes;
        else if (header.name == "region" || header.name.isEmpty())
            reader.addRegion ({ &global, &master, &group, &header.opcodes });
        else
            reader.unsupported ("<" + header.name + ">");
    }

    reader.finish();
    return std::move (reader.instrument);
}

} // namespace carve::kernels::sfz

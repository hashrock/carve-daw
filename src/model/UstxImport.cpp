#include "UstImport.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <map>
#include <utility>

#include "voice/Voicebank.h"

namespace carve::voice::ust
{

namespace
{
    constexpr double ticksPerBeat = 480.0;                       // OpenUtau's, whatever `resolution:` says
    constexpr double maxTicks = ticksPerBeat * 4.0 * 10000.0;    // as UstImport.cpp's maxLengthTicks

    //==============================================================================
    // As much of YAML as a .ustx is written in: mappings and lists by their
    // indentation, or in braces and brackets on one line, and scalars plain,
    // quoted or as a block. No anchors, no tags, no documents. What it does
    // not understand it steps over, so a field some later version adds costs
    // that field and nothing else.
    struct Node
    {
        // Defined once Node is complete, below: defaulted in here, clang asks
        // libstdc++'s std::pair whether it can copy a Node that is not yet one.
        Node();
        Node (const Node&);
        Node (Node&&) noexcept;
        Node& operator= (const Node&);
        Node& operator= (Node&&) noexcept;
        ~Node();

        juce::String scalar;
        std::vector<std::pair<juce::String, Node>> fields;
        std::vector<Node> items;

        const Node& operator[] (const char* key) const
        {
            static const Node none;
            const auto found = std::find_if (fields.begin(), fields.end(), [key] (const auto& f) { return f.first == key; });
            return found != fields.end() ? found->second : none;
        }

        bool has (const char* key) const
        {
            return std::any_of (fields.begin(), fields.end(), [key] (const auto& f) { return f.first == key; });
        }

        double number (double otherwise = 0.0) const
        {
            const auto value = scalar.isNotEmpty() ? scalar.getDoubleValue() : otherwise;
            return std::isfinite (value) ? value : otherwise;
        }
    };

    Node::Node() = default;
    Node::Node (const Node&) = default;
    Node::Node (Node&&) noexcept = default;
    Node& Node::operator= (const Node&) = default;
    Node& Node::operator= (Node&&) noexcept = default;
    Node::~Node() = default;

    class YamlReader
    {
    public:
        explicit YamlReader (const juce::String& text)
        {
            for (const auto& line : juce::StringArray::fromLines (text))
            {
                const auto content = line.trimStart();

                if (content.isEmpty() || content.startsWithChar ('#') || content == "---")
                    continue;

                lines.push_back ({ line.length() - content.length(), content.trimEnd() });
            }
        }

        Node read()
        {
            return lines.empty() ? Node() : readBlock (0);
        }

    private:
        struct Line
        {
            int indent;
            juce::String content;
        };

        // Nothing OpenUtau writes is ten deep; past this it is a file made to
        // run the stack out.
        static constexpr int maxDepth = 32;

        static bool isItem (const juce::String& content)  { return content == "-" || content.startsWith ("- "); }

        Node readBlock (int depth)
        {
            Node node;
            const auto indent = lines[at].indent;

            if (depth > maxDepth)
            {
                skipDeeperThan (indent - 1);
                return node;
            }

            if (isItem (lines[at].content))
            {
                while (at < lines.size() && lines[at].indent == indent && isItem (lines[at].content))
                    node.items.push_back (readItem (depth));

                return node;
            }

            while (at < lines.size() && lines[at].indent == indent && ! isItem (lines[at].content))
            {
                const auto content = lines[at].content;
                const auto colon = endOfKey (content);

                if (colon < 0)
                {
                    // A scalar of its own, or a line that is neither.
                    ++at;

                    if (node.fields.empty() && node.scalar.isEmpty())
                        node = readValue (content, indent, depth);

                    continue;
                }

                ++at;
                auto value = readValue (content.substring (colon + 1).trimStart(), indent, depth);
                node.fields.emplace_back (unquoted (content.substring (0, colon).trim()), std::move (value));
            }

            skipDeeperThan (indent);
            return node;
        }

        Node readItem (int depth)
        {
            auto& line = lines[at];
            const auto rest = line.content.substring (1).trimStart();
            const auto indent = line.indent;

            // "- key: value" starts a mapping whose other fields line up
            // under that key: the line is read again as its first.
            if (rest.isNotEmpty() && (isItem (rest) || endOfKey (rest) >= 0))
            {
                line.indent += line.content.length() - rest.length();
                line.content = rest;
                return readBlock (depth + 1);
            }

            ++at;
            return readValue (rest, indent, depth);
        }

        // What follows a key or a dash, with `at` already past its line.
        Node readValue (juce::String value, int indent, int depth)
        {
            Node node;

            if (value.isEmpty())
            {
                // On the lines under it: further in, or a list level with it.
                if (at < lines.size() && (lines[at].indent > indent || (lines[at].indent == indent && isItem (lines[at].content))))
                    return readBlock (depth + 1);

                return node;
            }

            const auto first = value[0];

            if (first == '|' || first == '>')
            {
                juce::StringArray block;

                while (at < lines.size() && lines[at].indent > indent)
                    block.add (lines[at++].content);

                node.scalar = block.joinIntoString (first == '|' ? "\n" : " ");
                return node;
            }

            // A brace, bracket or quote still open at the end of its line
            // goes on over the next ones.
            if (first == '{' || first == '[' || first == '"' || first == '\'')
            {
                juce::StringArray parts { value };

                for (auto state = openAfter (value, {}); state.isOpen() && at < lines.size() && lines[at].indent > indent; ++at)
                {
                    state = openAfter (lines[at].content, state);
                    parts.add (lines[at].content);
                }

                value = parts.joinIntoString (" ");
                auto p = value.getCharPointer();
                return readFlow (p, depth + 1);
            }

            while (at < lines.size() && lines[at].indent > indent)
                value << ' ' << lines[at++].content;

            if (const auto comment = value.indexOf (" #"); comment >= 0)
                value = value.substring (0, comment);

            node.scalar = value.trim();
            return node;
        }

        void skipDeeperThan (int indent)
        {
            while (at < lines.size() && lines[at].indent > indent)
                ++at;
        }

        // Where a "key:" ends, or -1 for a line that has none.
        static int endOfKey (const juce::String& content)
        {
            auto p = content.getCharPointer();
            juce::juce_wchar quote = 0;

            if (*p == '{' || *p == '[')
                return -1;

            if (*p == '"' || *p == '\'')
                quote = p.getAndAdvance();

            for (int i = quote != 0 ? 1 : 0; ! p.isEmpty(); ++i)
            {
                const auto c = p.getAndAdvance();

                if (quote != 0)
                {
                    if (c == quote)
                        quote = 0;
                }
                else if (c == ':' && (p.isEmpty() || *p == ' '))
                {
                    return i;
                }
            }

            return -1;
        }

        struct Open
        {
            int brackets = 0;
            juce::juce_wchar quote = 0;
            bool isOpen() const  { return brackets > 0 || quote != 0; }
        };

        static Open openAfter (const juce::String& content, Open open)
        {
            for (auto p = content.getCharPointer(); ! p.isEmpty();)
            {
                const auto c = p.getAndAdvance();

                if (open.quote != 0)
                {
                    if (c == '\\' && open.quote == '"' && ! p.isEmpty())
                        ++p;
                    else if (c == open.quote)
                        open.quote = 0;
                }
                else if (c == '"' || c == '\'')     open.quote = c;
                else if (c == '{' || c == '[')      ++open.brackets;
                else if (c == '}' || c == ']')      --open.brackets;
            }

            return open;
        }

        static juce::String unquoted (const juce::String& text)
        {
            if (! text.startsWithChar ('"') && ! text.startsWithChar ('\''))
                return text;

            auto p = text.getCharPointer();
            return readQuoted (p);
        }

        static juce::String readQuoted (juce::String::CharPointerType& p)
        {
            const auto quote = p.getAndAdvance();
            juce::String out;

            while (! p.isEmpty())
            {
                const auto c = p.getAndAdvance();

                if (c == quote)
                {
                    // '' inside single quotes is one of them.
                    if (quote != '\'' || *p != '\'')
                        break;

                    ++p;
                    out << '\'';
                }
                else if (c == '\\' && quote == '"' && ! p.isEmpty())
                {
                    out << readEscape (p);
                }
                else
                {
                    out << c;
                }
            }

            return out;
        }

        static juce::String readEscape (juce::String::CharPointerType& p)
        {
            const auto c = p.getAndAdvance();

            if (const int digits = c == 'x' ? 2 : c == 'u' ? 4 : c == 'U' ? 8 : 0; digits > 0)
            {
                juce::uint32 code = 0;

                for (int i = 0; i < digits && juce::CharacterFunctions::getHexDigitValue (*p) >= 0; ++i)
                    code = code * 16 + (juce::uint32) juce::CharacterFunctions::getHexDigitValue (p.getAndAdvance());

                const auto isCharacter = code > 0 && code < 0x110000 && (code < 0xd800 || code > 0xdfff);
                return isCharacter ? juce::String::charToString ((juce::juce_wchar) code) : juce::String();
            }

            return c == 'n' ? "\n" : c == 't' ? "\t" : juce::String::charToString (c);
        }

        Node readFlow (juce::String::CharPointerType& p, int depth)
        {
            Node node;
            p = p.findEndOfWhitespace();

            if (depth > maxDepth)
            {
                while (! p.isEmpty())
                    ++p;

                return node;
            }

            if (*p == '{' || *p == '[')
            {
                const auto isMap = p.getAndAdvance() == '{';
                const juce::juce_wchar closing = isMap ? '}' : ']';

                for (;;)
                {
                    p = p.findEndOfWhitespace();

                    if (p.isEmpty())
                        return node;

                    if (*p == closing)
                    {
                        ++p;
                        return node;
                    }

                    if (*p == ',' || *p == '}' || *p == ']')
                    {
                        ++p;
                        continue;
                    }

                    auto value = readFlow (p, depth + 1);
                    p = p.findEndOfWhitespace();

                    if (isMap)
                    {
                        const auto key = value.scalar;
                        value = {};

                        if (*p == ':')
                        {
                            ++p;
                            p = p.findEndOfWhitespace();

                            if (*p != ',' && *p != '}')
                                value = readFlow (p, depth + 1);
                        }

                        node.fields.emplace_back (key, std::move (value));
                    }
                    else
                    {
                        // "[a: b]", a mapping of one: nothing here is written so.
                        if (*p == ':')
                            ++p;

                        node.items.push_back (std::move (value));
                    }
                }
            }

            if (*p == '"' || *p == '\'')
            {
                node.scalar = readQuoted (p);
                return node;
            }

            const auto start = p;

            while (! p.isEmpty() && *p != ',' && *p != '}' && *p != ']' && *p != '{' && *p != '[')
            {
                if (*p == ':' && (p[1] == ' ' || p[1] == 0))
                    break;

                ++p;
            }

            node.scalar = juce::String (start, p).trim();
            return node;
        }

        std::vector<Line> lines;
        size_t at = 0;
    };

    //==============================================================================
    double ticksOf (const Node& node)  { return juce::jlimit (0.0, maxTicks, node.number()); }

    // OpenUtau's names for how a pitch point's line leaves it, as UTAU's PBM
    // letters.
    char shapeOf (const juce::String& name)
    {
        return name == "l" ? 's' : name == "o" ? 'r' : name == "i" ? 'j' : (char) 0;
    }

    // `colours`: the track's voice_color_names, which a note's voice colour
    // (CLR) is a place in.
    ImportedUst::Note readNote (const Node& from, double partTick, const std::vector<Node>& colours)
    {
        ImportedUst::Note note;
        note.start = (partTick + ticksOf (from["position"])) / ticksPerBeat;
        note.length = ticksOf (from["duration"]) / ticksPerBeat;
        note.pitch = (int) juce::jlimit (0.0, 127.0, from["tone"].number (60.0));
        note.lyric = from["lyric"].scalar.trim();
        note.velocity = 100;

        for (const auto& point : from["pitch"]["data"].items)
            note.pitchPoints.push_back ({ point["x"].number(), point["y"].number() / 10.0, shapeOf (point["shape"].scalar) });

        // A line is read left to right; one whose points are not in that
        // order says nothing that can be drawn.
        std::stable_sort (note.pitchPoints.begin(), note.pitchPoints.end(),
                          [] (const auto& a, const auto& b) { return a.ms < b.ms; });

        const auto& vibrato = from["vibrato"];

        if (vibrato["length"].number() > 0.0 && vibrato["depth"].number() > 0.0)
            note.vibrato = ImportedUst::Vibrato { vibrato["length"].number(), vibrato["period"].number (175.0), vibrato["depth"].number(),
                                                  vibrato["in"].number(), vibrato["out"].number(), vibrato["shift"].number(),
                                                  vibrato["drift"].number() };

        // A note is several phonemes where its bank records them apart (か and
        // the "a k" out of it); the first is the note's own.
        for (const auto& expression : from["phoneme_expressions"].items)
        {
            if (expression["index"].number() != 0.0)
                continue;

            const auto value = expression["value"].number (100.0);

            if (expression["abbr"].scalar == "vol")
                note.velocity = model::Note::clampVelocity (juce::roundToInt (juce::jlimit (0.0, 200.0, value)));
            else if (expression["abbr"].scalar == "vel")
                note.consonant = juce::roundToInt (juce::jlimit (-100.0, 100.0, 100.0 - value));
            else if (const auto place = expression["value"].number (0.0);
                     expression["abbr"].scalar == "clr" && place >= 0.0 && place < (double) colours.size())
                note.colour = colours[(size_t) place].scalar;
        }

        for (const auto& change : from["phoneme_overrides"].items)
        {
            if (change["index"].number() != 0.0)
                continue;

            note.preutterDelta = juce::roundToInt (juce::jlimit (-1000.0, 1000.0, change["preutter_delta"].number()));
            note.overlapDelta = juce::roundToInt (juce::jlimit (-1000.0, 1000.0, change["overlap_delta"].number()));
        }

        return note;
    }

    // Whether a note states one of these expressions away from what OpenUtau
    // starts it at, on any of its phonemes.
    bool states (const Node& note, std::initializer_list<std::pair<const char*, double>> defaults)
    {
        const auto& expressions = note["phoneme_expressions"].items;
        return std::any_of (expressions.begin(), expressions.end(), [&defaults] (const Node& expression)
        {
            return std::any_of (defaults.begin(), defaults.end(), [&expression] (const auto& known)
            {
                return expression["abbr"].scalar == known.first
                    && std::abs (expression["value"].number (known.second) - known.second) > 1.0e-9;
            });
        });
    }

    // What is left out, counted under the names a .ust has for it: OpenUtau's
    // gender, breath, lowpass and normalize are its flags. Attack and decay have
    // no name there; they shape a note's volume as its Envelope does.
    void countLeftOut (const Node& note, ImportedUst& track)
    {
        if (states (note, { { "gen", 0.0 }, { "bre", 0.0 }, { "lpf", 0.0 }, { "norm", 86.0 } }))
            ++track.numWithFlags;

        if (states (note, { { "mod", 0.0 } }))
            ++track.numWithModulation;

        if (states (note, { { "atk", 100.0 }, { "dec", 0.0 } }))
            ++track.numWithEnvelope;
    }

    using Curve = std::vector<std::pair<double, double>>;   // beats, and the curve's own unit

    // One of a part's drawn curves, its points by ticks from the part's start.
    Curve readCurve (const Node& part, double partTick, const char* abbr, double low, double high)
    {
        Curve points;

        for (const auto& curve : part["curves"].items)
        {
            if (curve["abbr"].scalar != abbr)
                continue;

            const auto& xs = curve["xs"].items;
            const auto& ys = curve["ys"].items;

            for (size_t i = 0; i < juce::jmin (xs.size(), ys.size()); ++i)
                points.emplace_back ((partTick + ticksOf (xs[i])) / ticksPerBeat, juce::jlimit (low, high, ys[i].number()));
        }

        return points;
    }

    // In beat order, one point a beat.
    void putInOrder (Curve& curve)
    {
        std::stable_sort (curve.begin(), curve.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });
        curve.erase (std::unique (curve.begin(), curve.end(), [] (const auto& a, const auto& b) { return b.first - a.first < 1.0e-9; }),
                     curve.end());
    }

    // PITD, in cents.
    void readDeviation (const Node& part, double partTick, Curve& out)
    {
        for (const auto& [beat, cents] : readCurve (part, partTick, "pitd", -2400.0, 2400.0))
            out.emplace_back (beat, cents / 100.0);
    }

    // DYN, in tenths of a dB. OpenUtau sings at 0 dB before a curve's first
    // point and after its last; the track's curve is one line through all of
    // its parts' and holds its last value, so each is put to rest a tick away.
    void readDynamics (const Node& part, double partTick, Curve& out)
    {
        constexpr double tick = 1.0 / ticksPerBeat;
        auto curve = readCurve (part, partTick, "dyn", -240.0, 120.0);
        putInOrder (curve);

        if (curve.empty())
            return;

        if (const auto [beat, value] = curve.front(); std::abs (value) > 0.0 && beat >= tick)
            out.emplace_back (beat - tick, 0.0);

        for (const auto& [beat, tenths] : curve)
            out.emplace_back (beat, tenths / 10.0);

        if (const auto [beat, value] = curve.back(); std::abs (value) > 0.0)
            out.emplace_back (beat + tick, 0.0);
    }

    bool isHold (const juce::String& lyric)  { return lyric.startsWithChar ('+'); }

    // A held note as a Japanese bank sings one: the vowel it is held on. A
    // bank that sings whole phrases (English, Korean) knows "+" itself.
    juce::String heldLyric (const juce::String& before)
    {
        static const std::map<juce::String, const char*> kana { { "a", "\xe3\x81\x82" }, { "i", "\xe3\x81\x84" }, { "u", "\xe3\x81\x86" },
                                                                { "e", "\xe3\x81\x88" }, { "o", "\xe3\x81\x8a" }, { "n", "\xe3\x82\x93" } };

        // Letters could be a word or a syllable of another language.
        const auto last = before.getLastCharacter();
        const auto found = last > 0x3000 && last < 0x3100 ? kana.find (vowelOf (before)) : kana.end();
        return found != kana.end() ? juce::String (juce::CharPointer_UTF8 (found->second)) : juce::String ("+");
    }

    // In singing order, with what a note's line owes the one before it.
    void finish (ImportedUst& track, const std::vector<bool>& snaps)
    {
        std::vector<size_t> order (track.notes.size());

        for (size_t i = 0; i < order.size(); ++i)
            order[i] = i;

        std::stable_sort (order.begin(), order.end(), [&track] (size_t a, size_t b) { return track.notes[a].start < track.notes[b].start; });

        std::vector<ImportedUst::Note> notes;

        for (const auto i : order)
        {
            auto note = track.notes[i];

            if (! notes.empty() && model::singing::followsOn (notes.back().start, notes.back().length, note.start))
            {
                if (isHold (note.lyric))
                    note.lyric = heldLyric (notes.back().lyric);

                if (snaps[i] && ! note.pitchPoints.empty())
                    note.pitchPoints.front().semitones = notes.back().pitch - note.pitch;
            }

            notes.push_back (std::move (note));
        }

        track.notes = std::move (notes);

        for (const auto& note : track.notes)
            track.lengthBeats = juce::jmax (track.lengthBeats, note.start + note.length);

        putInOrder (track.pitchDeviation);
        putInOrder (track.dynamics);
    }

    std::vector<std::pair<double, double>> readTempos (const Node& root)
    {
        std::vector<std::pair<double, double>> tempos;
        auto isTempo = [] (double bpm) { return bpm > 0.0 && bpm <= 1000.0; };

        for (const auto& tempo : root["tempos"].items)
            if (const auto bpm = tempo["bpm"].number(); isTempo (bpm))
                tempos.emplace_back (ticksOf (tempo["position"]) / ticksPerBeat, model::TempoChange::clampBpm (bpm));

        if (tempos.empty())
            tempos.emplace_back (0.0, isTempo (root["bpm"].number()) ? model::TempoChange::clampBpm (root["bpm"].number()) : 120.0);

        std::stable_sort (tempos.begin(), tempos.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });

        // The last one said for a beat is the one that plays, and the first
        // of all plays from the start.
        std::vector<std::pair<double, double>> kept;

        for (const auto& tempo : tempos)
        {
            if (! kept.empty() && tempo.first - kept.back().first < 1.0e-9)
                kept.back().second = tempo.second;
            else if (kept.empty() || std::abs (tempo.second - kept.back().second) > 1.0e-9)
                kept.push_back (tempo);
        }

        kept.front().first = 0.0;
        return kept;
    }

    std::vector<ImportedProject::Signature> readSignatures (const Node& root)
    {
        std::vector<ImportedProject::Signature> signatures;
        double beat = 0.0;
        int bar = 0, numerator = 4, denominator = 4;

        auto stated = root["time_signatures"].items;

        if (stated.empty() && root.has ("beat_per_bar"))
            stated.push_back (root);

        std::stable_sort (stated.begin(), stated.end(),
                          [] (const auto& a, const auto& b) { return a["bar_position"].number() < b["bar_position"].number(); });

        for (const auto& signature : stated)
        {
            const auto at = (int) juce::jlimit (0.0, 10000.0, signature["bar_position"].number());
            beat += (at - bar) * numerator * 4.0 / denominator;
            bar = at;
            numerator = (int) juce::jlimit (1.0, 32.0, signature["beat_per_bar"].number (4.0));
            const auto unit = (int) juce::jlimit (0.0, 64.0, signature["beat_unit"].number (4.0));
            denominator = juce::isPowerOfTwo (unit) && unit >= 1 && unit <= 32 ? unit : 4;

            if (! signatures.empty() && beat - signatures.back().beat < 1.0e-9)
                signatures.pop_back();

            signatures.push_back ({ beat, numerator, denominator });
        }

        return signatures;
    }
} // namespace

std::optional<ImportedProject> parseProject (const juce::String& text)
{
    const auto root = YamlReader (text).read();

    if (! root.has ("voice_parts") && ! root.has ("tracks"))
        return std::nullopt;

    const auto tempos = readTempos (root);
    const auto& tracks = root["tracks"].items;
    std::map<int, std::pair<ImportedUst, std::vector<bool>>> made;   // by track number

    for (const auto& part : root["voice_parts"].items)
    {
        const auto partTick = ticksOf (part["position"]);
        const auto number = (int) juce::jlimit (0.0, 9999.0, part["track_no"].number());
        auto& [track, snaps] = made[number];
        const auto colours = (size_t) number < tracks.size() ? tracks[(size_t) number]["voice_color_names"].items : std::vector<Node>();

        for (const auto& from : part["notes"].items)
        {
            auto note = readNote (from, partTick, colours);

            // OpenUtau has no rests: a note with nothing to sing is a slip.
            if (note.length <= 0.0 || note.lyric.isEmpty() || note.lyric.equalsIgnoreCase ("R"))
            {
                ++track.numRests;
                continue;
            }

            countLeftOut (from, track);
            track.notes.push_back (std::move (note));
            snaps.push_back (from["pitch"]["snap_first"].scalar != "false");
        }

        readDeviation (part, partTick, track.pitchDeviation);
        readDynamics (part, partTick, track.dynamics);

        if (track.name.isEmpty())
            track.name = part["name"].scalar.trim();
    }

    ImportedProject project;
    project.signatures = readSignatures (root);

    for (auto& [number, entry] : made)
    {
        auto& [track, snaps] = entry;

        if (track.notes.empty())
            continue;

        finish (track, snaps);
        track.tempos = tempos;

        // What its maker called it; a name OpenUtau gave it says nothing.
        if ((size_t) number < tracks.size())
        {
            if (const auto name = tracks[(size_t) number]["track_name"].scalar.trim(); name.isNotEmpty())
                track.name = name;

            track.singer = tracks[(size_t) number]["singer"].scalar.trim();
        }

        if (track.name == "New Part")
            track.name = {};

        project.tracks.push_back (std::move (track));
    }

    if (project.tracks.empty())
        return std::nullopt;

    return project;
}

} // namespace carve::voice::ust

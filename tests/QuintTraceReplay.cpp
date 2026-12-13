// spec/document.qnt's traces, done again to the app's own code.
//
// The Quint model says what saving, editing and undo do to one generator:
// its type, the instrument states it keeps, the knob only the live plugin
// holds, the undo history, the file on disk and the "*" in the title. Quint
// checks the model's properties over random runs of it; this checks that the
// C++ does what the model says, step for step. Each trace under
// tests/traces/document (written by scripts/quint-traces.py, from runs that
// kept every property) is a sequence of the model's states. Its actions are
// done to a real Song and UndoManager, the way MainComponent, LiveSync and
// GeneratorController do them, and after every one the two are compared:
//
//   * the generator: its type, its `other` (here its name), the instrument
//     states it keeps -- which types, in which order, holding which knob --
//     and whether it has a sample
//   * the live instrument carve-core would play (sync::ModelInstances, what
//     CorePlayback reads), and the knob on it
//   * what undo and redo can do
//   * the file the last save wrote, and the copy the "*" is measured from
//   * the "*" itself: model::isSameDocument on captured copies, as
//     MainComponent::refreshUnsavedChanges asks it
//   * what reopening the file would show, from a real reload and the
//     instrument carve-core would play from it
//   * and model::findModelProblems, as everywhere else
//
// A difference is a place where the code and the model disagree about the
// same sequence: either the code has a bug the model's properties would have
// caught, or the model is not the code it says it is, and its proofs are
// about something else. Both are worth knowing.
//
// The knob is a property of the instrument's state tree in the song, which
// carve-core plays from (ModelInstances), as a plugins::Parameter writes it:
// a real parameter would do, but this one can be read back without knowing
// which plugin it is on.

#include <cstdio>
#include <map>
#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ModelAssertions.h"
#include "model/SongModel.h"
#include "sync/InstrumentTypes.h"
#include "sync/ModelInstances.h"
#include "sync/SongPlugins.h"

namespace
{

using namespace carve::model;
namespace sync = carve::sync;

//==============================================================================
// The model's state, read from a trace.

struct ModelNode
{
    juce::String kind, type;   // INSTRUMENT with a type, or SOUNDS
    int knob = 0;

    bool operator== (const ModelNode&) const = default;
};

struct ModelDoc
{
    juce::String type;
    int other = 0;
    std::vector<ModelNode> children;

    bool operator== (const ModelDoc&) const = default;
};

struct ModelState
{
    juce::String lastAction;
    ModelDoc doc, file, savedCompare;
    juce::String liveType;
    int liveKnob = 0, pos = 0, historyLength = 0;
};

// ITF writes an int as {"#bigint": "..."}.
int itfInt (const juce::var& v)
{
    return v.getProperty ("#bigint", v).toString().getIntValue();
}

ModelDoc itfDoc (const juce::var& v)
{
    ModelDoc doc;
    doc.type = v["gtype"].toString();
    doc.other = itfInt (v["other"]);

    if (const auto* children = v["children"].getArray())
        for (const auto& child : *children)
            doc.children.push_back ({ child["kind"].toString(), child["t"].toString(), itfInt (child["knob"]) });

    return doc;
}

ModelState itfState (const juce::var& v)
{
    return { v["lastAction"].toString(), itfDoc (v["doc"]), itfDoc (v["file"]), itfDoc (v["savedCompare"]),
             v["liveType"].toString(), itfInt (v["liveKnob"]), itfInt (v["pos"]), itfInt (v["historyLength"]) };
}

//==============================================================================
// The spec's own definitions that the comparisons need and a trace does not
// carry, because Quint writes only variables. Each is the Quint function of
// the same name, line for line.

bool keeps (const juce::String& type)  { return type != "sampler"; }

int stored (const ModelDoc& d, const juce::String& type)
{
    for (auto it = d.children.rbegin(); it != d.children.rend(); ++it)
        if (it->kind == "INSTRUMENT" && it->type == type)
            return it->knob;

    return -1;
}

int knobFor (const ModelDoc& d, const juce::String& type)
{
    if (! keeps (type))
        return 0;

    return stored (d, type) >= 0 ? stored (d, type) : 0;
}

ModelDoc capture (ModelDoc d, const juce::String& liveType, int knob)
{
    if (! keeps (liveType) || liveType != d.type)
        return d;

    for (auto it = d.children.rbegin(); it != d.children.rend(); ++it)
        if (it->kind == "INSTRUMENT" && it->type == liveType)
        {
            it->knob = knob;
            return d;
        }

    d.children.push_back ({ "INSTRUMENT", liveType, knob });
    return d;
}

ModelDoc dropStale (ModelDoc d)
{
    int keep = -1;

    if (keeps (d.type))
        for (int i = 0; i < (int) d.children.size(); ++i)
            if (d.children[(size_t) i].kind == "INSTRUMENT" && d.children[(size_t) i].type == d.type)
                keep = i;

    std::vector<ModelNode> kept;

    for (int i = 0; i < (int) d.children.size(); ++i)
        if (d.children[(size_t) i].kind != "INSTRUMENT" || i == keep)
            kept.push_back (d.children[(size_t) i]);

    d.children = kept;
    return d;
}

bool hasSounds (const ModelDoc& d)
{
    return std::any_of (d.children.begin(), d.children.end(), [] (const ModelNode& n) { return n.kind == "SOUNDS"; });
}

struct View
{
    juce::String type;
    int other = 0, knob = 0;
    bool sounds = false;

    bool operator== (const View&) const = default;
};

View reloadView (const ModelDoc& file)
{
    const auto d = dropStale (file);
    return { d.type, d.other, knobFor (d, d.type), hasSounds (d) };
}

bool unsaved (const ModelState& s)
{
    return ! (s.savedCompare == dropStale (capture (s.doc, s.liveType, s.liveKnob)));
}

//==============================================================================
// The model's names for the app's things.

juce::String generatorTypeFor (const juce::String& modelType)
{
    if (modelType == "synth")    return Generator::synthType;
    if (modelType == "piano")    return Generator::pianoType;
    if (modelType == "sampler")  return Generator::samplerType;

    FAIL ("a trace names a type the replay does not know: " << modelType);
    return {};
}

juce::String pluginTypeFor (const juce::String& modelType)
{
    return sync::findInstrumentPluginType (generatorTypeFor (modelType));
}

juce::String nameFor (int other)  { return "other " + juce::String (other); }

const juce::Identifier knobMark ("carveTestKnob");

// What the model says of a song: its one generator's type, `other`, and its
// INSTRUMENT holders and sounds in order. The holders carry the plugin type
// as the app stores it; the comparison maps the model's names onto those.
//
// A SOUNDS node counts only with a sound in it. The model makes SOUNDS
// undoably, so undoing a load takes it away; the app makes it the first
// time without the undo manager and only the SOUND in it undoably, which
// leaves an empty SOUNDS behind. Nothing reads one (isSameDocument skips it,
// getSounds finds none), so the two say the same; but a sample loaded again
// goes into that old node wherever it sits, where the model would append a
// new one, so the SOUNDS node's place among the holders is not compared.
struct Seen
{
    juce::String type, name;
    std::vector<std::pair<juce::String, juce::var>> holders;   // plugin type, knob
    bool sounds = false;
};

Seen seen (const Song& song)
{
    Seen s;
    const auto generator = song.getGenerator (0);
    s.type = generator.getType();
    s.name = generator.getName();
    s.sounds = ! generator.getSounds().empty();

    for (const auto& child : generator.state)
        if (child.hasType (ids::INSTRUMENT))
        {
            const auto plugin = child.getChildWithName ("PLUGIN");
            s.holders.emplace_back (plugin[ids::type].toString(), plugin[knobMark]);
        }

    return s;
}

void requireMatches (const Song& song, const ModelDoc& doc, const char* what)
{
    INFO (what);
    const auto s = seen (song);

    CHECK (s.type == generatorTypeFor (doc.type));
    CHECK (s.name == nameFor (doc.other));
    CHECK (s.sounds == hasSounds (doc));

    std::vector<std::pair<juce::String, juce::var>> expected;

    for (const auto& node : doc.children)
        if (node.kind == "INSTRUMENT")
            expected.emplace_back (pluginTypeFor (node.type), node.knob);

    CHECK (s.holders.size() == expected.size());

    for (size_t i = 0; i < std::min (s.holders.size(), expected.size()); ++i)
    {
        INFO ("holder " << i);
        CHECK (s.holders[i].first == expected[i].first);
        CHECK (s.holders[i].second == expected[i].second);
    }
}

//==============================================================================
// The app, as far as the model goes: MainComponent's song, history, last file
// and saved copy, what LiveSync writes into the song, and what
// GeneratorController does to them.

// The instrument carve-core plays for the song's generator: its tree in the
// song, or the defaults ModelInstances makes up for one the song keeps none
// for.
juce::ValueTree liveInstrument (const Song& song)
{
    return sync::ModelInstances (song).instrument (song.getGenerator (0).getId()).state;
}

// A knob has a value from the moment its plugin is made, as a real
// parameter does: the model's 0.
juce::var knobOf (const juce::ValueTree& state)
{
    return state.getProperty (knobMark, 0);
}

struct App
{
    Song song = Song::create ("Replay");
    juce::UndoManager um { 1000 * 1000 * 1000, 1 };
    juce::String file;
    juce::ValueTree savedCompare;

    App()
    {
        song.addGenerator (nameFor (0), Generator::synthType, nullptr).createPattern (nullptr, 4.0);
        sync();

        // What the model starts from: a file holding the song as made, and
        // the copy a load marks saved (MainComponent::loadSong, markSaved).
        file = song.toXmlString();
        savedCompare = captured();
    }

    Generator generator() const  { return song.getGenerator (0); }

    // LiveSync's fill: a tree written into the song, without the history,
    // for an instrument of Carve's it keeps none for (storeMadeUpPluginStates),
    // holding the knob's value as a plugin made from defaults has it.
    void sync()
    {
        const auto generator = song.getGenerator (0);
        const char* type = sync::findInstrumentPluginType (generator.getType());
        const bool hadOne = type != nullptr && generator.getInternalState (type).isValid();

        sync::storeMadeUpPluginStates (song);

        if (type != nullptr && ! hadOne)
            if (auto written = generator.getInternalState (type); written.isValid() && ! written.hasProperty (knobMark))
                written.setProperty (knobMark, 0, nullptr);
    }

    void captureLive()  { sync::storeHostedPluginStates (song); }

    // MainComponent::capturedDocument.
    juce::ValueTree captured()
    {
        auto document = song.state.createCopy();
        sync::storeHostedPluginStates (Song (document));
        sync::dropStaleInstrumentStates (Song (document));
        return document;
    }

    void apply (const ModelState& next)
    {
        const auto& action = next.lastAction;

        if (action == "turnKnob")
        {
            // A plugins::Parameter: the song's state, as one undo step.
            auto stored = generator().getInternalState (pluginTypeFor (next.liveType));
            REQUIRE (stored.isValid());
            um.beginNewTransaction();
            stored.setProperty (knobMark, next.liveKnob, &um);
        }
        else if (action == "editOther")
        {
            um.beginNewTransaction();
            generator().setName (nameFor (next.doc.other), &um);
            sync();
        }
        else if (action == "loadSample")
        {
            um.beginNewTransaction();
            generator().setSingleSound (juce::File ("/carve-quint-replay/sample.wav"), &um);
            sync();
        }
        else if (action == "replace")
        {
            // GeneratorController::replaceInstrument: the live knobs into
            // the song first, then the replace as one transaction.
            captureLive();
            um.beginNewTransaction();
            generator().replaceInstrument (generatorTypeFor (next.doc.type), nullptr, &um);
            sync();
        }
        else if (action == "undo" || action == "redo")
        {
            // MainComponent::undoOrRedo.
            captureLive();
            REQUIRE ((action == "undo" ? um.undo() : um.redo()));
            sync();
        }
        else if (action == "export")
        {
            captureLive();
        }
        else if (action == "save")
        {
            // MainComponent::writeSongTo, then markSaved.
            captureLive();
            file = song.toXmlString();
            savedCompare = captured();
        }
        else if (action == "load")
        {
            // MainComponent::loadSong.
            auto loaded = Song::fromXml (file);
            REQUIRE (loaded.has_value());
            um.clearUndoHistory();
            song = *loaded;
            sync::dropStaleInstrumentStates (song);
            sync();
            savedCompare = captured();
        }
        else
        {
            FAIL ("a trace has an action the replay does not know: " << action);
        }
    }

    // What reopening the file would show: loaded, the stale states dropped,
    // and the instrument carve-core would play from it.
    View reopened()
    {
        auto loaded = Song::fromXml (file);
        REQUIRE (loaded.has_value());
        sync::dropStaleInstrumentStates (*loaded);

        const auto generator = loaded->getGenerator (0);
        View view;
        view.type = generator.getType();
        view.other = generator.getName().fromFirstOccurrenceOf ("other ", false, false).getIntValue();
        view.sounds = ! generator.getSounds().empty();

        if (generator.keepsPluginState())
            view.knob = knobOf (liveInstrument (*loaded));

        return view;
    }

    void requireMatches (const ModelState& s)
    {
        ::requireMatches (song, s.doc, "the song");

        // The live instrument, and the knob only it holds.
        const auto live = liveInstrument (song);
        REQUIRE (live.isValid());
        CHECK (live["type"].toString() == pluginTypeFor (s.liveType));

        if (keeps (s.liveType))
            CHECK (knobOf (live) == juce::var (s.liveKnob));

        // The history: as many steps back and forward as the model's.
        CHECK (um.canUndo() == (s.pos > 0));
        CHECK (um.canRedo() == (s.pos < s.historyLength));

        // The last file written, and the copy the "*" is measured from.
        {
            const auto onDisk = Song::fromXml (file);
            REQUIRE (onDisk.has_value());
            ::requireMatches (*onDisk, s.file, "the file");
        }

        ::requireMatches (Song (savedCompare), s.savedCompare, "the saved copy");

        // The "*".
        CHECK (! isSameDocument (savedCompare, captured()) == unsaved (s));

        // Reopening the file.
        {
            const auto expected = reloadView (s.file);
            const auto view = reopened();
            CHECK (view.type == generatorTypeFor (expected.type));
            CHECK (view.other == expected.other);
            CHECK (view.knob == expected.knob);
            CHECK (view.sounds == expected.sounds);
        }

        CHECK (carve::test::describeModelProblems (song).toStdString() == "");
    }
};

std::vector<juce::File> traceFiles()
{
    const juce::File folder (CARVE_TRACES_DIR "/document");
    auto files = folder.findChildFiles (juce::File::findFiles, false, "*.itf.json");
    files.sort();
    return { files.begin(), files.end() };
}

} // namespace

TEST_CASE ("Quint traces replay step for step on the app's code", "[sync][quint]")
{
    const auto files = traceFiles();
    REQUIRE (! files.empty());

    int steps = 0;

    for (const auto& path : files)
    {
        const auto trace = juce::JSON::parse (path.loadFileAsString());
        const auto* states = trace["states"].getArray();
        REQUIRE (states != nullptr);
        REQUIRE (! states->isEmpty());

        App app;

        for (int index = 0; index < states->size(); ++index)
        {
            const auto state = itfState (states->getReference (index));
            INFO (path.getFileName() << ", state " << index << " after " << state.lastAction);

            if (index > 0)
                app.apply (state);

            app.requireMatches (state);
            ++steps;
        }
    }

    // Worth seeing in the log: how much was compared.
    std::printf ("Quint replay: %d traces, %d states\n", (int) files.size(), steps);
    CHECK (steps > (int) files.size());
}

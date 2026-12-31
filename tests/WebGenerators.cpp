#include "WebGenerators.h"

#include <algorithm>
#include <iostream>
#include <span>
#include <vector>

#include "kernels/wavetable/WavetableDsp.h"
#include "kernels/wavetable/WavetableKernel.h"
#include "kernels/wavetable/WavetableParams.h"
#include "kernels/slate/Slate.h"
#include "model/GeneratorTypes.h"
#include "model/SongModel.h"
#include "plugins/DrumSynthKernel.h"
#include "plugins/AcousticDrumsKernel.h"
#include "kernels/sampler/Sampler.h"
#include "plugins/ElectricBassKernel.h"
#include "plugins/PianoKernel.h"
#include "plugins/BassModelKernel.h"
#include "plugins/SoundFontKernel.h"
#include "kernels/breakslicer/BreakSlicer.h"
#include "plugins/VocalModelKernel.h"
#include "voice/VocalScore.h"
#include "plugins/EditorLayouts.h"
#include "plugins/CorePlugin.h"
#include "plugins/EffectTargets.h"
#include "plugins/EffectTypes.h"
#include "plugins/FactoryPresets.h"
#include "sync/InstrumentTypes.h"
#include "sync/ModelInstances.h"


namespace carve::test
{

namespace
{
    namespace wt = kernels::wt;

    juce::var object()  { return juce::var (new juce::DynamicObject()); }

    juce::var params (std::span<const kernels::ParameterInfo> infos)
    {
        juce::Array<juce::var> list;

        for (const auto& p : infos)
        {
            auto o = object();
            o.getDynamicObject()->setProperty ("property", p.property);
            o.getDynamicObject()->setProperty ("name", p.name);
            o.getDynamicObject()->setProperty ("min", p.start);
            o.getDynamicObject()->setProperty ("max", p.end);
            o.getDynamicObject()->setProperty ("interval", p.interval);
            o.getDynamicObject()->setProperty ("skew", p.skew);
            if (p.reversed)
                o.getDynamicObject()->setProperty ("reversed", true);
            o.getDynamicObject()->setProperty ("default", p.defaultValue);

            // The value as the app's knob shows it, at the default: the page
            // takes its unit from this ("Hz", "dB", "%", "ms").
            if (p.toText != nullptr)
                o.getDynamicObject()->setProperty ("text", p.toText (p.defaultValue));

            list.add (o);
        }

        return list;
    }

    // A plain choice (not automatable): an int property whose first option
    // is the value `first`, or a toggle when `options` is empty.
    juce::var choice (const juce::String& property, const juce::String& name, int defaultValue,
                      const juce::StringArray& options, int first = 0)
    {
        auto o = object();
        o.getDynamicObject()->setProperty ("property", property);
        o.getDynamicObject()->setProperty ("name", name);
        o.getDynamicObject()->setProperty ("default", defaultValue);

        if (options.isEmpty())
        {
            o.getDynamicObject()->setProperty ("toggle", true);
        }
        else
        {
            o.getDynamicObject()->setProperty ("first", first);
            juce::Array<juce::var> names;
            for (const auto& s : options)
                names.add (s);
            o.getDynamicObject()->setProperty ("options", names);
        }

        return o;
    }

    juce::StringArray numbered (int from, int to)
    {
        juce::StringArray s;
        for (int i = from; i <= to; ++i)
            s.add (juce::String (i));
        return s;
    }

    // The choices as WavetableEditor offers them, defaults from wt::Choices.
    juce::var wavetableChoices()
    {
        const wt::Choices d;
        juce::StringArray tables;
        for (int i = 0; i < wt::getNumFactoryTables(); ++i)
            tables.add (wt::getFactoryTableCategory (i) + " / " + wt::getFactoryTableName (i));

        juce::Array<juce::var> list;

        for (int o = 0; o < 2; ++o)
        {
            const auto osc = juce::String (o == 0 ? "A " : "B ");
            const auto i = (size_t) o;
            list.add (choice (wt::ids::oscOn (o).toString(), osc + "On", (int) d.oscOn[i], {}));
            list.add (choice (wt::ids::oscTable (o).toString(), osc + "Table", d.table[i], tables));
            list.add (choice (wt::ids::oscVoices (o).toString(), osc + "Voices", d.voices[i], numbered (1, wt::maxUnison), 1));
            list.add (choice (wt::ids::oscWarp (o).toString(), osc + "Warp Mode", d.warp[i], wt::getWarpNames()));
        }

        list.add (choice ("subOn", "Sub On", (int) d.subOn, {}));
        list.add (choice ("subShape", "Sub Shape", d.subShape, { "Sine", "Triangle", "Saw", "Square" }));
        list.add (choice ("subOctave", "Sub Octave", d.subOctave, { "-2 oct", "-1 oct", "0 oct" }, -2));
        list.add (choice ("noiseOn", "Noise On", (int) d.noiseOn, {}));
        list.add (choice ("filterType", "Filter Type", d.filterType, wt::getFilterTypeNames()));

        for (int l = 0; l < 2; ++l)
        {
            const auto lfo = "LFO " + juce::String (l + 1) + " ";
            const auto i = (size_t) l;
            list.add (choice (wt::ids::lfoShape (l).toString(), lfo + "Shape", d.lfoShape[i], wt::getLfoShapeNames()));
            list.add (choice (wt::ids::lfoSync (l).toString(), lfo + "Sync", d.lfoSync[i], wt::getLfoSyncNames()));
            list.add (choice (wt::ids::lfoRetrigger (l).toString(), lfo + "Retrigger", (int) d.lfoRetrigger[i], {}));
        }

        for (int m = 0; m < wt::numModSlots; ++m)
        {
            const auto slot = "Mod " + juce::String (m + 1) + " ";
            const auto i = (size_t) m;
            list.add (choice (wt::ids::modSource (m).toString(), slot + "Source", d.modSource[i], wt::getModSourceNames()));
            list.add (choice (wt::ids::modDest (m).toString(), slot + "Destination", d.modDest[i], wt::getModDestNames()));
        }

        list.add (choice ("polyphony", "Polyphony", d.polyphony, numbered (1, wt::maxPolyphony), 1));
        list.add (choice ("legato", "Legato", (int) d.legato, {}));
        list.add (choice ("bendRange", "Bend Range", d.bendRange, numbered (0, 24)));
        return list;
    }

    // The Kick Designer's patch is not automatable: its knobs are the
    // editor's (GabberKickEditor), the drive stages a JSON property.
    juce::var gabberKickParams()
    {
        struct Knob { const char* property; const char* name; double min, max, interval, def; const char* text; };
        const Knob knobs[] {
            { "base", "Tune", 25.0, 120.0, 0.5, 55.0, "55 Hz" },
            { "sweep", "Sweep", 0.0, 700.0, 1.0, 180.0, "180 Hz" },
            { "pitchDecay", "Pitch Decay", 0.002, 0.1, 0.0005, 0.012, "12 ms" },
            { "attack", "Attack", 0.0, 0.01, 0.0001, 0.0015, "1.5 ms" },
            { "duration", "Length", 0.2, 1.2, 0.01, 0.65, "650 ms" },
            { "click", "Click", 0.0, 1.0, 0.01, 0.22, "" },
            { "noise", "Noise", 0.0, 1.0, 0.01, 0.12, "" },
            { "gain", "Output", -24.0, 12.0, 0.5, 0.0, "0.0 dB" },
        };

        juce::Array<juce::var> list;

        for (const auto& k : knobs)
        {
            auto o = object();
            o.getDynamicObject()->setProperty ("property", k.property);
            o.getDynamicObject()->setProperty ("name", k.name);
            o.getDynamicObject()->setProperty ("min", k.min);
            o.getDynamicObject()->setProperty ("max", k.max);
            o.getDynamicObject()->setProperty ("interval", k.interval);
            o.getDynamicObject()->setProperty ("skew", 1.0);
            o.getDynamicObject()->setProperty ("default", k.def);
            o.getDynamicObject()->setProperty ("text", k.text);
            list.add (o);
        }

        return list;
    }

    const char* kindName (kernels::layout::Kind kind)
    {
        using kernels::layout::Kind;

        switch (kind)
        {
            case Kind::pageRow: return "pageRow";
            case Kind::section: return "section";
            case Kind::row:     return "row";
            case Kind::knob:    return "knob";
            case Kind::choice:  return "choice";
            case Kind::toggle:  return "toggle";
            case Kind::pad:     return "pad";
            case Kind::graph:   return "graph";
        }

        return "";
    }

    // A type's editor layout (kernels/plugin/EditorLayout.h) as the page
    // draws it: the items in order, a parameter named by its property as
    // well as its index, so the page need not count.
    juce::var layoutOf (const kernels::layout::EditorLayout& layout)
    {
        const auto infos = layout.parameters;
        using kernels::layout::Kind;
        juce::Array<juce::var> items;

        for (const auto& item : layout.items)
        {
            auto o = object();
            auto* d = o.getDynamicObject();

            d->setProperty ("kind", kindName (item.kind));

            if (juce::isPositiveAndBelow (item.parameter, (int) infos.size()))
            {
                d->setProperty ("parameter", item.parameter);
                d->setProperty ("property", infos[(size_t) item.parameter].property);
            }

            if (*item.text != 0)
                d->setProperty ("text", juce::String::fromUTF8 (item.text));

            switch (item.kind)
            {
                case Kind::knob:
                {
                    const char* sizes[] { "small", "medium", "large", "xlarge" };
                    d->setProperty ("size", sizes[(int) item.size]);
                    break;
                }
                case Kind::choice:
                    d->setProperty ("options", juce::String::fromUTF8 (item.options));
                    d->setProperty ("values", juce::String::fromUTF8 (item.values));
                    break;
                case Kind::pad:
                    d->setProperty ("note", item.note);
                    d->setProperty ("id", item.id);
                    break;
                case Kind::section:
                    d->setProperty ("columns", item.columns);
                    d->setProperty ("centred", item.centred);
                    break;
                case Kind::graph:
                {
                    using kernels::layout::GraphAxes;
                    d->setProperty ("columns", item.columns);
                    d->setProperty ("axes", item.axes == GraphAxes::amplitude ? "amplitude"
                                          : item.axes == GraphAxes::level   ? "level"
                                          : item.axes == GraphAxes::time    ? "time"
                                                                            : "frequency");
                    d->setProperty ("low", item.low);
                    d->setProperty ("high", item.high);

                    if (item.axes == GraphAxes::time)
                        d->setProperty ("span", item.span);
                    break;
                }
                case Kind::pageRow:
                case Kind::row:
                case Kind::toggle:
                    break;
            }

            items.add (o);
        }

        auto o = object();
        o.getDynamicObject()->setProperty ("items", items);

        if (layout.helpPage != nullptr)
            o.getDynamicObject()->setProperty ("helpPage", layout.helpPage);

        return o;
    }

    // A plugin's settings as a preset keeps them: its tree's properties,
    // every knob's value among them, less what says where it sits in a song.
    juce::var settingsOf (plugins::EffectTarget& target)
    {
        for (size_t i = 0; i < target.getNumParameters(); ++i)
            if (auto& parameter = target.getParameter (i); ! target.getEditState().hasProperty (parameter.property))
                target.getEditState().setProperty (parameter.property, parameter.getCurrentValue(), nullptr);

        auto state = target.getEditState().createCopy();
        plugins::presets::stripStructuralParts (state);

        auto props = object();
        for (int i = 0; i < state.getNumProperties(); ++i)
        {
            const auto name = state.getPropertyName (i);
            props.getDynamicObject()->setProperty (name, state[name]);
        }

        return props;
    }

    juce::var generator (const juce::String& type, const juce::String& name, juce::var parameters, juce::var choices)
    {
        auto o = object();
        auto* d = o.getDynamicObject();
        d->setProperty ("type", type);
        d->setProperty ("name", name);
        d->setProperty ("params", parameters);
        d->setProperty ("choices", choices);

        juce::Array<juce::var> presetList;

        if (plugins::corePluginInfo (type) == nullptr)
            return {};

        // A new one of the type, as a song makes it, edited as its window
        // edits it.
        plugins::EffectTarget plugin ({ {}, sync::newInstrumentState (type), nullptr });

        // A fresh plugin first: what "Init" means in the page.
        {
            auto p = object();
            p.getDynamicObject()->setProperty ("name", "Init");
            p.getDynamicObject()->setProperty ("settings", settingsOf (plugin));
            presetList.add (p);
        }

        const auto names = plugins::presets::getFactoryPresetNames (type);

        for (int i = 0; i < names.size(); ++i)
        {
            if (! plugins::presets::applyFactoryPreset (plugin, i))
                continue;

            auto p = object();
            p.getDynamicObject()->setProperty ("name", names[i]);
            p.getDynamicObject()->setProperty ("settings", settingsOf (plugin));
            presetList.add (p);
        }

        d->setProperty ("presets", presetList);
        return o;
    }

    // The Modelled Voice's phrases for the page, planned here by the app's
    // own planner (VocalScore's planPart) and handed on note by note as the
    // sync hands them to the kernel (VocalModelSinger::preparePart): each
    // note's trigger time, how far it runs ahead of the note, and its events
    // relative to the note. Planned for the knobs' defaults; the page has no
    // planner, so the knobs that move the plan (Folds, Expression, Speed)
    // change only how the voice sounds, not what it is told.
    juce::var vocalPhrases()
    {
        using K = plugins::VocalModelKernel;
        namespace vocal = voice::vocal;

        struct Note
        {
            double beat, beats;
            int midi;
            const char* lyric;
        };

        struct Phrase
        {
            const char* name;
            double bpm;
            std::vector<Note> notes;
        };

        // Lyrics in kana, one mora (or a word shared out) a note; tunes of our own.
        const std::vector<Phrase> phrases {
            { "どれみふぁそらしど", 132, { { 0, 1, 60, "ど" }, { 1, 1, 62, "れ" }, { 2, 1, 64, "み" }, { 3, 1, 65, "ふぁ" },
                                           { 4, 1, 67, "そ" }, { 5, 1, 69, "ら" }, { 6, 1, 71, "し" }, { 7, 3, 72, "ど" } } },
            { "あえいおう", 100, { { 0, 1, 64, "あ" }, { 1, 1, 66, "え" }, { 2, 1, 68, "い" }, { 3, 1, 66, "お" },
                                    { 4, 3, 64, "う" } } },
            { "あしたもはれる", 120, { { 0, 0.5, 67, "あ" }, { 0.5, 0.5, 67, "し" }, { 1, 1, 69, "た" }, { 2, 1, 67, "も" },
                                        { 3, 0.5, 64, "は" }, { 3.5, 0.5, 62, "れ" }, { 4, 3, 64, "る" } } },
            { "こんにちは", 112, { { 0, 1, 62, "こ" }, { 1, 1, 62, "ん" }, { 2, 1, 67, "に" }, { 3, 1, 66, "ち" },
                                    { 4, 2.5, 64, "は" } } },
        };

        const auto defaults = [] (int index) { return (double) K::parameters[(size_t) index].defaultValue; };
        const auto center = vocal::centerFor (defaults (K::fold));
        juce::Array<juce::var> list;

        for (const auto& phrase : phrases)
        {
            // A little room before the first note for its consonant.
            const auto secondsPerBeat = 60.0 / phrase.bpm;
            std::vector<vocal::PartNote> notes;
            for (const auto& n : phrase.notes)
                notes.push_back ({ .start = 0.4 + n.beat * secondsPerBeat, .length = n.beats * secondsPerBeat,
                                   .midi = n.midi, .velocity = 100, .lyric = n.lyric });

            const auto planned = vocal::planPart (notes, center, defaults (K::strength), defaults (K::speed));
            juce::Array<juce::var> noteList;
            double end = 0.0;

            for (size_t i = 0; i < notes.size(); ++i)
            {
                double earliest = 0.0;
                juce::Array<juce::var> events;

                for (auto e : planned[i])
                {
                    e.t -= notes[i].start;
                    earliest = std::min (earliest, e.t);
                    events.add (juce::Array<juce::var> { e.t, (int) e.kind, (int) e.target, e.value, e.duration });
                }

                auto o = object();
                o.getDynamicObject()->setProperty ("at", notes[i].start + earliest);
                o.getDynamicObject()->setProperty ("lead", -earliest);
                o.getDynamicObject()->setProperty ("events", events);
                noteList.add (o);
                end = std::max (end, notes[i].start + notes[i].length);
            }

            auto o = object();
            o.getDynamicObject()->setProperty ("name", juce::String::fromUTF8 (phrase.name));
            o.getDynamicObject()->setProperty ("seconds", end + 1.0);
            o.getDynamicObject()->setProperty ("notes", noteList);
            list.add (o);
        }

        return list;
    }
} // namespace

int dumpWebGenerators (const juce::File& file)
{
    juce::Array<juce::var> list;
    list.add (generator ("carveWavetable", "Wavetable", params (kernels::wt::WavetableKernel::parameters), wavetableChoices()));
    list.add (generator ("carveDrumSynth", "Drum Synth", params (plugins::DrumSynthKernel::parameters), juce::Array<juce::var>()));
    list.add (generator ("carveSlate", "Slate", params (kernels::slate::Slate::parameters), juce::Array<juce::var>()));
    list.add (generator ("carveElectricBass", "Electric Bass", params (plugins::ElectricBassKernel::parameters),
                         juce::Array<juce::var>()));
    list.add (generator ("carvePiano", "Modelled Piano", params (plugins::PianoKernel::parameters),
                         juce::Array<juce::var>()));
    list.add (generator ("carveBassModel", "Modelled Bass", params (plugins::BassModelKernel::parameters),
                         juce::Array<juce::var>()));
    list.add (generator ("carveAcousticDrums", "Acoustic Drums", params (plugins::AcousticDrumsKernel::parameters),
                         juce::Array<juce::var>()));
    list.add (generator ("carveSampler", "Sampler", params (kernels::sampler::Sampler::parameters),
                         juce::Array<juce::var>()));
    list.add (generator ("carveSoundFont", "SF2 Player", params (plugins::soundfont::SoundFontKernel::parameters),
                         juce::Array<juce::var>()));
    list.add (generator ("carveBreak", "Break Slicer", params (kernels::breakslicer::BreakSlicer::parameters),
                         juce::Array<juce::var>()));
    list.add (generator ("carveVocalModel", "Modelled Voice", params (plugins::VocalModelKernel::parameters),
                         juce::Array<juce::var>()));
    if (auto* d = list.getReference (list.size() - 1).getDynamicObject())
        d->setProperty ("phrases", vocalPhrases());

    list.add (generator ("carveGabberKick", "Kick Designer", gabberKickParams(), juce::Array<juce::var>()));

    // The layouts, for the types that have one (plugins/EditorLayouts.h). A
    // table with no items for a type that has knobs only names the app's
    // help page (Wavetable, Kick Designer): the page keeps drawing a control
    // per parameter for those, so it gets no layout. One with no items for a
    // type with no knobs goes with a panel of the page's own (SF2, Break)
    // and is kept.
    for (auto& g : list)
        if (auto* d = g.getDynamicObject())
            if (const auto* layout = plugins::findEditorLayout (d->getProperty ("type").toString()))
                if (! layout->items.empty() || d->getProperty ("params").size() == 0)
                    d->setProperty ("layout", layoutOf (*layout));

    // The effects with a layout table: those are the ones carve-core plays
    // (a port comes with its table), and so the ones the page can put after
    // a generator. Their table's parameters are the plugin's, in order.
    juce::Array<juce::var> effects;

    for (const auto* layout : plugins::getEditorLayouts())
    {
        const juce::String type (layout->pluginType);
        const auto isGenerator = std::any_of (list.begin(), list.end(), [&type] (const juce::var& g)
                                              { return g["type"].toString() == type; });
        if (isGenerator)
            continue;

        const auto* info = plugins::corePluginInfo (type);

        // An instrument with a table but no page of its own (the UTAU
        // singer, whose voicebanks the web cannot have): only its help.
        if (info != nullptr && info->instrument)
            continue;

        const auto name = info != nullptr ? juce::String (info->name) : type;
        auto e = generator (type, name, params (layout->parameters), juce::Array<juce::var>());

        if (auto* d = e.getDynamicObject())
            d->setProperty ("layout", layoutOf (*layout));

        effects.add (e);
    }

    for (const auto& g : list)
    {
        if (g.isVoid())
        {
            std::cerr << "dump-web-generators: a generator type is not registered\n";
            return 1;
        }
    }

    for (const auto& e : effects)
    {
        if (e.isVoid())
        {
            std::cerr << "dump-web-generators: an effect type with a layout is not registered\n";
            return 1;
        }
    }

    auto root = object();
    root.getDynamicObject()->setProperty ("note", "Written by carve-render --dump-web-generators; do not edit by hand.");
    root.getDynamicObject()->setProperty ("generators", list);
    root.getDynamicObject()->setProperty ("effects", effects);

    if (! file.replaceWithText (juce::JSON::toString (root) + "\n"))
    {
        std::cerr << "Could not write " << file.getFullPathName() << "\n";
        return 1;
    }

    std::cout << "Wrote " << file.getFullPathName() << "\n";
    return 0;
}

namespace
{
    const char* contentName (sync::NoteContent content)
    {
        switch (content)
        {
            case sync::NoteContent::notes:              return "notes";
            case sync::NoteContent::voicebankTriggers:  return "voicebank";
            case sync::NoteContent::modelledTriggers:   return "modelled";
            case sync::NoteContent::breakTriggers:      return "break";
            case sync::NoteContent::bassTriggers:       return "bass";
        }
        return "";
    }

    const char* familyName (model::GeneratorFamily family)
    {
        switch (family)
        {
            case model::GeneratorFamily::instrument:  return "instrument";
            case model::GeneratorFamily::audio:       return "audio";
            case model::GeneratorFamily::visual:      return "visual";
        }
        return "";
    }

    // A tree's properties, as a file says them.
    juce::var propertiesOf (const juce::ValueTree& tree)
    {
        auto o = object();
        for (int i = 0; i < tree.getNumProperties(); ++i)
            o.getDynamicObject()->setProperty (tree.getPropertyName (i), tree[tree.getPropertyName (i)]);
        return o;
    }
}

int dumpWebTables (const juce::File& file)
{
    using G = model::Generator;
    auto plugins = object();

    auto addPlugin = [&plugins] (const juce::String& type)
    {
        const auto* info = plugins::corePluginInfo (type);
        if (info == nullptr || plugins.getDynamicObject()->hasProperty (type))
            return;

        const auto* native = info->instrument ? plugins::nativeInstrument (type) : plugins::nativeEffect (type);
        juce::Array<juce::var> list;
        for (const auto& p : plugins::corePluginParameters (type))
        {
            auto o = object();
            auto* d = o.getDynamicObject();
            d->setProperty ("id", p.id);
            d->setProperty ("property", p.property);
            d->setProperty ("min", p.start);
            d->setProperty ("max", p.end);
            d->setProperty ("default", p.defaultValue);
            if (p.narrowerStart)
                d->setProperty ("narrowerMin", *p.narrowerStart);
            list.add (o);
        }

        auto o = object();
        auto* d = o.getDynamicObject();
        d->setProperty ("instrument", info->instrument);
        d->setProperty ("readsTempo", native != nullptr && native->readsTempo);
        d->setProperty ("inputChannels", native != nullptr ? native->inputChannels : 2);
        // Whether it is told, beside its audio, that a sidechain feeds it,
        // and with how many values (NativePlugin::inputs).
        if (native != nullptr && native->inputs != nullptr)
        {
            auto values = [] (const std::vector<float>& from)
            {
                juce::Array<juce::var> to;
                for (const auto v : from)
                    to.add (v);
                return juce::var (to);
            };
            if (! native->inputs (false).empty())
            {
                d->setProperty ("inputs", values (native->inputs (false)));
                d->setProperty ("inputsWithSidechain", values (native->inputs (true)));
            }
        }
        d->setProperty ("params", list);
        plugins.getDynamicObject()->setProperty (type, o);
    };

    juce::Array<juce::var> generators;
    auto addGenerator = [&generators] (const char* type, const sync::InstrumentPlugin* row)
    {
        const auto& info = model::getGeneratorTypeInfo (type);
        auto o = object();
        auto* d = o.getDynamicObject();
        d->setProperty ("type", type);
        d->setProperty ("family", familyName (info.family));
        d->setProperty ("heardInMix", info.heardInMix);
        d->setProperty ("keepsState", info.keepsPluginState);
        d->setProperty ("pitchBend", info.readsPitchBend);
        d->setProperty ("modWheel", info.readsModWheel);
        d->setProperty ("singDynamics", info.readsSingDynamics);
        d->setProperty ("sungPitch", info.drawsSungPitch);
        d->setProperty ("singsLyrics", info.singsLyrics);
        if (row != nullptr)
        {
            d->setProperty ("plugin", row->pluginType);
            d->setProperty ("content", contentName (row->content));
            d->setProperty ("english", row->englishLyrics);
            d->setProperty ("newState", propertiesOf (sync::newInstrumentState (row->pluginType)));
        }
        generators.add (o);
    };

    for (const auto& row : sync::getInstrumentPlugins())
    {
        addGenerator (row.generatorType, &row);
        addPlugin (row.pluginType);
    }
    for (const auto* type : { G::audioType, G::referenceType, G::visualSamplerType, G::visualPianoRollType, G::visualSpectrumType,
                              G::visualTextType, G::visualColourType, G::visualPortraitType })
        addGenerator (type, nullptr);

    juce::Array<juce::var> effects;
    for (const auto& row : plugins::getEffectDescriptors())
    {
        auto o = object();
        auto* d = o.getDynamicObject();
        const auto engine = plugins::getEngineEffectType (row.type);
        d->setProperty ("type", row.type);
        d->setProperty ("name", row.menuName);
        if (row.legacyType != nullptr)
            d->setProperty ("legacy", row.legacyType);
        d->setProperty ("plugin", engine);
        d->setProperty ("followsKick", row.sidechain == plugins::EffectSidechain::kickTrigger);
        d->setProperty ("newState", propertiesOf (plugins::newEffectState (row.type)));
        effects.add (o);
        addPlugin (engine);
    }

    auto root = object();
    root.getDynamicObject()->setProperty ("note", "Written by carve-render --dump-web-tables; do not edit by hand.");
    root.getDynamicObject()->setProperty ("generators", generators);
    root.getDynamicObject()->setProperty ("effects", effects);
    root.getDynamicObject()->setProperty ("plugins", plugins);

    if (! file.replaceWithText (juce::JSON::toString (root) + "\n", false, false, "\n"))
    {
        std::cerr << "dump-web-tables: cannot write " << file.getFullPathName() << "\n";
        return 1;
    }

    std::cout << generators.size() << " generator types, " << effects.size() << " effect types -> " << file.getFullPathName() << "\n";
    return 0;
}

} // namespace carve::test

#include "RustWavetableEngine.h"

#include "WavetableParams.h"

namespace carve::kernels::wt::rust
{

namespace
{
    std::shared_ptr<const RustTable> share (const RustTable* t)
    {
        if (t == nullptr)
            return {};

        return { t, [] (const RustTable* p) { carve_wt_table_release (p); } };
    }

    CarveWtEnv toC (const EnvSettings& e) noexcept
    {
        return { e.attack, e.decay, e.sustain, e.release };
    }

    // Field for field; the enums are numbered as carve-core numbers them.
    CarveWtSettings toC (const Settings& s) noexcept
    {
        CarveWtSettings c {};

        for (size_t i = 0; i < 2; ++i)
        {
            const auto& o = s.osc[i];
            c.osc[i] = { o.on, o.position, o.semitones, o.cents, o.level, o.pan, o.voices,
                         o.detune, o.blend, o.width, o.phase, o.randomPhase, (int32_t) o.warp, o.warpAmount };

            const auto& l = s.lfo[i];
            c.lfo[i] = { (int32_t) l.shape, l.rateHz, l.retrigger };
        }

        c.sub_on = s.subOn;
        c.sub_shape = s.subShape;
        c.sub_octave = s.subOctave;
        c.sub_level = s.subLevel;
        c.noise_on = s.noiseOn;
        c.noise_level = s.noiseLevel;
        c.noise_colour = s.noiseColour;
        c.filter = (int32_t) s.filter;
        c.cutoff = s.cutoff;
        c.resonance = s.resonance;
        c.drive = s.drive;
        c.key_track = s.keyTrack;
        c.env_amount = s.envAmount;
        c.amp = toC (s.amp);
        c.env2 = toC (s.env2);
        c.env3 = toC (s.env3);

        for (size_t i = 0; i < (size_t) numModSlots; ++i)
            c.mod_slots[i] = { s.mod[i].source, s.mod[i].dest, s.mod[i].amount };

        c.polyphony = s.polyphony;
        c.legato = s.legato;
        c.glide = s.glide;
        c.bend_range = s.bendRange;
        c.velocity = s.velocity;
        c.volume = s.volume;
        return c;
    }

    static_assert (numModSlots == CARVE_WT_NUM_MOD_SLOTS);
}

namespace
{
    int factoryIndexOf (const juce::ValueTree& state, int osc)
    {
        return juce::jlimit (0, carve_wt_num_factory_tables() - 1,
                             (int) state.getProperty (ids::oscTable (osc), osc == 0 ? defaultTableA : defaultTableB));
    }

    std::shared_ptr<const Table> makeView (const juce::String& name, std::shared_ptr<const RustTable> synth)
    {
        size_t numFrames = 0;
        const auto* frames = carve_wt_table_raw (synth.get(), &numFrames);
        return Table::view (name, (int) numFrames, frames, std::move (synth));
    }
}

LoadedTable loadTable (const juce::ValueTree& state, int osc)
{
    LoadedTable loaded;
    juce::String name;

    // The frames as stored, not wt::Table::raw: that is already normalised,
    // and normalising it a second time would not give the same bits.
    if (const auto frames = loadImportedFrames (state, osc); ! frames.empty())
    {
        loaded.synth = share (carve_wt_table_from_frames (frames.data(), frames.size()));
        name = state.getChildWithName (ids::importedTable (osc))["name"].toString();
    }

    if (loaded.synth == nullptr)
    {
        const int index = factoryIndexOf (state, osc);
        loaded.synth = share (carve_wt_table_factory (index));
        name = getFactoryTableName (index);
    }

    loaded.view = makeView (name, loaded.synth);
    return loaded;
}

std::shared_ptr<const Table> viewTable (const juce::ValueTree& state, int osc, std::shared_ptr<const RustTable> synth)
{
    if (synth == nullptr)
        return nullptr;

    // Named as loadTable names it: the import's, if it has frames to play.
    const auto imported = state.getChildWithName (ids::importedTable (osc));
    const auto name = imported.isValid() && ! loadImportedFrames (state, osc).empty()
                          ? imported["name"].toString()
                          : getFactoryTableName (factoryIndexOf (state, osc));

    return makeView (name, std::move (synth));
}

//==============================================================================
Engine::Engine() : engine (carve_wt_engine_new())
{
    // The struct is laid out by this header and by the library's Rust; a
    // header from another carve-core than the one linked would misread it.
    jassert (carve_wt_settings_size() == sizeof (CarveWtSettings));

    for (auto& p : livePosition)
        p.store (-1.0f);
}

Engine::~Engine() = default;

void Engine::prepare (double sampleRate)
{
    carve_wt_engine_prepare (engine.get(), sampleRate);
    voiceCount.store (0);

    for (auto& p : livePosition)
        p.store (-1.0f);
}

void Engine::reset (double sampleRate)
{
    engine.reset (carve_wt_engine_new());
    prepare (sampleRate);
}

void Engine::setTables (const RustTable* a, const RustTable* b) noexcept
{
    carve_wt_engine_set_tables (engine.get(), a, b);
}

void Engine::setSettings (const Settings& s) noexcept
{
    const auto c = toC (s);
    carve_wt_engine_set_settings (engine.get(), &c);
}

void Engine::handle (const juce::MidiMessage& m) noexcept
{
    carve_wt_engine_handle_midi (engine.get(), m.getRawData(), (size_t) m.getRawDataSize());
}

void Engine::allNotesOff() noexcept
{
    carve_wt_engine_all_notes_off (engine.get());
}

void Engine::render (float* left, float* right, int numSamples) noexcept
{
    carve_wt_engine_render (engine.get(), left, right, numSamples);

    voiceCount.store (carve_wt_engine_voice_count (engine.get()), std::memory_order_relaxed);

    for (int o = 0; o < 2; ++o)
        livePosition[(size_t) o].store (carve_wt_engine_live_position (engine.get(), o), std::memory_order_relaxed);
}

} // namespace carve::kernels::wt::rust

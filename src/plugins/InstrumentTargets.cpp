#include "InstrumentTargets.h"

#include <algorithm>
#include <cmath>

#include "AcousticDrumsPlugin.h"
#include "GabberKickPlugin.h"
#include "UtauSinger.h"
#include "VocalModelPlugin.h"

// The decoder is kept as the prototype wrote it, warnings and all.
#if defined (__clang__)
 #pragma clang diagnostic push
 #pragma clang diagnostic ignored "-Weverything"
#elif defined (__GNUC__)
 #pragma GCC diagnostic push
 #pragma GCC diagnostic ignored "-Wconversion"
 #pragma GCC diagnostic ignored "-Wsign-conversion"
 #pragma GCC diagnostic ignored "-Wshadow"
#elif defined(_MSC_VER)
 #pragma warning(push)
 #pragma warning(disable : 4458)   // a local named like a member, which carve_strict_warnings makes an error
#endif
#include "CtdDecoder.h"
#if defined (__clang__)
 #pragma clang diagnostic pop
#elif defined (__GNUC__)
 #pragma GCC diagnostic pop
#elif defined(_MSC_VER)
 #pragma warning(pop)
#endif

#include "kernels/wavetable/RustWavetableEngine.h"

// The shells' static helpers (the property a pad is stored as, a kick's
// patch, a character's settings) are what both a shell and a window read, so
// the two store the same thing. The shells themselves are not used here.
namespace carve::plugins
{

//==============================================================================
ElectricBassTarget::Technique ElectricBassTarget::getTechnique() const
{
    const auto name = getEditState().getProperty ("technique", "hammer").toString();
    return name == "pluck" ? Technique::pluck : name == "slide" ? Technique::slide : Technique::hammer;
}

void ElectricBassTarget::setTechnique (Technique t)
{
    writeSetting ("technique", t == Technique::pluck ? "pluck" : t == Technique::slide ? "slide" : "hammer", "Technique");
}

//==============================================================================
float AcousticDrumsTarget::getValue (int pad, Param p) const
{
    const auto& spec = K::getParamSpec (p);
    const auto v = (float) getEditState().getProperty (AcousticDrumsPlugin::getPropertyId (pad, p), spec.defaultValue);
    return juce::jlimit (spec.minimum, spec.maximum, v);
}

void AcousticDrumsTarget::setValue (int pad, Param p, float value)
{
    const auto& spec = K::getParamSpec (p);
    value = juce::jlimit (spec.minimum, spec.maximum, value);
    const auto id = AcousticDrumsPlugin::getPropertyId (pad, p);

    // A knob at its default is no property at all, so a kit nobody touched
    // stores nothing.
    auto target = getEditState();
    const bool atDefault = std::abs (value - spec.defaultValue) < 1.0e-6f;

    if (atDefault ? ! target.hasProperty (id) : target[id] == juce::var (value))
        return;

    beginSettingStep ("Acoustic Drums");

    if (atDefault)
        target.removeProperty (id, getEditUndoManager());
    else
        target.setProperty (id, value, getEditUndoManager());
}

void AcousticDrumsTarget::resetPad (int pad)
{
    auto target = getEditState();

    if (auto* um = getEditUndoManager())
        um->beginNewTransaction ("Acoustic Drums");

    for (int p = 0; p < numParams; ++p)
        target.removeProperty (AcousticDrumsPlugin::getPropertyId (pad, (Param) p), getEditUndoManager());
}

const ctd::Instrument* AcousticDrumsTarget::getInstrument (int pad) const
{
    return AcousticDrumsPlugin::getInstrument (pad);
}

ctd::RenderOptions AcousticDrumsTarget::getRenderOptions (int pad) const
{
    return AcousticDrumsPlugin::getRenderOptions (pad, getEditState());
}

//==============================================================================
void VocalModelTarget::applyCharacter (int index)
{
    JUCE_ASSERT_MESSAGE_THREAD

    // One undo step for the lot.
    if (auto* um = getEditUndoManager())
        um->beginNewTransaction();

    for (const auto& [id, value] : VocalModelPlugin::getCharacterSettings (index))
    {
        auto* parameter = findParameter (id.toString());
        jassert (parameter != nullptr);   // a character names a knob this plugin does not have

        if (parameter != nullptr)
            parameter->setValueInCurrentTransaction ((float) value);
    }
}

int VocalModelTarget::findCurrentCharacter() const
{
    auto& self = const_cast<VocalModelTarget&> (*this);   // findParameter is not const

    for (int i = 0; i < voice::vocal::numCharacters; ++i)
    {
        const auto settings = VocalModelPlugin::getCharacterSettings (i);

        if (std::all_of (settings.begin(), settings.end(), [&self] (const auto& setting)
                         {
                             auto* parameter = self.findParameter (setting.first.toString());
                             return parameter != nullptr
                                     && std::abs ((double) parameter->getCurrentValue() - setting.second) < 1.0e-3;
                         }))
            return i;
    }

    return -1;
}

//==============================================================================
gabber::Patch GabberKickTarget::getPatch() const
{
    return GabberKickPlugin::readPatch (getEditState());
}

void GabberKickTarget::setPatch (const gabber::Patch& patch)
{
    auto target = getEditState();
    bool begun = false;

    for (const auto& [id, value] : GabberKickPlugin::patchProperties (patch))
    {
        if (target.hasProperty (id) && target[id] == value)
            continue;

        if (! std::exchange (begun, true))
            beginSettingStep ("Kick Designer");

        target.setProperty (id, value, getEditUndoManager());
    }
}

std::uint64_t GabberKickTarget::getPatchRevision() const
{
    if (auto patch = getPatch(); ! (patch == seenPatch))
    {
        seenPatch = std::move (patch);
        ++revision;
    }

    return revision;
}

//==============================================================================
std::shared_ptr<const kernels::wt::Table> WavetableTarget::getTable (int osc) const
{
    auto& s = shown[(size_t) (osc & 1)];
    const auto playing = getShared().tables[(size_t) (osc & 1)].get();

    // A view of the frames carve-core built for playing: no table built twice.
    if (playing != nullptr)
    {
        if (s.playing != playing)
            s = { playing, {}, {}, kernels::wt::rust::viewTable (getEditState(), osc, playing) };
        return s.view;
    }

    // Nothing plays it yet: the tree's own, loaded once per choice.
    const auto tree = getEditState();
    const auto imported = tree.getChildWithName (kernels::wt::ids::importedTable (osc));
    const auto index = tree.getProperty (kernels::wt::ids::oscTable (osc));

    if (s.view == nullptr || s.playing != nullptr || s.imported != imported || s.index != index)
    {
        s = { nullptr, imported, index, kernels::wt::rust::loadTable (tree, osc).view };
    }

    return s.view;
}

bool WavetableTarget::hasImportedTable (int osc) const
{
    return getEditState().getChildWithName (kernels::wt::ids::importedTable (osc)).isValid();
}

// Both are edits of the synth's tree in the song (one undo step each); what
// plays follows the song.
void WavetableTarget::selectFactoryTable (int osc, int index)
{
    beginSettingStep ("Wavetable");
    auto target = getEditState();
    kernels::wt::selectFactoryTable (target, osc, index, getEditUndoManager());
}

juce::String WavetableTarget::importTable (int osc, const juce::File& file)
{
    beginSettingStep ("Wavetable");
    auto target = getEditState();
    return kernels::wt::importTable (target, osc, file, getEditUndoManager());
}

//==============================================================================
juce::File SoundFontTarget::getLoadedFile() const
{
    const auto source = getShared().source.get();
    return source != nullptr && source->font != nullptr ? source->font->file : juce::File();
}

const std::vector<SoundFontTarget::Preset>& SoundFontTarget::getPresets() const
{
    static const std::vector<Preset> none;

    // Held, so the list handed out stays while the next source plays.
    shownSource = getShared().source.get();
    // NOLINTNEXTLINE(clang-analyzer-core.uninitialized.UndefReturn): neither arm is null; the analyser loses the static.
    return shownSource != nullptr && shownSource->font != nullptr ? shownSource->font->presets : none;
}

int SoundFontTarget::getPlayingBank() const
{
    const auto source = getShared().source.get();
    return source != nullptr && source->font != nullptr ? source->bank : 0;
}

int SoundFontTarget::getPlayingProgram() const
{
    const auto source = getShared().source.get();
    return source != nullptr && source->font != nullptr ? source->program : 0;
}

//==============================================================================
const SfzLoad* SfzTarget::getLoad() const
{
    shownSource = getShared().source.get();
    return shownSource != nullptr ? static_cast<const SfzLoad*> (shownSource->owner.get()) : nullptr;
}

ParameterPtr SfzTarget::makeControl (const kernels::sfz::Control& control) const
{
    const auto& info = K::parameters[K::firstController + (size_t) control.cc];
    auto parameter = std::make_shared<Parameter> (info.id, control.label, kernels::knobRangeOf (info), control.initial,
                                                  info.toText, getEditState());
    if (auto* um = getEditUndoManager())
        parameter->bindTo (getEditState(), um);
    return parameter;
}

juce::File SfzTarget::getLoadedFile() const
{
    const auto* load = getLoad();
    return load != nullptr ? load->file : juce::File();
}

//==============================================================================
UtauTarget::UtauTarget (PluginRef ref) : KernelTarget (std::move (ref))
{
    singer = getKey().isNotEmpty()
                 ? UtauSinger::forKey (getKey())
                 : std::make_shared<UtauSinger> (std::make_shared<UtauKernel::Shared>());
}

std::shared_ptr<const voice::Voicebank> UtauTarget::getVoicebank() const  { return singer->getVoicebank(); }
juce::String UtauTarget::getLoadError() const                           { return singer->getLoadError(); }
juce::String UtauTarget::getLastRenderError() const                     { return singer->getLastRenderError(); }
int UtauTarget::getNumPending() const                                   { return singer->getNumPending(); }
int UtauTarget::getNumFailed() const                                    { return singer->getNumFailed(); }
void UtauTarget::setOutputGainDb (double db)                            { singer->setOutputGainDb (db); }

} // namespace carve::plugins

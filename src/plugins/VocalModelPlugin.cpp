#include "VocalModelPlugin.h"
#include "InstrumentData.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace vocal = voice::vocal;

namespace
{
    // The singer the sync keeps for the plugin being made (LiveShared), or one
    // of the shell's own, writing into the shell's Shared.
    std::shared_ptr<VocalModelSinger> singerFor (VocalModelPlugin& shell)
    {
        if (const auto key = LiveShared::ScopedCreation::creatingFor(); key.isNotEmpty())
            return VocalModelSinger::forKey (key);
        return std::make_shared<VocalModelSinger> (
            std::shared_ptr<VocalModelKernel::Shared> (std::shared_ptr<VocalModelKernel::Shared>(), &shell.getShared()));
    }
}

VocalModelPlugin::VocalModelPlugin (te::PluginCreationInfo info) : KernelPlugin (info), singer (singerFor (*this))
{
    liveLyric.referTo (state, "liveLyric", getUndoManager(), {});
    englishValue.referTo (state, "english", nullptr, false);
    singer->setState (getEditState());
    singer->setEnglish (englishValue.get());
}

VocalModelPlugin::~VocalModelPlugin()
{
    // Before the members go, as KernelPlugin's own call would be too late
    // for a listener that looks at this class.
    notifyListenersOfDeletion();
}

void VocalModelPlugin::bindModelState (juce::ValueTree modelState, juce::UndoManager* um, const juce::String& modelKey)
{
    KernelPlugin::bindModelState (modelState, um, modelKey);
    singer->setState (getEditState());
}

void VocalModelPlugin::setEnglish (bool english)
{
    JUCE_ASSERT_MESSAGE_THREAD
    englishValue = english;
    singer->setEnglish (english);
}

void VocalModelPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    te::copyPropertiesToCachedValues (v, englishValue);

    // Not through copyPropertiesToCachedValues: its String (var) cast is
    // ambiguous under MSVC, which stops the Windows build.
    if (auto p = v.getPropertyPointer (liveLyric.getPropertyID()))
        liveLyric = p->toString();
    else
        liveLyric.resetToDefault();

    KernelPlugin::restorePluginStateFromValueTree (v);
    singer->setEnglish (englishValue.get());
}

//==============================================================================
// Characters

std::vector<std::pair<juce::Identifier, double>> VocalModelPlugin::getCharacterSettings (int index)
{
    const auto& c = vocal::getCharacter (index);

    return { { "tractLength", c.tractLength }, { "fold", c.fold }, { "resonance", c.resonance },
             { "breath", c.breath }, { "press", c.press }, { "register", c.registerMix },
             { "jitter", c.jitter }, { "shimmer", c.shimmer }, { "throat", c.throat },
             { "pharynx", c.pharynx }, { "twang", c.twang }, { "nasal", c.nasal },
             { "clarity", c.clarity }, { "vibrato", c.vibrato }, { "vibratoRate", c.vibratoRate },
             { "drift", c.drift }, { "brightness", c.brightness }, { "body", c.body },
             { "ring", c.ring }, { "air", c.air } };
}

void VocalModelPlugin::applyCharacter (int index)
{
    JUCE_ASSERT_MESSAGE_THREAD

    // One undo step for the lot.
    if (auto* um = getEditUndoManager())
        um->beginNewTransaction();

    for (const auto& [id, value] : getCharacterSettings (index))
    {
        auto* parameter = findParameter (id.toString());
        jassert (parameter != nullptr);   // a character names a knob this plugin does not have

        if (parameter != nullptr)
            parameter->setValueInCurrentTransaction ((float) value);
    }
}

int VocalModelPlugin::findCurrentCharacter() const
{
    auto& self = const_cast<VocalModelPlugin&> (*this);   // findParameter is not const

    for (int i = 0; i < vocal::numCharacters; ++i)
    {
        const auto settings = getCharacterSettings (i);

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

} // namespace carve::plugins

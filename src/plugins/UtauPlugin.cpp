#include "UtauPlugin.h"

namespace carve::plugins
{

namespace
{
    // The singer the sync keeps for the plugin being made (LiveShared), or one
    // of the shell's own, writing into the shell's Shared.
    std::shared_ptr<UtauSinger> singerFor (UtauPlugin& shell)
    {
        if (const auto key = LiveShared::ScopedCreation::creatingFor(); key.isNotEmpty())
            return UtauSinger::forKey (key);
        return std::make_shared<UtauSinger> (
            std::shared_ptr<UtauKernel::Shared> (std::shared_ptr<UtauKernel::Shared>(), &shell.getShared()));
    }
}

UtauPlugin::UtauPlugin (te::PluginCreationInfo info) : KernelPlugin (info), singer (singerFor (*this))
{
}

UtauPlugin::~UtauPlugin()
{
    notifyListenersOfDeletion();
}

} // namespace carve::plugins

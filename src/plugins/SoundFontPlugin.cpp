#include "SoundFontPlugin.h"

#include <algorithm>

namespace carve::plugins
{

const std::vector<SoundFontPlugin::Preset>& SoundFontPlugin::getPresets() const
{
    static const std::vector<Preset> none;
    // NOLINTNEXTLINE(clang-analyzer-core.uninitialized.UndefReturn): neither arm is null; the analyser loses the static.
    return font != nullptr ? font->presets : none;
}

void SoundFontPlugin::setSource (const juce::File& file, int bank, int program)
{
    JUCE_ASSERT_MESSAGE_THREAD

    const bool sameFile = font != nullptr && file == loadedFile
                            && file.getLastModificationTime() == loadedStamp;

    if (sameFile && bank == requestedBank && program == requestedProgram)
        return;

    requestedBank = bank;
    requestedProgram = program;

    if (! sameFile)
    {
        std::shared_ptr<Font> newFont;

        if (file == juce::File())
            loadError = {};
        else if (! file.existsAsFile())
            loadError = "File not found: " + file.getFileName();
        else if ((newFont = Font::load (file)) == nullptr)
            loadError = "Not an SF2 file this can read: " + file.getFileName();
        else
            loadError = {};

        font = std::move (newFont);
        loadedFile = font != nullptr ? file : juce::File();
        loadedStamp = font != nullptr ? file.getLastModificationTime() : juce::Time();
    }

    // A preset the font lacks falls back to its first.
    if (font != nullptr && ! font->presets.empty()
         && std::none_of (font->presets.begin(), font->presets.end(),
                          [&] (const Preset& p) { return p.bank == bank && p.program == program; }))
    {
        bank = font->presets.front().bank;
        program = font->presets.front().program;
    }

    // Still nothing to play: nothing to hand over. (A file that failed is
    // tried again on every sync, as before, in case it has appeared.)
    if (font == nullptr)
        if (const auto current = getShared().source.get(); current != nullptr && current->font == nullptr)
            return;

    // Past whatever was published last, by this or by the sync filling the
    // same Shared (sync/LiveSync.h): the kernel takes only a newer serial.
    if (const auto current = getShared().source.get(); current != nullptr)
        published = std::max (published, current->serial);
    auto source = soundfont::makeSource (font, bank, program, sampleRate > 0.0 ? sampleRate : 44100.0, ++published);

    if (source == nullptr)
    {
        loadError = "Out of memory loading " + file.getFileName();
        font.reset();
        loadedFile = juce::File();
        loadedStamp = juce::Time();
        source = soundfont::makeSource (nullptr, 0, 0, 44100.0, published);
    }

    playingBank = font != nullptr ? bank : 0;
    playingProgram = font != nullptr ? program : 0;
    getShared().source.publish (std::move (source));
}

} // namespace carve::plugins

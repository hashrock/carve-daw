// Reference A/B: the analyzer and Mix Check windows, and what the reference
// player plays as the song's reference tracks are soloed and edited.

#include "MainComponent.h"
#include "sync/SongPlugins.h"
#include "sync/TempoMap.h"

namespace carve::app
{

//==============================================================================
// Reference A/B

void MainComponent::openAnalyzer()
{
    if (analyzerWindow != nullptr)
    {
        analyzerWindow->toFront (true);
        return;
    }

    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->analyzerWindow.reset();
        });
    };
    auto keyHandler = [safe = juce::Component::SafePointer (this)] (const juce::KeyPress& key)
    {
        return safe != nullptr && safe->handleGlobalKey (key);
    };

    analyzerWindow = std::make_unique<AnalyzerWindow> (*analyzer, referencePlayer.get(), std::move (onClose), std::move (keyHandler));
}

void MainComponent::mixCheckSongChanged()
{
    if (mixCheckWindow != nullptr)
        mixCheckWindow->songChanged();
}

void MainComponent::openMixCheck()
{
    if (mixCheckWindow != nullptr)
    {
        mixCheckWindow->toFront (true);
        return;
    }

    // The song as it sounds now: a copy, with what the external plugins
    // hold of their own copied into it, as a save does.
    auto snapshot = [this]
    {
        auto document = song.state.createCopy();

        if (liveSync != nullptr)
        {
            // The instances kept for the song's plugins, a plugin just added
            // included.
            liveSync->flush();

            sync::storeHostedPluginStates (model::Song (document));
        }
        return document;
    };
    auto seek = [safe = juce::Component::SafePointer (this)] (double beat)
    {
        if (safe != nullptr)
            safe->seekToSongBeat (beat);
    };
    auto onClose = [safe = juce::Component::SafePointer (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->mixCheckWindow.reset();
        });
    };
    auto keyHandler = [safe = juce::Component::SafePointer (this)] (const juce::KeyPress& key)
    {
        return safe != nullptr && safe->handleGlobalKey (key);
    };

    mixCheckWindow = std::make_unique<MixCheckWindow> (std::move (snapshot), std::move (seek),
                                                       std::move (onClose), std::move (keyHandler));
}

// What the reference player plays follows the song: the soloed reference
// track's clips, at their places (from the first of them in Pattern mode, as
// the pattern loops from zero), its fader as a trim. One reference is heard
// at a time -- a reference soloed unsolos any other, the way radio buttons
// do -- and the meter takes the reference's colour while it is playing.
void MainComponent::updateReferencePlayer()
{
    if (referencePlayer == nullptr)
        return;

    // carve-core plays it at the device's rate (and so after a device change).
    referencePlayer->setPlaybackRate (AudioDevices::currentSampleRate());

    std::vector<model::Generator> soloed;

    for (const auto& generator : song.getGenerators())
        if (generator.isReference() && generator.isSoloed())
            soloed.push_back (generator);

    // A solo click keeps the references exclusive itself (Generator::setSoloed).
    // Two can still arrive together -- from a file, or an undone delete
    // bringing a soloed one back -- and then the one that was not already
    // playing wins.
    if (soloed.size() > 1)
    {
        auto keep = std::find_if (soloed.begin(), soloed.end(),
                                  [this] (const model::Generator& g) { return g.getId() != lastSoloedReference; });

        for (auto& g : soloed)
            if (g.getId() != keep->getId())
                g.setSoloed (false);

        soloed = { *keep };
    }

    const auto* active = soloed.empty() ? nullptr : &soloed.front();

    if (active != nullptr)
        lastSoloedReference = active->getId();

    // The clips of the soloed reference, or failing that the one last
    // soloed, so the player has it loaded before it is asked for.
    std::optional<model::Generator> source;

    for (const auto& generator : song.getGenerators())
        if (generator.isReference() && (active != nullptr ? generator.getId() == active->getId()
                                                           : generator.getId() == lastSoloedReference))
            source = generator;

    std::vector<plugins::ReferencePlayer::Clip> clips;
    double firstStart = 0.0;
    const sync::TempoMap tempo (song);

    if (source)
        for (const auto& placement : song.getPlaylist().getAudioClips())
            if (placement.getGeneratorId() == source->getId() && placement.getFile().existsAsFile())
            {
                plugins::ReferencePlayer::Clip clip;
                clip.file = placement.getFile();
                clip.start = tempo.secondsAt (placement.getStart());
                clip.length = placement.getLengthSeconds();
                clip.fileOffset = placement.getOffsetSeconds();
                firstStart = clips.empty() ? clip.start : juce::jmin (firstStart, clip.start);
                clips.push_back (clip);
            }

    referencePlayer->setClips (std::move (clips),
                               source ? source->getVolumeDb() : 0.0f,
                               ! source || source->isReferenceLevelMatched(),
                               patternMode ? firstStart : 0.0);

    const bool listening = active != nullptr;
    referencePlayer->setListening (listening);
    transportBar->setListeningToReference (listening);
}

// Backslash: the last soloed reference's solo, flipped -- A/B from the keys.
// The first reference when that one has been deleted (or none was soloed
// yet): it used to do nothing at all once the last soloed one was gone.
void MainComponent::toggleReferenceSolo()
{
    std::optional<model::Generator> target;

    for (auto generator : song.getGenerators())
        if (generator.isReference())
        {
            if (! target)
                target = generator;

            if (generator.getId() == lastSoloedReference)
            {
                target = generator;
                break;
            }
        }

    if (! target)
    {
        showTransientMessage (TRANS ("No reference track: add one with + Generator > Reference track"));
        return;
    }

    lastSoloedReference = target->getId();
    target->setSoloed (! target->isSoloed());
    updateReferencePlayer();
}

} // namespace carve::app

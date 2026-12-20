// Bouncing: rendering a generator, or the stretch of song under a clip, to
// an audio file and putting it back in the song as audio (or as a break
// slicer's loop).

#include "MainComponent.h"
#include "MessageBoxes.h"
#include "sync/TempoMap.h"
#include "AppFiles.h"

namespace carve::app
{

namespace
{
    juce::String describeBars (const model::Song& song, double startBeat, double endBeat)
    {
        const auto first = song.toBarsAndBeats (startBeat).bar + 1;
        const auto last = song.toBarsAndBeats (juce::jmax (startBeat, endBeat - 1.0e-9)).bar + 1;

        return first == last ? TRANS ("Bar <n>").replace ("<n>", juce::String (first))
                             : TRANS ("Bars <first>-<last>").replace ("<first>", juce::String (first))
                                                            .replace ("<last>", juce::String (last));
    }
}

std::optional<MainComponent::BounceRange> MainComponent::bounceRangeFor (const juce::String& generatorId,
                                                                        juce::String& whyNot) const
{
    const auto generator = song.findGenerator (generatorId);

    if (! generator || liveSync == nullptr)
        return std::nullopt;

    BounceRange range;

    if (patternMode)
    {
        // Each auditioned pattern starts at beat zero, so its one time round
        // is what Pattern mode plays for it.
        if (const auto& audition = liveSync->getAudition())
            if (const auto* entry = audition->findEntry (generatorId))
                if (const auto pattern = generator->findPattern (entry->patternId))
                {
                    range.endBeat = pattern->getLengthBeats();

                    const auto beatsPerBar = song.getTimeSigAt (0.0).getBeatsPerBar();
                    const auto bars = range.endBeat / beatsPerBar;
                    const auto length = std::abs (bars - std::round (bars)) < 1.0e-6
                                            ? (std::round (bars) == 1.0 ? TRANS ("<n> bar") : TRANS ("<n> bars"))
                                                  .replace ("<n>", juce::String ((int) std::round (bars)))
                                            : TRANS ("<n> beats").replace ("<n>", juce::String (range.endBeat, 2));

                    range.description = TRANS ("Pattern \"<name>\" (<length>)").replace ("<name>", pattern->getName())
                                                                                .replace ("<length>", length);
                }

        if (range.endBeat <= 0.0)
        {
            whyNot = TRANS ("No pattern to bounce");
            return std::nullopt;
        }

        return range;
    }

    range.fromSong = true;

    if (song.hasLoopRange())
    {
        range.startBeat = song.getLoopStart();
        range.endBeat = song.getLoopEnd();
        range.description = TRANS ("<bars> (Loop)").replace ("<bars>", describeBars (song, range.startBeat, range.endBeat));
    }
    else
    {
        range.endBeat = song.getLengthBeats();
        range.description = TRANS ("Whole Song (<bars>)").replace ("<bars>", describeBars (song, 0.0, range.endBeat));
    }

    if (range.endBeat <= range.startBeat)
    {
        whyNot = TRANS ("The song is empty");
        return std::nullopt;
    }

    return range;
}

void MainComponent::bounceGenerator (const juce::String& generatorId, bool toSlicer)
{
    juce::String whyNot;

    if (const auto range = bounceRangeFor (generatorId, whyNot))
        startBounce (generatorId, *range, toSlicer);
    else if (whyNot.isNotEmpty())
        showNativeMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Bounce"),
                           TRANS ("<reason>.").replace ("<reason>", whyNot));
}

void MainComponent::bounceClip (const model::PlaylistClip& clip, bool toSlicer)
{
    const auto generator = song.findGenerator (clip.getGeneratorId());
    const auto pattern = generator ? generator->findPattern (clip.getPatternId()) : std::nullopt;

    if (! pattern)
        return;

    // The clip where it sits in the song, whatever mode the transport is in.
    BounceRange range;
    range.startBeat = clip.getStart();
    range.endBeat = range.startBeat + clip.getLength (pattern->getLengthBeats());
    range.fromSong = true;
    range.description = describeBars (song, range.startBeat, range.endBeat);

    startBounce (generator->getId(), range, toSlicer);
}

void MainComponent::startBounce (const juce::String& generatorId, const BounceRange& bounceRange, bool toSlicer)
{
    auto fail = [] (const juce::String& message)
    {
        showNativeMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Bounce"), message);
    };

    const auto generator = song.findGenerator (generatorId);

    if (! generator || liveSync == nullptr)
        return;

    if ((bouncer != nullptr && bouncer->isBouncing()) || exportingSong)
        return fail (TRANS ("A render is already running."));

    if (! generator->makesSound())
        return;

    const auto startBeat = bounceRange.startBeat, endBeat = bounceRange.endBeat;

    if (endBeat <= startBeat)
        return fail (TRANS ("Nothing to bounce."));

    const sync::TempoMap tempo (song);
    const juce::Range<double> range { tempo.secondsAt (startBeat), tempo.secondsAt (endBeat) };

    // Rendered from the song: in Pattern mode the audition is the
    // patterns instead, so it is switched over for the render's length.
    bounceFromSong = bounceRange.fromSong;

    auto folder = appfiles::exports().getChildFile ("Bounces");
    const auto name = generator->getName() + " Bounce";
    const auto file = appfiles::freshChild (folder, name, ".wav");

    if (bouncer == nullptr)
    {
        bouncer = std::make_unique<TrackBouncer>();
        bouncer->onRenderingChanged = [safe = juce::Component::SafePointer (this)] (bool rendering)
        {
            if (safe == nullptr)
                return;

            safe->bouncing = rendering;
            safe->updateCoreSuspension();

            if (rendering && safe->bounceFromSong && safe->liveSync != nullptr)
                safe->liveSync->setAudition (std::nullopt);   // synchronous: the render sees the song

            // What the render reads beside the song, caught up with it (as
            // an export's start does).
            if (rendering && safe->liveSync != nullptr)
                safe->liveSync->flush();

            if (! rendering)
                safe->updateAudition();
        };
    }

    const auto lengthBeats = endBeat - startBeat;

    // A pattern in Pattern mode, as it is auditioned; the song otherwise.
    bouncer->audition = bounceFromSong ? std::nullopt : liveSync->getAudition();
    bouncer->mastering = masteringMode;

    // The song now, not when the bouncer was made: the bouncer outlives it.
    const auto error = bouncer->start (*generator, range, file, song,
        [safe = juce::Component::SafePointer (this), file, folder, toSlicer, lengthBeats, name, fail]
        (const juce::String& renderError)
        {
            if (safe == nullptr)
                return;

            // Called from the bouncer's timer, not from the window.
            safe->bounceWindow.reset();

            if (renderError.isNotEmpty())
                return fail (TRANS ("The bounce failed: <error>").replace ("<error>", renderError));

            safe->generatorController->rememberBounce (file);

            if (toSlicer)
                safe->generatorController->addSlicerFromBounce (file, lengthBeats, name);
            else
            {
                safe->setBrowserShown (true);
                safe->browser.setFolder (folder);
            }
        });

    if (error.isNotEmpty())
        return fail (error);

    bounceWindow = std::make_unique<BounceProgressWindow> (generator->getName(),
        [safe = juce::Component::SafePointer (this)]
        {
            return safe != nullptr && safe->bouncer != nullptr ? safe->bouncer->getProgress() : 0.0f;
        },
        [safe = juce::Component::SafePointer (this)]
        {
            if (safe == nullptr)
                return;

            if (safe->bouncer != nullptr)
                safe->bouncer->cancel();

            // From the window's own button: it goes once its click is done.
            juce::MessageManager::callAsync ([safe]
            {
                if (safe != nullptr)
                    safe->bounceWindow.reset();
            });
        });
}

} // namespace carve::app

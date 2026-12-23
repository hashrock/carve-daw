#include "VisualRenderer.h"

#include <cmath>

namespace carve::visual
{

namespace
{
    using Effect = model::VisualLook::Effect;
    using PlayMode = model::VisualLook::PlayMode;
    using Rate = model::VisualLook::Rate;

    // A repeatable pseudo-random number in -1..1 for a whole number: what a
    // shake jitters by, so the same frame of the same song always shakes the
    // same way -- on screen, in the export, and on every export.
    float jitter (uint32_t n)
    {
        n ^= n >> 16;
        n *= 0x7feb352dU;
        n ^= n >> 15;
        n *= 0x846ca68bU;
        n ^= n >> 16;
        return (float) (n & 0xffff) / 32767.5f - 1.0f;
    }

    // Which frame of an animation is up, `beats`/`seconds` after its hit.
    size_t frameFor (const Media& media, const model::VisualLook& look, double beats, double seconds)
    {
        const auto count = media.frames.size();

        if (count <= 1)
            return 0;

        long long step = 0;

        switch (look.getRate())
        {
            case Rate::sixteenth:  step = (long long) std::floor (beats * 4.0); break;
            case Rate::eighth:     step = (long long) std::floor (beats * 2.0); break;
            case Rate::quarter:    step = (long long) std::floor (beats); break;
            case Rate::fps8:       step = (long long) std::floor (seconds * 8.0); break;
            case Rate::fps12:      step = (long long) std::floor (seconds * 12.0); break;
            case Rate::source:
            {
                // Walk the GIF's own timings: whole loops first, then into the
                // one under way.
                const auto total = media.getTotalSeconds();

                // No timings of its own (a flipbook whose speed was never
                // chosen): a dozen a second, as its editor plays it.
                if (total <= 0.0)
                {
                    step = (long long) std::floor (seconds * 12.0);
                    break;
                }

                const auto loops = std::floor (seconds / total);
                auto t = seconds - loops * total;
                long long index = 0;

                while (index + 1 < (long long) count && t >= media.delaysSeconds[(size_t) index])
                    t -= media.delaysSeconds[(size_t) index++];

                step = (long long) loops * (long long) count + index;
                break;
            }
        }

        step = std::max (0LL, step);
        const auto n = (long long) count;

        switch (look.getPlayMode())
        {
            case PlayMode::loop:  return (size_t) (step % n);
            case PlayMode::once:  return (size_t) std::min (step, n - 1);
            case PlayMode::pingpong:
            {
                const auto period = 2 * (n - 1);
                const auto phase = step % period;
                return (size_t) (phase < n ? phase : period - phase);
            }
        }

        return 0;
    }

    void drawHit (juce::Graphics& g, juce::Rectangle<float> area, VideoSize frame, const model::VisualHit& hit,
                  double beat, double seconds, double hitSeconds, MediaCache& cache)
    {
        const auto& look = hit.look;
        const auto media = cache.get (look.getFile());

        if (media == nullptr || media->frames.empty())
            return;

        const auto sinceBeats = std::max (0.0, beat - hit.startBeat);
        const auto sinceSeconds = std::max (0.0, seconds - hitSeconds);
        const auto& image = media->frames[frameFor (*media, look, sinceBeats, sinceSeconds)];

        // Laid out in video pixels, then scaled to the area.
        const auto scale = area.getWidth() / (float) frame.width;
        const auto amount = look.getAmount();
        auto opacity = look.getOpacity();

        // Fitted whole into the frame, centred, never enlarged past its own
        // size times the frame's scale: a small sprite stays a sprite. A
        // flipbook is the exception, drawn small to fill the frame.
        const auto fitted = juce::RectanglePlacement (juce::RectanglePlacement::centred
                                                      | (media->fillsFrame ? 0 : juce::RectanglePlacement::onlyReduceInSize))
                                .appliedTo (juce::Rectangle<float> ((float) image.getWidth(), (float) image.getHeight()),
                                            juce::Rectangle<float> ((float) frame.width, (float) frame.height));

        const auto centre = fitted.getCentre();
        auto transform = juce::AffineTransform();
        float flash = 0.0f;
        const auto frameIndex = (uint32_t) std::floor (seconds * videoFps);

        switch (look.getEffect())
        {
            case Effect::none:
                break;

            case Effect::shake:
            {
                const auto reach = 6.0f + 60.0f * amount;
                // Two clips up at once shake apart, not in step.
                const auto seed = frameIndex * 2654435761u + (uint32_t) (hit.startBeat * 97.0);
                transform = transform.translated (jitter (seed) * reach, jitter (seed ^ 0x9e3779b9u) * reach);
                break;
            }

            case Effect::bounce:
            {
                // Two hops a beat, landing on the beat and the off-beat.
                const auto hop = std::abs (std::sin (juce::MathConstants<double>::pi * sinceBeats * 2.0));
                transform = transform.translated (0.0f, -(float) hop * (20.0f + 140.0f * amount));
                break;
            }

            case Effect::zoom:
            {
                const auto punch = 1.0f + (0.1f + 0.6f * amount) * (float) std::exp (-sinceBeats * 4.0);
                transform = juce::AffineTransform::scale (punch, punch, centre.x, centre.y);
                break;
            }

            case Effect::flash:
                flash = (0.3f + 0.7f * amount) * (float) std::exp (-sinceBeats * 6.0);
                break;

            case Effect::spin:
            {
                const auto turns = sinceBeats * (0.25 + 1.75 * amount);
                transform = juce::AffineTransform::rotation ((float) (turns * juce::MathConstants<double>::twoPi),
                                                             centre.x, centre.y);
                break;
            }

            case Effect::strobe:
            {
                // On and off on sixteenths, up to on thirty-seconds.
                const auto rate = amount > 0.5f ? 8.0 : 4.0;

                if (((long long) std::floor (sinceBeats * rate)) % 2 != 0)
                    opacity = 0.0f;

                break;
            }

            case Effect::wobble:
            {
                const auto swing = (float) std::sin (sinceBeats * juce::MathConstants<double>::twoPi);
                transform = juce::AffineTransform::rotation (swing * (0.05f + 0.35f * amount), centre.x, centre.y);
                break;
            }
        }

        if (opacity <= 0.0f)
            return;

        const auto toArea = juce::AffineTransform::scale (scale).translated (area.getX(), area.getY());
        const auto imageToVideo = juce::AffineTransform::scale (fitted.getWidth() / (float) image.getWidth(),
                                                                fitted.getHeight() / (float) image.getHeight())
                                      .translated (fitted.getX(), fitted.getY());

        // Pixel for pixel when a flipbook is doubled: its dithers are drawn
        // to be seen, not smoothed into grey.
        juce::Graphics::ScopedSaveState quality (g);

        if (media->fillsFrame)
            g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality);

        g.setOpacity (opacity);
        g.drawImageTransformed (image, imageToVideo.followedBy (transform).followedBy (toArea));

        if (flash > 0.0f)
        {
            g.setColour (juce::Colours::white.withAlpha (juce::jlimit (0.0f, 1.0f, flash * opacity)));
            g.fillRect (area);
        }

        g.setOpacity (1.0f);
    }
}

VideoSize getVideoSize (model::Song::VideoShape shape)
{
    if (shape == model::Song::VideoShape::portrait)
        return { videoHeight, videoWidth };

    return { videoWidth, videoHeight };
}

VisualScene VisualScene::build (const model::Song& liveSong, const sync::Audition* audition)
{
    VisualScene scene;
    scene.songCopy = liveSong.state.createCopy();
    const model::Song song (scene.songCopy);
    scene.size = getVideoSize (song.getVideoShape());

    std::vector<model::Generator> visuals;

    // From the bottom row up, so the top row is drawn last, over the rest.
    const auto generators = song.getGenerators();

    for (auto generator = generators.rbegin(); generator != generators.rend(); ++generator)
        if (generator->isVisualSampler())
            visuals.push_back (*generator);

    const bool anySolo = std::any_of (visuals.begin(), visuals.end(),
                                      [] (const model::Generator& g) { return g.isSoloed(); });

    for (const auto& generator : visuals)
    {
        Layer layer;
        layer.generatorId = generator.getId();
        layer.drawn = ! generator.isMuted() && ! (anySolo && ! generator.isSoloed());

        // Pictures are placed on the playlist, so they show in Song mode;
        // auditioning patterns shows none.
        if (audition == nullptr)
            layer.hits = model::getVisualHits (song, generator);

        scene.layers.push_back (std::move (layer));
    }

    return scene;
}

bool VisualScene::isEmpty() const
{
    return std::none_of (layers.begin(), layers.end(), [] (const Layer& l) { return l.drawn; });
}

void renderFrame (juce::Graphics& g, juce::Rectangle<float> bounds, const VisualScene& scene,
                  double seconds, MediaCache& cache)
{
    g.setColour (juce::Colours::black);
    g.fillRect (bounds);

    if (scene.isEmpty())
        return;

    // Letterboxed to the frame's shape inside whatever it was given.
    const auto area = juce::RectanglePlacement (juce::RectanglePlacement::centred)
                          .appliedTo (juce::Rectangle<float> ((float) scene.size.width, (float) scene.size.height), bounds);

    const model::Song song (scene.songCopy);
    const auto beat = song.beatsFromSeconds (seconds);

    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (area.getSmallestIntegerContainer());
    g.setImageResamplingQuality (juce::Graphics::mediumResamplingQuality);

    for (const auto& layer : scene.layers)
        if (layer.drawn)
            for (const auto& hit : model::getShownVisualHits (layer.hits, beat))
                drawHit (g, area, scene.size, hit, beat, seconds, song.secondsFromBeats (hit.startBeat), cache);
}

juce::Image getThumbnail (MediaCache& cache, const juce::File& file)
{
    const auto media = cache.get (file);
    return media != nullptr && ! media->frames.empty() ? media->frames.front() : juce::Image();
}

} // namespace carve::visual

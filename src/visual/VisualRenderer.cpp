#include "VisualRenderer.h"

#include "PortraitShelf.h"
#include "SongOverlays.h"

#include <algorithm>
#include <cmath>

namespace carve::visual
{

namespace
{
    using Effect = model::VisualLook::Effect;
    using PlayMode = model::VisualLook::PlayMode;
    using Rate = model::VisualLook::Rate;

    // A repeatable pseudo-random number in -1..1 for a whole number: which way
    // a shake throws the picture, so the same frame of the same song always shakes the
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

    // The effect at `beat`, on the song's beat wherever the clip starts. Two
    // clips up at once shake apart, not in step.
    Motion motionOf (const model::Song& song, const model::VisualHit& hit, double beat, double seconds)
    {
        const auto frameIndex = (uint32_t) std::floor (seconds * videoFps);
        return motionAt (hit.look, model::effectRoundAt (song, beat, hit.look.getInterval()),
                         frameIndex * 2654435761u + (uint32_t) (hit.startBeat * 97.0));
    }

    juce::AffineTransform transformOf (const Motion& motion, juce::Point<float> centre)
    {
        return juce::AffineTransform::scale (motion.scale, motion.scale, centre.x, centre.y)
                   .rotated (motion.radians, centre.x, centre.y)
                   .translated (motion.x, motion.y);
    }

    void drawFlash (juce::Graphics& g, juce::Rectangle<float> area, const Motion& motion, float opacity)
    {
        if (motion.flash > 0.0f)
        {
            g.setColour (juce::Colours::white.withAlpha (juce::jlimit (0.0f, 1.0f, motion.flash * opacity)));
            g.fillRect (area);
        }
    }

    void drawSinging (juce::Graphics& g, const PortraitPicture& picture, juce::Rectangle<float> place,
                      const model::VisualPart* part, double beat, double seconds)
    {
        const auto mouth = part != nullptr ? part->getMouthAt (beat) : MouthShape::closed;
        g.drawImage (picture.at (mouth, isBlinkingAt (seconds)), place);
    }

    // What is drawn from the song: moved about its own middle, not the
    // frame's, and faded as one piece where it lies over itself.
    void drawOverlay (juce::Graphics& g, juce::Rectangle<float> area, const VisualScene& scene, model::VisualContent content,
                      const model::Song& song, const model::VisualHit& hit, double beat, double seconds, const SpectrumLevels& spectrum)
    {
        const auto motion = motionOf (song, hit, beat, seconds);
        const auto opacity = motion.hidden ? 0.0f : hit.look.getOpacity();

        if (opacity <= 0.0f)
            return;

        juce::Point<float> centre ((float) scene.size.width * 0.5f,
                                   (float) scene.size.height * hit.look.getPlace (content, scene.getShape()).position);

        if (content == model::VisualContent::text)
            centre.x = (float) scene.size.width * hit.look.getAcross();

        const PortraitPicture* portrait = nullptr;
        juce::Rectangle<float> standing;

        if (content == model::VisualContent::portrait)
        {
            const auto found = scene.portraits.find (hit.look.state[model::ids::id].toString());

            if (found == scene.portraits.end())
                return;

            portrait = found->second.get();
            standing = getPortraitPlace (hit.look.getPortraitSize(), hit.look.getAcross(), hit.look.getDown(), *portrait, scene.size);

            // From its feet, which are on the ground.
            centre = { standing.getCentreX(), juce::jmin (standing.getBottom(), (float) scene.size.height) };
        }

        const bool faded = opacity < 1.0f;

        if (faded)
            g.beginTransparencyLayer (opacity);

        {
            juce::Graphics::ScopedSaveState saved (g);
            g.addTransform (transformOf (motion, centre)
                                .followedBy (juce::AffineTransform::scale (area.getWidth() / (float) scene.size.width)
                                                 .translated (area.getX(), area.getY())));

            switch (content)
            {
                case model::VisualContent::pianoRoll:  overlay::drawPianoRoll (g, scene, hit, beat); break;
                case model::VisualContent::spectrum:   overlay::drawSpectrum (g, scene, hit.look, spectrum); break;
                case model::VisualContent::text:       overlay::drawText (g, scene, hit.look); break;
                case model::VisualContent::colour:
                    // Far over the frame, so that no effect shows an edge.
                    g.setColour (juce::Colour (hit.look.getColour()));
                    g.fillRect (juce::Rectangle<float> ((float) scene.size.width, (float) scene.size.height).expanded (4000.0f));
                    break;
                case model::VisualContent::portrait:
                    drawSinging (g, *portrait, standing, scene.findSungPart (hit.look), beat, seconds);
                    break;
                case model::VisualContent::pictures:
                case model::VisualContent::none:       break;
            }
        }

        if (faded)
            g.endTransparencyLayer();

        drawFlash (g, area, motion, opacity);
    }

    void drawHit (juce::Graphics& g, juce::Rectangle<float> area, VideoSize frame, const model::Song& song,
                  const model::VisualHit& hit, double beat, double seconds, double hitSeconds, MediaCache& cache)
    {
        const auto& look = hit.look;
        const bool fills = look.getFit() == model::VisualLook::Fit::fill;
        const auto media = cache.get (look.getFile(), fills ? MediaCache::Room::cover : MediaCache::Room::inside);

        if (media == nullptr || media->frames.empty())
            return;

        const auto sinceBeats = std::max (0.0, beat - hit.startBeat);
        const auto sinceSeconds = std::max (0.0, seconds - hitSeconds);
        const auto& image = media->frames[frameFor (*media, look, sinceBeats, sinceSeconds)];

        // Laid out in video pixels, then scaled to the area.
        const auto scale = area.getWidth() / (float) frame.width;
        auto opacity = look.getOpacity();

        // Fitted whole into the frame, centred, never enlarged past its own
        // size times the frame's scale: a small sprite stays a sprite. A
        // flipbook is the exception, drawn small to fill the frame. One that is
        // to fill it is cut where it is another shape.
        const auto fitted = juce::RectanglePlacement (juce::RectanglePlacement::centred
                                                      | (fills ? juce::RectanglePlacement::fillDestination
                                                               : media->fillsFrame ? 0 : juce::RectanglePlacement::onlyReduceInSize))
                                .appliedTo (juce::Rectangle<float> ((float) image.getWidth(), (float) image.getHeight()),
                                            juce::Rectangle<float> ((float) frame.width, (float) frame.height));

        const auto motion = motionOf (song, hit, beat, seconds);
        const auto transform = transformOf (motion, fitted.getCentre());

        if (motion.hidden)
            opacity = 0.0f;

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
        drawFlash (g, area, motion, opacity);

        g.setOpacity (1.0f);
    }
}

Motion motionAt (const model::VisualLook& look, model::EffectRound round, uint32_t seed)
{
    constexpr auto pi = juce::MathConstants<double>::pi;
    const auto amount = look.getAmount();
    const auto phase = round.phase;

    // Everything hits as the round starts and is over as the next does: the
    // power says how much sooner it seems to be.
    const auto settling = [phase] (int power) { return (float) std::pow (1.0 - phase, power); };

    Motion motion;

    switch (look.getEffect())
    {
        case Effect::none:
            break;

        case Effect::shake:
        {
            // Another way every frame, as far as the round has left it.
            const auto reach = (6.0f + 60.0f * amount) * settling (2);
            const auto angle = jitter (seed) * (float) pi;
            motion.x = reach * std::cos (angle);
            motion.y = reach * std::sin (angle);
            break;
        }

        case Effect::bounce:
            // Lands as the round starts.
            motion.y = -(float) std::sin (pi * phase) * (20.0f + 140.0f * amount);
            break;

        case Effect::zoom:
            motion.scale = 1.0f + (0.1f + 0.6f * amount) * settling (3);
            break;

        case Effect::flash:
            motion.flash = (0.3f + 0.7f * amount) * settling (5);
            break;

        case Effect::spin:
        {
            // A quarter, a half, one or two whole turns a round, so that it is
            // square to the frame again on the beat. Turned on from the rounds
            // before, or a quarter turn would jump back.
            const auto turns = std::pow (2.0, juce::jlimit (-2, 1, juce::roundToInt ((amount - 0.5f) * 4.0f)));
            motion.radians = (float) (std::fmod ((round.index + phase) * turns, 1.0) * 2.0 * pi);
            break;
        }

        case Effect::strobe:
            // On, then off; past half way up, twice in the round.
            motion.hidden = (int) std::floor (phase * (amount > 0.5f ? 4.0 : 2.0)) % 2 != 0;
            break;

        case Effect::wobble:
            // Furthest over as the round starts, across and back by the next.
            motion.radians = (float) std::cos (2.0 * pi * phase) * (0.05f + 0.35f * amount);
            break;
    }

    return motion;
}

Flipbook::Shape getFlipbookShape (model::Song::VideoShape shape)
{
    return shape == model::Song::VideoShape::portrait ? Flipbook::Shape::portrait : Flipbook::Shape::landscape;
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
        if (generator->isVisual())
            visuals.push_back (*generator);

    const bool anySolo = std::any_of (visuals.begin(), visuals.end(),
                                      [] (const model::Generator& g) { return g.isSoloed(); });

    for (const auto& generator : visuals)
    {
        Layer layer;
        layer.generatorId = generator.getId();
        layer.content = generator.getVisualContent();
        layer.drawn = ! generator.isMuted() && ! (anySolo && ! generator.isSoloed());

        // Pictures are placed on the playlist, so they show in Song mode;
        // auditioning patterns shows none.
        if (audition == nullptr)
            layer.hits = model::getVisualHits (song, generator);

        if (model::outlastsSong (generator))
            for (auto& hit : layer.hits)
                if (hit.endBeat >= song.getLengthBeats() - 1.0e-6)
                    hit.endBeat += 64.0;

        scene.layers.push_back (std::move (layer));
    }

    scene.addSongContent (song);
    return scene;
}

void VisualScene::addSongContent (const model::Song& song)
{
    const auto addWords = [this] (const juce::String& line, const juce::String& font, int weight)
    {
        if (line.isNotEmpty() && ! words.contains ({ font, weight, line }))
            words[{ font, weight, line }] = overlay::pathForWords (line, font, weight);
    };

    for (const auto& layer : layers)
    {
        if (! layer.drawn)
            continue;

        for (const auto& hit : layer.hits)
        {
            if (layer.content == model::VisualContent::text)
                for (const auto& line : juce::StringArray::fromLines (hit.look.getText()))
                    addWords (line, hit.look.getFont(), hit.look.getWeight());

            const bool isPortrait = layer.content == model::VisualContent::portrait;

            if (layer.content != model::VisualContent::pianoRoll && ! isPortrait)
                continue;

            if (parts.empty())
                parts = model::getVisualParts (song);

            if (isPortrait)
            {
                const auto height = juce::roundToInt (hit.look.getPortraitSize() * (float) size.height);

                if (auto picture = getSharedPortraitShelf().get (hit.look.getPortrait().getKey(), height))
                    portraits[hit.look.state[model::ids::id].toString()] = std::move (picture);

                continue;
            }

            // Lyrics are written on a part shown by itself.
            if (const auto* part = findPart (hit.look.getSourceId()); part != nullptr && hit.look.showsLyrics())
                for (const auto& note : part->notes)
                    addWords (note.lyric, {}, model::VisualLook::defaultWeight);
        }
    }
}

const model::VisualPart* VisualScene::findPart (const juce::String& generatorId) const
{
    const auto found = std::find_if (parts.begin(), parts.end(),
                                     [&] (const model::VisualPart& part) { return part.generatorId == generatorId; });
    return found != parts.end() ? &*found : nullptr;
}

const model::VisualPart* VisualScene::findSungPart (const model::VisualLook& look) const
{
    const auto* chosen = findPart (look.getSourceId());
    return chosen != nullptr ? chosen : model::findSinger (parts);
}

juce::Rectangle<float> getPortraitPlace (float portraitSize, float across, float down, const PortraitPicture& picture, VideoSize size)
{
    constexpr float highestHead = 0.36f;

    const auto height = juce::jlimit (model::VisualLook::smallestPortrait, model::VisualLook::largestPortrait, portraitSize) * (float) size.height;
    const auto width = height * (float) picture.getWidth() / (float) picture.getHeight();
    const auto top = juce::jmax ((float) size.height - height, highestHead * (float) size.height);
    return { across * (float) size.width - width * 0.5f, top + (down - 0.5f) * (float) size.height, width, height };
}

juce::Rectangle<float> getPlacedBounds (const VisualScene& scene, model::VisualContent content, const model::VisualLook& look)
{
    if (content == model::VisualContent::text)
        return overlay::getTextBounds (scene, look);

    if (content == model::VisualContent::portrait)
        if (const auto found = scene.portraits.find (look.state[model::ids::id].toString()); found != scene.portraits.end())
            return getPortraitPlace (look.getPortraitSize(), look.getAcross(), look.getDown(), *found->second, scene.size);

    return {};
}

juce::Rectangle<float> getFrameArea (juce::Rectangle<float> bounds, VideoSize size)
{
    return juce::RectanglePlacement (juce::RectanglePlacement::centred)
               .appliedTo (juce::Rectangle<float> ((float) size.width, (float) size.height), bounds);
}

model::Song::VideoShape VisualScene::getShape() const
{
    return size.height > size.width ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape;
}

bool VisualScene::showsSpectrumAt (double seconds) const
{
    const auto shows = [] (const Layer& layer) { return layer.drawn && layer.content == model::VisualContent::spectrum; };

    if (std::none_of (layers.begin(), layers.end(), shows))
        return false;

    const auto beat = model::Song (songCopy).beatsFromSeconds (seconds);
    return std::any_of (layers.begin(), layers.end(), [&] (const Layer& layer)
    {
        return shows (layer) && ! model::getShownVisualHits (layer.hits, beat).empty();
    });
}

bool VisualScene::isEmpty() const
{
    return std::none_of (layers.begin(), layers.end(), [] (const Layer& l) { return l.drawn; });
}

void renderFrame (juce::Graphics& g, juce::Rectangle<float> bounds, const VisualScene& scene,
                  double seconds, MediaCache& cache, const SpectrumLevels* spectrum)
{
    g.setColour (juce::Colours::black);
    g.fillRect (bounds);

    if (scene.isEmpty())
        return;

    const auto area = getFrameArea (bounds, scene.size);

    const model::Song song (scene.songCopy);
    const auto beat = song.beatsFromSeconds (seconds);

    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (area.getSmallestIntegerContainer());
    g.setImageResamplingQuality (juce::Graphics::mediumResamplingQuality);

    for (const auto& layer : scene.layers)
        if (layer.drawn)
            for (const auto& hit : model::getShownVisualHits (layer.hits, beat))
            {
                if (layer.content == model::VisualContent::pictures)
                    drawHit (g, area, scene.size, song, hit, beat, seconds, song.secondsFromBeats (hit.startBeat), cache);
                else
                    drawOverlay (g, area, scene, layer.content, song, hit, beat, seconds, spectrum != nullptr ? *spectrum : SpectrumLevels {});
            }
}

juce::Image getThumbnail (MediaCache& cache, const juce::File& file)
{
    const auto media = cache.get (file);
    return media != nullptr && ! media->frames.empty() ? media->frames.front() : juce::Image();
}

} // namespace carve::visual

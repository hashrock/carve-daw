#include "QuickVideo.h"

#include <algorithm>

namespace carve::model
{

namespace
{
    constexpr const char* rollMark = "roll";
    constexpr const char* portraitMark = "portrait";
    constexpr const char* backgroundMark = "background";

    // Over the singer's head: in the middle, the notes would go by in front
    // of the mouth there is to watch.
    constexpr VisualLook::Place overPortrait { 0.27f, 0.28f };

    std::optional<Generator> findRow (const Song& song, const char* mark)
    {
        for (const auto& generator : song.getGenerators())
            if (generator.state[ids::quickVideo].toString() == mark)
                return generator;

        return std::nullopt;
    }

    std::vector<VisualClip> clipsOf (const Song& song, const Generator& row)
    {
        std::vector<VisualClip> clips;

        for (const auto& clip : song.getPlaylist().getVisualClips())
            if (clip.getGeneratorId() == row.getId())
                clips.push_back (clip);

        std::sort (clips.begin(), clips.end(), [] (const auto& a, const auto& b) { return a.getStart() < b.getStart(); });
        return clips;
    }

    std::optional<VisualLook> findLook (const Song& song, const char* mark)
    {
        if (const auto row = findRow (song, mark))
            if (const auto clips = clipsOf (song, *row); ! clips.empty())
                return VisualLook (clips.front().state);

        return std::nullopt;
    }

    // The song's without the marked rows, which are only there to be as long.
    double getLengthToFill (const Song& song)
    {
        double length = 0.0;

        for (const auto& item : song.getPlaylist().getItems())
            if (const auto row = song.findGenerator (item.getGeneratorId()); row && ! outlastsSong (*row))
                if (const auto end = item.getEndBeats (song))
                    length = std::max (length, *end);

        return length > 0.0 ? length : 4.0 * song.getTimeSigAt (0.0).getBeatsPerBar();
    }

    int indexOf (const Song& song, const Generator& row)
    {
        const auto generators = song.getGenerators();
        return (int) std::distance (generators.begin(), std::find_if (generators.begin(), generators.end(),
                                                                      [&row] (const Generator& g) { return g.getId() == row.getId(); }));
    }

    // The row and its clips, both made when they are not there.
    std::vector<VisualClip> fillRow (Song& song, const Generator& row, const juce::File& picture, double length, juce::UndoManager* um)
    {
        auto clips = clipsOf (song, row);

        if (clips.empty())
            return { song.getPlaylist().addVisualClip (row, picture, 0.0, length, um) };

        // Cut up by hand, only the last one follows the song's end.
        if (auto& last = clips.back(); last.getStart() < length)
            last.setLength (length - last.getStart(), um);

        return clips;
    }

    Generator makeRow (Song& song, const char* mark, const juce::String& name, const char* type, juce::UndoManager* um)
    {
        auto row = song.addGenerator (name, type, um);
        row.state.setProperty (ids::quickVideo, mark, um);
        return row;
    }
}

std::optional<QuickVideo> readQuickVideo (const Song& song)
{
    const auto roll = findLook (song, rollMark), portrait = findLook (song, portraitMark), background = findLook (song, backgroundMark);

    if (! roll && ! portrait && ! background)
        return std::nullopt;

    QuickVideo video;
    video.shape = song.getVideoShape();

    if (roll)
    {
        video.sourceId = song.findGenerator (roll->getSourceId()) ? roll->getSourceId() : juce::String();
        video.showsLyrics = roll->showsLyrics();
    }

    if (portrait)
    {
        video.portrait = portrait->getPortrait();
        video.portraitSize = portrait->getPortraitSize();
        video.portraitAcross = portrait->getAcross();
        video.portraitDown = portrait->getDown();
    }

    if (background)
    {
        video.picture = background->getFile();
        video.colour = background->getColour();
    }

    return video;
}

void putQuickVideo (Song& song, const QuickVideo& video, juce::UndoManager* um)
{
    const auto length = getLengthToFill (song);
    const bool hadPortrait = findRow (song, portraitMark).has_value();
    const bool hasPortrait = ! video.portrait.isEmpty();

    // The notes, in front of whatever is seen already.
    auto roll = findRow (song, rollMark);
    const bool isNew = ! roll;

    if (isNew)
    {
        roll = makeRow (song, rollMark, "Piano Roll", Generator::visualPianoRollType, um);
        const auto generators = song.getGenerators();
        const auto first = std::find_if (generators.begin(), generators.end(), [] (const Generator& g) { return g.isVisual(); });
        song.moveGenerator (*roll, (int) std::distance (generators.begin(), first), um);
    }

    for (const auto& clip : fillRow (song, *roll, {}, length, um))
    {
        VisualLook look (clip.state);
        look.setSourceId (video.sourceId, um);
        look.setShowsLyrics (video.showsLyrics, um);

        // Out of the character's way as it comes, and back as it goes, unless
        // the notes were put somewhere since.
        const bool isMoved = look.state.hasProperty (ids::visualPosition) || look.state.hasProperty (ids::visualSize);
        const auto place = look.getPlace (VisualContent::pianoRoll, video.shape);

        if (hasPortrait && ! hadPortrait && ! isMoved)
        {
            look.setPosition (overPortrait.position, um);
            look.setSize (overPortrait.size, um);
        }
        else if (! hasPortrait && hadPortrait && juce::approximatelyEqual (place.position, overPortrait.position)
                  && juce::approximatelyEqual (place.size, overPortrait.size))
        {
            look.state.removeProperty (ids::visualPosition, um);
            look.state.removeProperty (ids::visualSize, um);
        }
    }

    // Whoever sings, right behind them.
    auto singer = findRow (song, portraitMark);

    if (hasPortrait)
    {
        if (! singer)
        {
            singer = makeRow (song, portraitMark, "Character", Generator::visualPortraitType, um);
            song.moveGenerator (*singer, indexOf (song, *roll) + 1, um);
        }

        for (const auto& clip : fillRow (song, *singer, {}, length, um))
        {
            VisualLook look (clip.state);
            look.setPortrait (video.portrait, um);
            look.setSourceId (video.sourceId, um);

            if (! hadPortrait)
            {
                look.setPortraitSize (video.portraitSize, um);
                look.setAcross (video.portraitAcross, um);
                look.setDown (video.portraitDown, um);
            }
        }
    }
    else if (singer)
    {
        song.removeGenerator (*singer, um);
    }

    // What is behind it all: at the bottom, where a new row goes.
    const bool showsPicture = video.picture != juce::File();
    auto background = findRow (song, backgroundMark);

    if (background && background->showsPictures() != showsPicture)
    {
        song.removeGenerator (*background, um);
        background.reset();
    }

    if (! background)
        background = makeRow (song, backgroundMark, "Background", showsPicture ? Generator::visualSamplerType : Generator::visualColourType, um);

    for (auto& clip : fillRow (song, *background, video.picture, length, um))
    {
        VisualLook look (clip.state);

        if (! showsPicture)
        {
            look.setColour (video.colour, um);
            continue;
        }

        if (clip.getFile() != video.picture)
            clip.setFile (video.picture, um);

        if (isNew || ! look.state.hasProperty (ids::visualFit))
            look.setFit (VisualLook::Fit::fill, um);
    }

    // After the rows: a song's first makes it upright.
    if (song.getVideoShape() != video.shape || ! song.state.hasProperty (ids::videoShape))
        song.setVideoShape (video.shape, um);
}

} // namespace carve::model

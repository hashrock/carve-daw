#include "MixCheckView.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Fonts.h"

namespace carve::app
{

namespace
{
    // carve-core's, in analysis.rs: songs have no time signature yet.
    constexpr double beatsPerBar = 4.0;

    // Bar, beat and sixteenth, counted from 1: two hits a beat apart are
    // told apart.
    juce::String position (double beat)
    {
        const auto sixteenths = (int) std::floor (beat * 4.0 + 1e-6);
        const auto perBar = (int) beatsPerBar * 4;
        const auto bar = sixteenths / perBar;
        const auto inBar = sixteenths - bar * perBar;
        return juce::String (bar + 1) + "." + juce::String (inBar / 4 + 1) + "." + juce::String (inBar % 4 + 1);
    }

    juce::String decibels (double db)
    {
        // carve-core's floor for a track that never made a sound.
        if (db <= -150.0)
            return TRANS ("silent");
        return (db >= 0.0 ? "+" : "") + juce::String (db, 1) + " dB";
    }

    juce::String noteNames (const juce::var& notes)
    {
        juce::StringArray names;
        if (const auto* array = notes.getArray())
            for (const auto& n : *array)
                names.add (juce::MidiMessage::getMidiNoteName ((int) n, true, true, 3));
        return names.joinIntoString (" ");
    }

    // carve-core's names for its bands (analysis.rs BANDS), as shown.
    juce::String bandName (const juce::String& band)
    {
        if (band == "sub")      return TRANS ("Sub (20-60 Hz)");
        if (band == "low")      return TRANS ("Low (60-120 Hz)");
        if (band == "low-mid")  return TRANS ("Low-mid (120-250 Hz)");
        return band;
    }

    // The low bands in the order carve-core's spectrum.rs puts them first.
    const char* const lowBands[] = { "sub", "low", "low-mid" };

    // Side this close to the mid below 250 Hz: a low end that thins out in
    // mono and wanders on a club system.
    constexpr double wideSideDb = -12.0;

    std::vector<double> doubles (const juce::var& v)
    {
        std::vector<double> out;
        if (const auto* array = v.getArray())
            for (const auto& x : *array)
                out.push_back ((double) x);
        return out;
    }

    // One colour a track, in the chart's share strip and its key.
    juce::Colour trackColour (int index)
    {
        static const juce::uint32 colours[] = { 0xff4fc3f7, 0xffffb74d, 0xff81c784, 0xffe57373,
                                                0xffba68c8, 0xfffff176, 0xff4db6ac, 0xfff06292,
                                                0xff9575cd, 0xffa1887f };
        return juce::Colour (colours[(size_t) index % std::size (colours)]);
    }

    juce::String hertz (double hz)
    {
        return hz >= 1000.0 ? juce::String (hz / 1000.0, 0) + "k" : juce::String ((int) hz);
    }

    constexpr int tonalHeight = 216;
}

MixCheckView::MixCheckView()
{
    list.setModel (this);
    list.setRowHeight (24);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    addAndMakeVisible (list);
}

void MixCheckView::setStatus (const juce::String& text, bool isError)
{
    status = text;
    statusIsError = isError;
    repaint();
}

void MixCheckView::show (const juce::var& report, const juce::StringArray& skipped)
{
    rows.clear();
    auto add = [this] (Row::Kind kind, const juce::String& text, const juce::String& detail = {},
                       std::optional<double> beat = {}, bool warn = false)
    {
        rows.push_back ({ kind, text, detail, beat, warn });
    };

    // Every track's peak and the master's, a clip warned of where it is.
    add (Row::Kind::heading, TRANS ("Peaks"));
    const auto master = report["master"];
    auto peakRow = [&add] (const juce::String& name, const juce::var& levels)
    {
        const auto clips = levels["clips"].size();
        add (Row::Kind::peak, name, decibels ((double) levels["peak_db"])
                                        + (clips > 0 ? "  " + TRANS ("clips: <n>").replace ("<n>", juce::String (clips)) : juce::String()),
             {}, clips > 0);
    };
    peakRow (TRANS ("Master"), master);
    const auto tracks = report["tracks"];
    for (int i = 0; i < tracks.size(); ++i)
        peakRow (tracks[i]["name"].toString(), tracks[i]);

    // Where each clips, the master first: the first few of each, which is
    // where to start.
    constexpr int clipsShown = 8;
    auto clipRows = [&add] (const juce::String& name, const juce::var& levels)
    {
        const auto clips = levels["clips"];
        for (int i = 0; i < juce::jmin (clips.size(), clipsShown); ++i)
        {
            const auto& c = clips[i];
            auto detail = decibels ((double) c["peak_db"]);
            if (const auto notes = noteNames (c["notes"]); notes.isNotEmpty())
                detail << "  " << TRANS ("notes <notes>").replace ("<notes>", notes);
            add (Row::Kind::clipping, name + "  " + position ((double) c["start_beat"]), detail, (double) c["start_beat"], true);
        }
        if (clips.size() > clipsShown)
            add (Row::Kind::note, TRANS ("<n> more").replace ("<n>", juce::String (clips.size() - clipsShown)));
    };

    const auto anyClips = [&]
    {
        if (master["clips"].size() > 0)
            return true;
        for (int i = 0; i < tracks.size(); ++i)
            if (tracks[i]["clips"].size() > 0)
                return true;
        return false;
    }();
    add (Row::Kind::heading, TRANS ("Clipping"));
    if (! anyClips)
        add (Row::Kind::note, TRANS ("Nothing reaches full scale"));
    clipRows (TRANS ("Master"), master);
    for (int i = 0; i < tracks.size(); ++i)
        clipRows (tracks[i]["name"].toString(), tracks[i]);

    // Who the low end belongs to, and how wide it is.
    const auto spectrum = report["spectrum"];
    tonal.reset();
    if (spectrum.isObject())
    {
        Tonal t;
        t.edges = doubles (spectrum["edges_hz"]);
        t.master = doubles (spectrum["master"]["db"]);
        const auto lines = spectrum["tracks"];
        for (int i = 0; i < lines.size(); ++i)
        {
            t.tracks.add (lines[i]["name"].toString());
            t.shares.push_back (doubles (lines[i]["share"]));
        }
        if (t.edges.size() == t.master.size() + 1)
            tonal = std::move (t);

        add (Row::Kind::heading, TRANS ("Low end"));
        const auto side = doubles (spectrum["master"]["side_db"]);
        for (size_t b = 0; b < std::size (lowBands) && b < side.size(); ++b)
        {
            std::vector<std::pair<double, juce::String>> owners;
            for (int i = 0; i < lines.size(); ++i)
                if (const auto share = (double) lines[i]["share"][(int) b]; share >= 0.05)
                    owners.emplace_back (share, lines[i]["name"].toString());
            std::sort (owners.begin(), owners.end(), [] (const auto& x, const auto& y) { return x.first > y.first; });
            juce::StringArray names;
            for (const auto& [share, name] : owners)
                names.add (name + " " + juce::String (juce::roundToInt (share * 100.0)) + "%");

            const auto wide = side[b] > wideSideDb;
            const auto width = side[b] <= -150.0 ? TRANS ("mono")
                             : wide              ? TRANS ("wide: side <db> dB").replace ("<db>", juce::String (side[b], 1))
                                                 : TRANS ("side <db> dB").replace ("<db>", juce::String (side[b], 1));
            add (Row::Kind::peak, bandName (lowBands[b]) + "  " + width,
                 names.isEmpty() ? TRANS ("silent") : names.joinIntoString (", "), {}, wide);
        }
    }

    // Tracks loud in the same low band at once, neither burying the other.
    add (Row::Kind::heading, TRANS ("Low-band overlaps"));
    const auto overlaps = report["overlaps"];
    if (overlaps.size() == 0)
        add (Row::Kind::note, TRANS ("No two tracks share a low band"));
    for (int i = 0; i < overlaps.size(); ++i)
    {
        const auto& o = overlaps[i];
        const auto names = o["tracks"];
        const auto levels = o["levels_db"];
        add (Row::Kind::overlap,
             names[0].toString() + " / " + names[1].toString() + "  " + position ((double) o["start_beat"])
                 + " - " + position ((double) o["end_beat"]),
             bandName (o["band"].toString()) + "  " + juce::String ((double) levels[0], 1) + " / "
                 + juce::String ((double) levels[1], 1) + " dB",
             (double) o["start_beat"]);
    }

    if (! skipped.isEmpty())
    {
        add (Row::Kind::heading, TRANS ("Not in the analysis"));
        for (const auto& s : skipped)
            add (Row::Kind::note, s);
    }

    resized();
    list.updateContent();
    list.repaint();
    repaint();
}

int MixCheckView::getNumRows()
{
    return (int) rows.size();
}

void MixCheckView::paintListBoxItem (int index, juce::Graphics& g, int width, int height, bool selected)
{
    if (index < 0 || index >= (int) rows.size())
        return;

    const auto& row = rows[(size_t) index];
    auto area = juce::Rectangle<int> (0, 0, width, height).reduced (12, 0);

    if (selected && row.beat)
        g.fillAll (juce::Colours::white.withAlpha (0.08f));

    if (row.kind == Row::Kind::heading)
    {
        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.setFont (uiFont (13.0f, juce::Font::bold));
        g.drawText (row.text.toUpperCase(), area, juce::Justification::bottomLeft);
        return;
    }

    const auto text = row.kind == Row::Kind::note ? juce::Colours::white.withAlpha (0.5f)
                    : row.warn                    ? juce::Colour (0xffff8a65)
                                                  : juce::Colours::white.withAlpha (0.9f);
    g.setFont (uiFont (14.0f));
    g.setColour (text);
    g.drawText (row.text, area.removeFromLeft (width / 2), juce::Justification::centredLeft, true);
    g.setColour (juce::Colours::white.withAlpha (0.6f));
    g.drawText (row.detail, area, juce::Justification::centredLeft, true);
}

void MixCheckView::listBoxItemClicked (int index, const juce::MouseEvent&)
{
    if (index >= 0 && index < (int) rows.size() && rows[(size_t) index].beat && onSeek != nullptr)
        onSeek (*rows[(size_t) index].beat);
}

juce::Rectangle<int> MixCheckView::tonalArea() const
{
    if (! tonal)
        return {};
    return getLocalBounds().withTrimmedTop (32).removeFromTop (tonalHeight);
}

// The master's level per octave band as a curve (pink noise draws flat),
// and under each band a strip split by the tracks' shares of it, with a key.
void MixCheckView::paintTonal (juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto& t = *tonal;
    const auto bands = (int) t.master.size();
    area = area.reduced (12, 4);

    g.setFont (uiFont (13.0f, juce::Font::bold));
    g.setColour (juce::Colours::white.withAlpha (0.55f));
    g.drawText (TRANS ("Tonal balance").toUpperCase(), area.removeFromTop (20), juce::Justification::bottomLeft);
    area.removeFromTop (12);   // room for the top label, centred on its line

    // The key: as many tracks as fit on one line.
    auto key = area.removeFromBottom (18);
    g.setFont (uiFont (12.0f));
    for (int i = 0; i < t.tracks.size(); ++i)
    {
        const auto w = 16 + juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), t.tracks[i]) + 12;
        if (w > key.getWidth())
            break;
        auto item = key.removeFromLeft (w);
        g.setColour (trackColour (i));
        g.fillRect (item.removeFromLeft (10).withSizeKeepingCentre (10, 10));
        item.removeFromLeft (6);
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.drawText (t.tracks[i], item, juce::Justification::centredLeft, false);
    }

    auto labels = area.removeFromBottom (16);
    auto strip = area.removeFromBottom (10);
    area.removeFromBottom (10);
    auto plot = area.withTrimmedLeft (36);
    const auto column = (float) plot.getWidth() / (float) bands;

    // The top: the loudest band, up to the next 6 dB; 36 dB below it.
    auto top = -200.0;
    for (auto db : t.master)
        top = std::max (top, db);
    top = std::ceil (top / 6.0) * 6.0;
    const auto range = 36.0;
    auto y = [&] (double db) { return (float) plot.getY() + (float) plot.getHeight() * (float) ((top - juce::jlimit (top - range, top, db)) / range); };

    g.setFont (uiFont (11.0f));
    for (auto db = top; db >= top - range; db -= 12.0)
    {
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawLine ((float) plot.getX(), y (db), (float) plot.getRight(), y (db));
        g.setColour (juce::Colours::white.withAlpha (0.4f));
        g.drawText (juce::String ((int) db), juce::Rectangle<float> ((float) area.getX(), y (db) - 7.0f, 30.0f, 14.0f),
                    juce::Justification::centredRight, false);
    }

    juce::Path curve;
    for (int b = 0; b < bands; ++b)
    {
        const auto x = (float) plot.getX() + column * ((float) b + 0.5f);
        if (b == 0)
            curve.startNewSubPath (x, y (t.master[(size_t) b]));
        else
            curve.lineTo (x, y (t.master[(size_t) b]));

        // The band's strip, track by track.
        auto cell = juce::Rectangle<float> ((float) plot.getX() + column * (float) b, (float) strip.getY(), column, (float) strip.getHeight()).reduced (1.0f, 0.0f);
        const auto full = cell.getWidth();
        for (size_t i = 0; i < t.shares.size(); ++i)
            if ((size_t) b < t.shares[i].size())
            {
                g.setColour (trackColour ((int) i));
                g.fillRect (cell.removeFromLeft (full * (float) t.shares[i][(size_t) b]));
            }

        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.drawText (hertz (t.edges[(size_t) b]) + "-" + hertz (t.edges[(size_t) b + 1]),
                    juce::Rectangle<float> ((float) plot.getX() + column * (float) b, (float) labels.getY(), column, (float) labels.getHeight()),
                    juce::Justification::centred, false);
    }
    g.setColour (juce::Colours::white.withAlpha (0.9f));
    g.strokePath (curve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved));
    for (int b = 0; b < bands; ++b)
        g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre ({ (float) plot.getX() + column * ((float) b + 0.5f), y (t.master[(size_t) b]) }));
}

void MixCheckView::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));
    g.setFont (uiFont (13.0f));
    g.setColour (statusIsError ? juce::Colour (0xffff6b6b) : juce::Colours::white.withAlpha (0.6f));
    g.drawText (status, getLocalBounds().removeFromTop (32).reduced (12, 0), juce::Justification::centredLeft, true);

    if (tonal)
        paintTonal (g, tonalArea());
}

void MixCheckView::resized()
{
    list.setBounds (getLocalBounds().withTrimmedTop (32 + tonalArea().getHeight()));
}

} // namespace carve::app

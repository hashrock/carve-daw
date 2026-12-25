#include "MixCheckView.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Fonts.h"
#include "PhoneLayout.h"
#include "TouchMetrics.h"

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
    constexpr int timelineHeight = 230;

    std::vector<std::vector<float>> rowsOfFloats (const juce::var& v)
    {
        std::vector<std::vector<float>> out;
        if (const auto* array = v.getArray())
            for (const auto& row : *array)
            {
                auto& o = out.emplace_back();
                if (const auto* points = row.getArray())
                {
                    o.reserve ((size_t) points->size());
                    for (const auto& x : *points)
                        o.push_back ((float) (double) x);
                }
            }
        return out;
    }

    // The loudest value, up to the next 6 dB: the top of a scale.
    double scaleTop (const std::vector<double>& values)
    {
        auto top = -200.0;
        for (auto db : values)
            top = std::max (top, db);
        return std::ceil (top / 6.0) * 6.0;
    }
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
            t.trackLow.push_back (rowsOfFloats (lines[i]["low_db"]));
        }
        t.masterLow = rowsOfFloats (spectrum["master"]["low_db"]);
        t.barSecs = doubles (spectrum["bar_secs"]);
        if (const auto hop = (double) spectrum["curve_hop_secs"]; hop > 0.0)
            t.curveHop = hop;
        // The whole song at first; after that the zoom stays through every
        // re-analysis (an edit), inside the song's new length.
        if (! t.barSecs.empty())
        {
            const auto length = juce::jmax (1.0, t.barSecs.back());
            const auto span = viewEnd > viewStart ? juce::jmin (viewEnd - viewStart, length) : length;
            viewStart = juce::jlimit (0.0, length - span, viewStart);
            viewEnd = viewStart + span;
        }
        if (timelineTrack >= t.tracks.size())
            timelineTrack = -1;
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
        const auto name = o["band"].toString();
        const auto band = std::find_if (std::begin (lowBands), std::end (lowBands), [&] (const char* b) { return name == b; });
        rows.back().band = band == std::end (lowBands) ? -1 : (int) std::distance (std::begin (lowBands), band);
        rows.back().endBeat = (double) o["end_beat"];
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
    if (index < 0 || index >= (int) rows.size())
        return;
    const auto& row = rows[(size_t) index];
    if (row.beat && row.band >= 0)
        focusTimeline (row.band, *row.beat, row.endBeat);
    if (row.beat && onSeek != nullptr)
        onSeek (*row.beat);
}

juce::Rectangle<int> MixCheckView::tonalArea() const
{
    if (! tonal)
        return {};
    return getLocalBounds().withTrimmedTop (32).removeFromTop (tonalHeight + (tonal->masterLow.empty() ? 0 : timelineHeight));
}

juce::Rectangle<int> MixCheckView::chartArea() const
{
    return tonalArea().removeFromTop (tonalHeight);
}

juce::Rectangle<int> MixCheckView::timelineArea() const
{
    return tonalArea().withTrimmedTop (tonalHeight);
}

juce::Rectangle<int> MixCheckView::timelinePlot() const
{
    auto area = timelineArea().reduced (12, 4);
    area.removeFromTop (28);
    area.removeFromBottom (14);   // how to zoom
    area.removeFromBottom (16);   // bar numbers
    return area.withTrimmedLeft (36);
}

// The chart's key, one line: as many tracks as fit.
std::vector<juce::Rectangle<int>> MixCheckView::keyRects() const
{
    std::vector<juce::Rectangle<int>> out;
    if (! tonal)
        return out;
    auto key = chartArea().reduced (12, 4).removeFromBottom (18);
    const auto font = uiFont (12.0f);
    for (const auto& name : tonal->tracks)
    {
        const auto w = 16 + juce::GlyphArrangement::getStringWidthInt (font, name) + 12;
        out.push_back (w > key.getWidth() ? juce::Rectangle<int>() : key.removeFromLeft (w));
    }
    return out;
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

    // The key; a click on a track shows it in the timeline.
    area.removeFromBottom (18);
    g.setFont (uiFont (12.0f));
    const auto keys = keyRects();
    for (int i = 0; i < t.tracks.size(); ++i)
    {
        auto item = keys[(size_t) i];
        if (item.isEmpty())
            continue;
        if (i == timelineTrack)
        {
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.fillRoundedRectangle (item.toFloat().expanded (2.0f, 0.0f), 3.0f);
        }
        g.setColour (trackColour (i));
        g.fillRect (item.removeFromLeft (10).withSizeKeepingCentre (10, 10));
        item.removeFromLeft (6);
        g.setColour (juce::Colours::white.withAlpha (i == timelineTrack ? 1.0f : 0.7f));
        g.drawText (t.tracks[i], item, juce::Justification::centredLeft, false);
    }

    auto labels = area.removeFromBottom (16);
    auto strip = area.removeFromBottom (10);
    area.removeFromBottom (10);
    auto plot = area.withTrimmedLeft (36);
    const auto column = (float) plot.getWidth() / (float) bands;

    // The top: the loudest band, up to the next 6 dB; 36 dB below it.
    const auto top = scaleTop (t.master);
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

std::vector<juce::Rectangle<int>> MixCheckView::bandTabs() const
{
    std::vector<juce::Rectangle<int>> out;
    // On a phone the title and all three do not fit on the line: the tabs,
    // which say what the curves are, have it to themselves.
    if (PhoneLayout::appliesTo (getWidth()))
    {
        auto row = timelineArea().reduced (12, 0).removeFromTop (28);
        const auto count = (int) std::size (lowBands);
        const auto w = (row.getWidth() - 4 * (count - 1)) / count;
        for (int b = 0; b < count; ++b)
        {
            out.push_back (row.removeFromLeft (w));
            row.removeFromLeft (4);
        }
        return out;
    }

    auto title = timelineArea().reduced (12, 4).removeFromTop (20);
    title.removeFromLeft (150);
    const auto font = uiFont (12.0f);
    for (const auto* band : lowBands)
    {
        const auto w = juce::GlyphArrangement::getStringWidthInt (font, bandName (band)) + 16;
        out.push_back (title.removeFromLeft (w));
        title.removeFromLeft (4);
    }
    return out;
}

double MixCheckView::timeAt (float x) const
{
    const auto plot = timelinePlot().toFloat();
    return viewStart + (viewEnd - viewStart) * (double) ((x - plot.getX()) / plot.getWidth());
}

double MixCheckView::beatToSeconds (double beat) const
{
    const auto& bars = tonal->barSecs;
    if (bars.size() < 2)
        return 0.0;
    const auto bar = juce::jlimit<std::size_t> (0, bars.size() - 2, (std::size_t) juce::jmax (0.0, std::floor (beat / beatsPerBar)));
    return bars[bar] + (bars[bar + 1] - bars[bar]) * (beat / beatsPerBar - (double) bar);
}

void MixCheckView::focusTimeline (int band, double startBeat, double endBeat)
{
    if (! tonal || tonal->barSecs.empty() || band < 0 || band >= (int) std::size (lowBands))
        return;
    timelineBand = band;
    const auto length = tonal->barSecs.back();
    const auto from = beatToSeconds (startBeat), to = beatToSeconds (endBeat);
    const auto span = juce::jlimit (1.0, length, (to - from) + 2.0);
    viewStart = juce::jlimit (0.0, juce::jmax (0.0, length - span), from - 1.0);
    viewEnd = viewStart + span;
    repaint (timelineArea());
}

void MixCheckView::zoomAround (float x, double factor)
{
    if (! tonal || tonal->barSecs.empty())
        return;
    const auto length = tonal->barSecs.back();
    const auto at = timeAt (x);
    // Down to a second across: 25 ms points, 40 of them.
    const auto span = juce::jlimit (1.0, length, (viewEnd - viewStart) * factor);
    const auto ratio = (at - viewStart) / (viewEnd - viewStart);
    viewStart = juce::jlimit (0.0, length - span, at - span * ratio);
    viewEnd = viewStart + span;
    repaint (timelineArea());
}

// The low band's level over time, a curve a line: the master white, the
// tracks loud in the band in their colours, the track picked in the key on
// top. Zooms to a second across, where a kick's hits and a sidechain's dips
// show one by one.
void MixCheckView::paintTimeline (juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto& t = *tonal;
    const auto plot = timelinePlot();
    area = area.reduced (12, 4);

    auto title = area.removeFromTop (20);
    g.setFont (uiFont (13.0f, juce::Font::bold));
    g.setColour (juce::Colours::white.withAlpha (0.55f));
    if (! PhoneLayout::appliesTo (getWidth()))
        g.drawText (TRANS ("Low end over time").toUpperCase(), title, juce::Justification::bottomLeft);

    const auto tabs = bandTabs();
    g.setFont (uiFont (12.0f));
    for (size_t b = 0; b < tabs.size(); ++b)
    {
        const auto on = (int) b == timelineBand;
        g.setColour (juce::Colours::white.withAlpha (on ? 0.16f : 0.05f));
        g.fillRoundedRectangle (tabs[b].toFloat().reduced (0.0f, 1.0f), 4.0f);
        g.setColour (juce::Colours::white.withAlpha (on ? 0.95f : 0.55f));
        g.drawFittedText (bandName (lowBands[b]), tabs[b], juce::Justification::centred, 1);
    }
    g.setFont (uiFont (11.0f));
    g.setColour (juce::Colours::white.withAlpha (0.4f));
    g.drawText (isTouchUi ? TRANS ("drag: scroll, tap: playhead") : TRANS ("wheel: zoom, drag: scroll, click: playhead"), area.removeFromBottom (14), juce::Justification::centredRight);

    if (plot.isEmpty() || t.masterLow.size() <= (size_t) timelineBand || t.barSecs.empty())
        return;

    // The scale: the master's loudest low point, up to 6 dB, and 48 below.
    auto loudest = -200.0f;
    for (const auto& band : t.masterLow)
        for (auto x : band)
            loudest = std::max (loudest, x);
    const auto top = std::ceil ((double) loudest / 6.0) * 6.0;
    const auto range = 48.0;
    const auto plotF = plot.toFloat();
    auto y = [&] (double db) { return plotF.getY() + plotF.getHeight() * (float) ((top - juce::jlimit (top - range, top, db)) / range); };
    const auto start = viewStart, span = viewEnd - viewStart;
    auto x = [&] (double secs) { return plotF.getX() + plotF.getWidth() * (float) ((secs - start) / span); };

    g.setColour (juce::Colours::white.withAlpha (0.03f));
    g.fillRect (plot);
    g.setFont (uiFont (11.0f));
    for (auto db = top; db >= top - range; db -= 12.0)
    {
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawLine (plotF.getX(), y (db), plotF.getRight(), y (db));
        g.setColour (juce::Colours::white.withAlpha (0.4f));
        g.drawText (juce::String ((int) db), juce::Rectangle<float> ((float) area.getX(), y (db) - 7.0f, 30.0f, 14.0f),
                    juce::Justification::centredRight, false);
    }

    // Bar lines, numbered where there is room.
    auto lastLabel = -1.0e9f;
    for (size_t bar = 0; bar + 1 < t.barSecs.size(); ++bar)
    {
        const auto bx = x (t.barSecs[bar]);
        if (bx < plotF.getX() || bx > plotF.getRight())
            continue;
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawVerticalLine ((int) bx, plotF.getY(), plotF.getBottom());
        if (bx - lastLabel >= 36.0f)
        {
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.drawText (juce::String ((int) bar + 1), juce::Rectangle<float> (bx + 2.0f, plotF.getBottom() + 1.0f, 34.0f, 14.0f),
                        juce::Justification::centredLeft, false);
            lastLabel = bx;
        }
    }

    // A curve: where points are denser than pixels, each pixel the loudest
    // point under it, so no hit falls between two.
    // A curve. Where points are denser than pixels, each pixel spans the
    // quietest to the loudest point under it, filled: no hit falls between
    // two pixels, and a kick's hits read as a band from dip to peak.
    struct Curve
    {
        juce::Path line, range;
    };
    auto curve = [&] (const std::vector<float>& points)
    {
        Curve c;
        if (points.empty())
            return c;
        const auto hop = t.curveHop;
        const auto width = plot.getWidth();
        if (span / hop / (double) width > 1.0)
        {
            std::vector<juce::Point<float>> low, high;
            for (int p = 0; p < width; ++p)
            {
                const auto from = (size_t) juce::jmax (0.0, (start + span * p / width) / hop);
                const auto to = juce::jmin (points.size(), (size_t) juce::jmax (0.0, (start + span * (p + 1) / width) / hop) + 1);
                if (from >= to)
                    continue;
                const auto [quiet, loud] = std::minmax_element (points.begin() + (std::ptrdiff_t) from, points.begin() + (std::ptrdiff_t) to);
                const auto px = (float) plot.getX() + (float) p + 0.5f;
                low.emplace_back (px, y (*quiet));
                high.emplace_back (px, y (*loud));
            }
            if (high.empty())
                return c;
            c.range.startNewSubPath (high.front());
            for (const auto& h : high)
                c.range.lineTo (h);
            for (auto l = low.rbegin(); l != low.rend(); ++l)
                c.range.lineTo (*l);
            c.range.closeSubPath();
            c.line.startNewSubPath (high.front());
            for (const auto& h : high)
                c.line.lineTo (h);
        }
        else
        {
            const auto first = (size_t) juce::jmax (0.0, std::floor (start / hop));
            const auto last = juce::jmin (points.size(), (size_t) std::ceil ((start + span) / hop) + 2);
            for (auto i = first; i < last; ++i)
            {
                // Path::isEmpty() means no area, true after the first point too.
                if (i == first)
                    c.line.startNewSubPath (x ((double) i * hop), y (points[i]));
                else
                    c.line.lineTo (x ((double) i * hop), y (points[i]));
            }
        }
        return c;
    };
    auto draw = [&] (const Curve& c, juce::Colour colour, float thickness)
    {
        g.setColour (colour.withMultipliedAlpha (0.3f));
        g.fillPath (c.range);
        g.setColour (colour);
        g.strokePath (c.line, juce::PathStrokeType (thickness));
    };

    g.saveState();
    g.reduceClipRegion (plot);
    auto drawTrack = [&] (size_t i, bool focused)
    {
        if (t.trackLow[i].size() <= (size_t) timelineBand)
            return;
        draw (curve (t.trackLow[i][(size_t) timelineBand]),
              trackColour ((int) i).withAlpha (focused ? 1.0f : timelineTrack < 0 ? 0.85f : 0.3f), focused ? 2.0f : 1.3f);
    };
    for (size_t i = 0; i < t.trackLow.size(); ++i)
        // Only the tracks with a part of this band worth a line.
        if ((int) i != timelineTrack && (size_t) timelineBand < t.shares[i].size() && t.shares[i][(size_t) timelineBand] >= 0.02)
            drawTrack (i, false);
    draw (curve (t.masterLow[(size_t) timelineBand]), juce::Colours::white.withAlpha (0.9f), 1.6f);
    if (timelineTrack >= 0 && (size_t) timelineTrack < t.trackLow.size())
        drawTrack ((size_t) timelineTrack, true);
    g.restoreState();
}

void MixCheckView::mouseDown (const juce::MouseEvent& e)
{
    dragFrom.reset();
    dragged = false;
    if (! tonal)
        return;
    const auto keys = keyRects();
    for (size_t i = 0; i < keys.size(); ++i)
        if (keys[i].contains (e.getPosition()))
        {
            timelineTrack = timelineTrack == (int) i ? -1 : (int) i;
            repaint();
            return;
        }
    const auto tabs = bandTabs();
    for (size_t b = 0; b < tabs.size(); ++b)
        if (tabs[b].contains (e.getPosition()))
        {
            timelineBand = (int) b;
            repaint (timelineArea());
            return;
        }
    if (timelinePlot().contains (e.getPosition()))
    {
        dragFrom = e.position;
        dragViewStart = viewStart;
    }
}

void MixCheckView::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragFrom || ! tonal || tonal->barSecs.empty())
        return;
    const auto dx = e.position.x - dragFrom->x;
    if (std::abs (dx) > 3.0f)
        dragged = true;
    if (! dragged)
        return;
    const auto span = viewEnd - viewStart;
    viewStart = juce::jlimit (0.0, tonal->barSecs.back() - span, dragViewStart - span * (double) dx / (double) timelinePlot().getWidth());
    viewEnd = viewStart + span;
    repaint (timelineArea());
}

// A click (not a drag) in the curves: the playhead to that moment.
void MixCheckView::mouseUp (const juce::MouseEvent& e)
{
    if (! dragFrom || dragged || ! tonal || tonal->barSecs.size() < 2 || onSeek == nullptr)
        return;
    const auto& bars = tonal->barSecs;
    const auto secs = juce::jlimit (0.0, bars.back(), timeAt (e.position.x));
    const auto next = std::upper_bound (bars.begin(), bars.end() - 1, secs);
    const auto bar = (size_t) std::max<std::ptrdiff_t> (0, std::distance (bars.begin(), next) - 1);
    const auto length = bars[bar + 1] - bars[bar];
    const auto within = length > 0.0 ? (secs - bars[bar]) / length : 0.0;
    onSeek (((double) bar + juce::jlimit (0.0, 1.0, within)) * beatsPerBar);
}

void MixCheckView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (tonal && timelinePlot().contains (e.getPosition()))
        zoomAround (e.position.x, std::pow (2.0, (double) -wheel.deltaY * 2.0));
}

void MixCheckView::mouseMagnify (const juce::MouseEvent& e, float scale)
{
    if (tonal && timelinePlot().contains (e.getPosition()) && scale > 0.0f)
        zoomAround (e.position.x, 1.0 / (double) scale);
}

void MixCheckView::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));
    g.setFont (uiFont (13.0f));
    g.setColour (statusIsError ? juce::Colour (0xffff6b6b) : juce::Colours::white.withAlpha (0.6f));
    g.drawText (status, getLocalBounds().removeFromTop (32).reduced (12, 0), juce::Justification::centredLeft, true);

    if (tonal)
    {
        paintTonal (g, chartArea());
        if (! tonal->masterLow.empty())
            paintTimeline (g, timelineArea());
    }
}

void MixCheckView::resized()
{
    list.setBounds (getLocalBounds().withTrimmedTop (32 + tonalArea().getHeight()));
}

} // namespace carve::app

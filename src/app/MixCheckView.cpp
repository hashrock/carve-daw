#include "MixCheckView.h"

#include <cmath>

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

    list.updateContent();
    list.repaint();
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

void MixCheckView::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));
    g.setFont (uiFont (13.0f));
    g.setColour (statusIsError ? juce::Colour (0xffff6b6b) : juce::Colours::white.withAlpha (0.6f));
    g.drawText (status, getLocalBounds().removeFromTop (32).reduced (12, 0), juce::Justification::centredLeft, true);
}

void MixCheckView::resized()
{
    list.setBounds (getLocalBounds().withTrimmedTop (32));
}

} // namespace carve::app

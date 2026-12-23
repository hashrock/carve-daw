#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "Localisation.h"
#include "Palette.h"
#include "model/MidiPatternIO.h"
#include "model/UstSongImport.h"

namespace carve::app
{

// What File > Open reads: the chooser's filter, and what a drop is held to.
inline constexpr const char* songWildcard = "*.carve;*.orion";

// A file dropped on the main window that is a whole song rather than a clip
// landing at a place: it goes nowhere in particular, so the window takes it
// wherever it is let go, in Pattern mode as in Song mode. What lands at a
// place (audio, pictures) or in a panel (folders) is those components' own.
namespace songdrop
{
    enum class Kind { none, song, midi, ust };

    // A UST, or the zip it came in, with its backing beside it or not: the
    // one drop of several files that says what they are for together. A zip
    // counts by its name; what is in it is known once it is read.
    inline bool isUstDrop (const juce::StringArray& files)
    {
        bool any = false;

        for (const auto& path : files)
        {
            if (model::ustsong::hasExtensionIn (path, model::ustsong::fileWildcard))
                any = true;
            else if (! model::ustsong::hasExtensionIn (path, model::ustsong::audioWildcard))
                return false;
        }

        return any;
    }

    // Otherwise only a file on its own: with others it is unclear which the drop was
    // for, and opening one song would throw the next away.
    inline Kind kindOf (const juce::StringArray& files)
    {
        if (isUstDrop (files))
            return Kind::ust;

        if (files.size() != 1)
            return Kind::none;

        const auto has = [file = juce::File (files[0])] (const char* wildcard)
        {
            return file.hasFileExtension (juce::String (wildcard).removeCharacters ("*"));
        };

        return has (songWildcard)                ? Kind::song
             : has (model::midiio::fileWildcard) ? Kind::midi
                                                 : Kind::none;
    }
} // namespace songdrop

// Over the window while such a file is held above it: what letting go does,
// since opening replaces the song and importing adds to it.
class SongDropOverlay : public juce::Component
{
public:
    SongDropOverlay()  { setInterceptsMouseClicks (false, false); }

    void show (songdrop::Kind newKind)
    {
        kind = newKind;
        setVisible (kind != songdrop::Kind::none);
        toFront (false);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black.withAlpha (0.55f));
        g.setColour (palette::accent());
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (6.0f), 8.0f, 2.0f);

        g.setColour (juce::Colours::white);
        g.setFont (uiFont (fonts::title, juce::Font::bold));
        g.drawFittedText (kind == songdrop::Kind::midi ? TRANS ("Drop to add the MIDI file to this song")
                          : kind == songdrop::Kind::ust ? TRANS ("Drop to start a song from the UST")
                                                        : TRANS ("Drop to open the song"),
                          getLocalBounds().reduced (24), juce::Justification::centred, 2);
    }

private:
    songdrop::Kind kind = songdrop::Kind::none;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SongDropOverlay)
};

} // namespace carve::app

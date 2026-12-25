#pragma once

#include <functional>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::model { class Generator; }

namespace carve::app
{

class EditorHost;

//==============================================================================
// What the Inst tab knows about any built-in instrument editor, whichever
// plugin it edits. The tab shows one of these in its viewport and talks to it
// only through here: the editors that have more to say than their knobs --
// the slicer's cuts, the singer's voice, the kick designer filling the window
// -- say it by overriding these rather than by the tab holding a pointer of
// each editor's own type.
class InstrumentEditor : public juce::Component
{
public:
    // Plays a note through the generator's track, the way the piano roll's
    // previews do. Wired by the Inst tab for every editor; the ones with
    // nothing to play never call it.
    std::function<void (int note, int velocity)> onPreviewNote;

    // The model's half of what the editor shows, pushed on every refresh of
    // the window -- a pattern picked, a cut moved, an undo. generator is null
    // when nothing is selected. Most editors read everything from their
    // plugin and take nothing from here.
    virtual void refreshFromModel (const model::Generator* generator,
                                   const juce::String& selectedPatternId,
                                   const EditorHost& host)
    {
        juce::ignoreUnused (generator, selectedPatternId, host);
    }

    // The history an empty instrument offers (see RecentMediaList), asked for
    // when the editor is put up and again on each refresh while the
    // instrument has nothing loaded. Only the loaders have one.
    virtual void showRecentMedia (const EditorHost& host)  { juce::ignoreUnused (host); }

    // The size the window is fitted to: the one the editor is drawn for
    // (setNaturalSize), or, for one that never said, the size it is.
    virtual juce::Point<int> getPreferredSize() const  { return natural.value_or (juce::Point<int> (getWidth(), getHeight())); }

    // Called on every layout of the tab with the area the editor's viewport
    // fills, for the editors that fill the window rather than keeping their
    // own size. scrollBarThickness is what a scroll bar would take from the
    // area, should the editor end up bigger than it.
    //
    // By default an editor keeps its natural size where that fits across, and
    // folds to the area's width where it does not (a phone): the tab then
    // scrolls one way only.
    virtual void fitTo (juce::Rectangle<int> area, int scrollBarThickness)
    {
        if (! natural || area.isEmpty())
            return;

        if (area.getWidth() >= natural->x)
            return setSize (natural->x, natural->y);

        auto width = area.getWidth();
        if (getFoldedHeight (width) > area.getHeight())
            width -= scrollBarThickness;
        setSize (width, getFoldedHeight (width));
    }

protected:
    // Sizes the editor to what it is drawn for. An editor that calls this
    // also says how tall it is when narrower (getFoldedHeight).
    void setNaturalSize (int width, int height)
    {
        natural = juce::Point<int> (width, height);
        setSize (width, height);
    }

    bool isFolded() const  { return natural && getWidth() < natural->x; }

    virtual int getFoldedHeight (int width) const
    {
        juce::ignoreUnused (width);
        return natural ? natural->y : getHeight();
    }

    // fitTo for an editor whose list takes whatever room there is: as big as
    // the area, down to a size it can still be used at, past which the tab
    // scrolls. Such an editor also says its getPreferredSize, which must not
    // follow the size it was given.
    void fill (juce::Rectangle<int> area, int scrollBarThickness, juce::Point<int> minimum)
    {
        const bool across = minimum.x > area.getWidth();
        const bool down = minimum.y > area.getHeight() - (across ? scrollBarThickness : 0);
        setSize (juce::jmax (minimum.x, area.getWidth() - (down ? scrollBarThickness : 0)),
                 juce::jmax (minimum.y, area.getHeight() - (across ? scrollBarThickness : 0)));
    }

private:
    std::optional<juce::Point<int>> natural;
};

} // namespace carve::app

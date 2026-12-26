#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::test
{

// A window for a test to press that is on no screen: a component whose peer
// is this one gets its mouse events as the app does, through JUCE's own
// dispatch (Component::internalMouseDown and the rest, the Desktop's global
// listeners, what happens when a press deletes the component under it),
// which calling mouseDown by hand goes round. handleMouseEvent on it is the
// system's touch. Sent as a mouse's, though, since a desktop has no touch: JUCE
// code that asks a mouse where it is, rather than waiting to be told, gets the
// place of the machine's own (a menu's timer does: TouchMenuTests.cpp).
class WindowlessPeer : public juce::ComponentPeer
{
public:
    explicit WindowlessPeer (juce::Component& c) : juce::ComponentPeer (c, 0) {}

    void* getNativeHandle() const override                                 { return nullptr; }
    void setVisible (bool) override                                        {}
    void setTitle (const juce::String&) override                           {}
    void setBounds (const juce::Rectangle<int>&, bool) override            {}
    juce::Rectangle<int> getBounds() const override                        { return component.getBounds(); }
    juce::Point<float> localToGlobal (juce::Point<float> p) override       { return p + component.getPosition().toFloat(); }
    juce::Point<float> globalToLocal (juce::Point<float> p) override       { return p - component.getPosition().toFloat(); }
    void setMinimised (bool) override                                      {}
    bool isMinimised() const override                                      { return false; }
    bool isShowing() const override                                        { return true; }
    void setFullScreen (bool) override                                     {}
    bool isFullScreen() const override                                     { return false; }
    void setIcon (const juce::Image&) override                             {}
    bool contains (juce::Point<int> p, bool) const override                { return component.getLocalBounds().contains (p); }
    OptionalBorderSize getFrameSizeIfPresent() const override              { return {}; }
    juce::BorderSize<int> getFrameSize() const override                    { return {}; }
    bool setAlwaysOnTop (bool) override                                    { return true; }
    void toFront (bool) override                                           {}
    void toBehind (juce::ComponentPeer*) override                          {}
    bool isFocused() const override                                        { return false; }
    void grabFocus() override                                              {}
    void repaint (const juce::Rectangle<int>&) override                    {}
    void performAnyPendingRepaintsNow() override                           {}
    void setAlpha (float) override                                         {}
    juce::StringArray getAvailableRenderingEngines() override              { return { "None" }; }

private:
    void textInputRequired (juce::Point<int>, juce::TextInputTarget&) override {}
};

// A top-level component with such a peer, once addToDesktop is called.
struct WindowlessComponent : juce::Component
{
    juce::ComponentPeer* createNewPeer (int, void*) override  { return new WindowlessPeer (*this); }
};

} // namespace carve::test

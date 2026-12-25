#pragma once

#include "QuickVideoComponent.h"
#include "TouchUi.h"
#include "export/VideoEncoder.h"

namespace carve::app
{

class QuickVideoWindow final : public juce::DocumentWindow
{
public:
    using OnDone = std::function<void (bool wasPut, bool exports)>;

    QuickVideoWindow (model::Song song, juce::UndoManager& um, OnDone onDone)
        : juce::DocumentWindow (TRANS ("Quick Video"), juce::Colour (0xff232327), juce::DocumentWindow::closeButton),
          content (std::move (song), um)
    {
        content.setCanExport (canEncodeVideo());
        content.onDone = std::move (onDone);
        setContentNonOwned (&content, true);
        useSystemTitleBar (*this);
        setResizable (true, false);
        setResizeLimits (340, 420, 1400, 1600);
        centreWithSize (getWidth(), getHeight());
        setAlwaysOnTop (true);
        setVisible (true);
        toFront (true);
    }

    void closeButtonPressed() override
    {
        content.onDone (false, false);   // owner destroys this window (deferred)
    }

private:
    QuickVideoComponent content;
};

} // namespace carve::app

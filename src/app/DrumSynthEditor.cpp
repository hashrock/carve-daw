#include "DrumSynthEditor.h"

namespace carve::app
{

DrumSynthEditor::DrumSynthEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::bar),
      page (plugins::DrumSynthKernel::editorLayout,
            std::make_shared<EngineLayoutParameters> ([this] (int index) -> plugins::Parameter&
                                                      { return edited().getParameter ((size_t) index); },
                                                      [this] { return isPluginAlive(); }))
{
    auto& drums = edited();
    page.onPadPressed = [this] (int note)
    {
        if (onPreviewNote)
            onPreviewNote (note, previewVelocity);
    };

    addAndMakeVisible (page);
    setNaturalSize (page.getPreferredWidth(), PresetBar::height + page.getPreferredHeight());

    page.resetPadActivity (activityOf (drums));
    startPolling (refreshHz);
}

int DrumSynthEditor::getFoldedHeight (int width) const
{
    return PresetBar::height + page.getHeightFor (width);
}

void DrumSynthEditor::resized()
{
    auto area = getLocalBounds();
    layOutPresetBar (area);
    page.setBounds (area);
}

LayoutPage::ActivityOf DrumSynthEditor::activityOf (plugins::DrumSynthTarget& drums)
{
    return [&drums] (int drum)
    {
        const auto activity = drums.getActivity ((plugins::DrumSynthTarget::Drum) drum);
        return LayoutPage::PadActivity { activity.hits, activity.sounding };
    };
}

void DrumSynthEditor::refreshFromPlugin (plugins::DrumSynthTarget& drums)
{
    page.refresh();
    page.showPadActivity (activityOf (drums), juce::Time::getMillisecondCounterHiRes());
}

} // namespace carve::app

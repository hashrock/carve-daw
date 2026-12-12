#include "DrumSynthEditor.h"

namespace carve::app
{

DrumSynthEditor::DrumSynthEditor (plugins::DrumSynthPlugin& drums)
    : InstrumentEditorBase (drums, Presets::bar),
      page (plugins::DrumSynthKernel::editorLayout,
            std::make_shared<EngineLayoutParameters> ([&drums] (int index) -> te::AutomatableParameter&
                                                      { return drums.getParameter ((size_t) index); },
                                                      [this] { return isPluginAlive(); }))
{
    page.onPadPressed = [this] (int note)
    {
        if (onPreviewNote)
            onPreviewNote (note, previewVelocity);
    };

    addAndMakeVisible (page);
    setSize (page.getPreferredWidth(), PresetBar::height + page.getPreferredHeight());

    page.resetPadActivity (activityOf (drums));
    startPolling (refreshHz);
}

void DrumSynthEditor::resized()
{
    auto area = getLocalBounds();
    layOutPresetBar (area);
    page.setBounds (area);
}

LayoutPage::ActivityOf DrumSynthEditor::activityOf (plugins::DrumSynthPlugin& drums)
{
    return [&drums] (int drum)
    {
        const auto activity = drums.getActivity ((plugins::DrumSynthPlugin::Drum) drum);
        return LayoutPage::PadActivity { activity.hits, activity.sounding };
    };
}

void DrumSynthEditor::refreshFromPlugin (plugins::DrumSynthPlugin& drums)
{
    page.refresh();
    page.showPadActivity (activityOf (drums), juce::Time::getMillisecondCounterHiRes());
}

} // namespace carve::app

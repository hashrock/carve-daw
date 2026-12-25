#include "SlateEditor.h"

namespace carve::app
{

SlateEditor::SlateEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::bar),
      page (kernels::slate::Slate::editorLayout,
            std::make_shared<EngineLayoutParameters> ([this] (int index) -> plugins::Parameter&
                                                      { return edited().getParameter ((size_t) index); },
                                                      [this] { return isPluginAlive(); }))
{
    addAndMakeVisible (page);
    setNaturalSize (page.getPreferredWidth(), PresetBar::height + page.getPreferredHeight());
    startPolling (15);
}

int SlateEditor::getFoldedHeight (int width) const
{
    return PresetBar::height + page.getHeightFor (width);
}

void SlateEditor::resized()
{
    auto area = getLocalBounds();
    layOutPresetBar (area);
    page.setBounds (area);
}

void SlateEditor::refreshFromPlugin (plugins::SlateTarget&)
{
    page.refresh();
}

} // namespace carve::app

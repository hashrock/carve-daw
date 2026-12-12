#pragma once

#include <functional>
#include <memory>

#include "PresetManager.h"
#include "TouchUi.h"
#include "plugins/HostedInstance.h"
#include "plugins/PluginHost.h"

namespace carve::app
{

// Floating window hosting an external plugin's own editor UI
// (or a generic parameter editor if the plugin has none).
//
// The preset strip goes above the plugin's UI rather than in it: the plugin
// owns every pixel of its own editor, so there is nowhere else to put it.
class PluginEditorWindow : public juce::DocumentWindow
{
public:
    // The instance the sync keeps for the plugin's model id
    // (plugins::LiveShared), which the window holds while it is open: an
    // editor must not outlive the instance it edits. The plugin must have
    // loaded -- there is no editor to show otherwise, which is why the call
    // site tests getPlugin() first.
    PluginEditorWindow (std::shared_ptr<plugins::HostedInstance> hostedInstance, std::function<void()> onCloseCallback)
        : juce::DocumentWindow (hostedInstance->getPlugin()->getName(),
                                juce::Colours::darkgrey,
                                juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback)),
          hosted (std::move (hostedInstance))
    {
        setContentOwned (new Content (hosted), true);
        useSystemTitleBar (*this);
        centreWithSize (juce::jmax (300, getWidth()), juce::jmax (200, getHeight()));
        setVisible (true);
        toFront (true);
    }

    // The editor goes before the instance it edits: the content would
    // otherwise be deleted by ~ResizableWindow, after `hosted` let go.
    ~PluginEditorWindow() override  { clearContentComponent(); }

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();   // owner destroys this window
    }

private:
    // The plugin's editor plus the preset strip. A plugin editor resizes itself
    // -- a preset browser opening inside it, say -- so this follows it and lets
    // the window follow in turn.
    class Content : public juce::Component
    {
    public:
        explicit Content (const std::shared_ptr<plugins::HostedInstance>& hosted)
            : presetBar (std::make_unique<PresetBar> (hosted))
        {
            addAndMakeVisible (*presetBar);

            auto& instance = *hosted->getPlugin();
            editor.reset (instance.createEditorAndMakeActive());

            if (editor == nullptr)
                editor = std::make_unique<juce::GenericAudioProcessorEditor> (instance);

            addAndMakeVisible (*editor);
            setSize (juce::jmax (200, editor->getWidth()), editor->getHeight() + getBarHeight());
        }

        void resized() override
        {
            auto area = getLocalBounds();

            if (presetBar != nullptr)
                presetBar->setBounds (area.removeFromTop (PresetBar::height));

            if (editor != nullptr)
                editor->setBounds (area);
        }

        void childBoundsChanged (juce::Component* child) override
        {
            if (child == editor.get())
                setSize (editor->getWidth(), editor->getHeight() + getBarHeight());
        }

    private:
        int getBarHeight() const  { return presetBar != nullptr ? PresetBar::height : 0; }

        std::unique_ptr<PresetBar> presetBar;
        std::unique_ptr<juce::AudioProcessorEditor> editor;
    };

    std::function<void()> onClose;

    std::shared_ptr<plugins::HostedInstance> hosted;
};

// Plugin scan/management window wrapping juce::PluginListComponent, over
// Carve's own list (plugins/PluginHost.h), which saves itself as it changes.
class PluginScanWindow : public juce::DocumentWindow
{
public:
    explicit PluginScanWindow (std::function<void()> onCloseCallback)
        : juce::DocumentWindow ("Plugins",
                                juce::Colours::darkgrey,
                                juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback))
    {
        auto list = std::make_unique<juce::PluginListComponent> (
            host->formats, host->known, host->getDeadMansPedalFile(), nullptr);
        list->setSize (640, 420);

        setContentOwned (list.release(), true);
        useSystemTitleBar (*this);
        setResizable (true, false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        toFront (true);
    }

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();
    }

private:
    plugins::PluginHost::Ptr host;
    std::function<void()> onClose;
};

} // namespace carve::app

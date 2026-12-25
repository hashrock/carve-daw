#pragma once

#include "Portraits.h"
#include "visual/PortraitShelf.h"
#include "visual/ShortVideo.h"

namespace carve::app
{

// The one of the app's characters (Portraits) that the export dialog's short
// video has in it.
class ShortPortrait final : private Portraits::Listener
{
public:
    using Kept = Portraits::Kept;

    ShortPortrait()             { portraits->addListener (this); }
    ~ShortPortrait() override   { portraits->removeListener (this); }

    std::function<void()> onChange;
    std::function<void (const juce::String&)> onProblem;

    void openLast()
    {
        if (! std::exchange (openedLast, true))
            if (const auto* usual = portraits->getUsual())
                choose (juce::String (usual->id));
    }

    Portraits& getPortraits()                     { return *portraits; }
    const std::vector<Kept>& getAll() const       { return portraits->getAll(); }
    const Kept* getChosen() const                 { return portraits->find (chosenId); }
    juce::String getChosenId() const              { return chosenId; }

    void choose (const juce::String& id)
    {
        chosenId = id;
        portraits->setUsual (id);
        portraits->want (id);
        portraitsChanged();
    }

    void remove (const juce::String& id)          { portraits->remove (id); }
    void setLook (const visual::PortraitLook& l)  { portraits->setLook (chosenId, l); }
    void setPlace (float size, float position)    { portraits->setPlace (chosenId, size, position); }
    void setCredit (const juce::String& credit)   { portraits->setCredit (chosenId, credit); }
    bool isLoading() const                        { return portraits->isLoading(); }

    void look (const juce::File& file, std::function<void (std::vector<visual::PortraitSource>)> found)
    {
        portraits->look (file, std::move (found), onProblem);
    }

    void add (const juce::File& file, const visual::PortraitSource& source, std::function<void()> done)
    {
        portraits->add (file, source, [this, done = std::move (done), stillThere = std::weak_ptr<bool> (alive)] (const juce::String& id)
        {
            if (stillThere.expired())
                return;

            choose (id);

            if (done != nullptr)
                done();
        }, onProblem);
    }

    const visual::PortraitDrawing* getDrawing() const
    {
        const auto* opened = portraits->getOpened (chosenId);
        return opened != nullptr ? opened->drawing.get() : nullptr;
    }

    std::shared_ptr<const visual::PortraitPicture> getPicture() const
    {
        const auto* opened = portraits->getOpened (chosenId);
        return opened != nullptr ? opened->picture : nullptr;
    }

    std::shared_ptr<const visual::PortraitPicture> getPictureForVideo (visual::VideoSize size) const
    {
        const auto* chosen = getChosen();
        return chosen != nullptr ? visual::getSharedPortraitShelf().get (chosen->getReference().getKey(), juce::roundToInt (chosen->size * (float) size.height))
                                 : nullptr;
    }

    static juce::File getFolder()                 { return Portraits::getFolder(); }

private:
    void portraitsChanged() override
    {
        if (onChange != nullptr)
            onChange();
    }

    juce::SharedResourcePointer<Portraits> portraits;
    juce::String chosenId;
    bool openedLast = false;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
};

} // namespace carve::app

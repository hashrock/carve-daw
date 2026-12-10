// carve-lab: a playground for seeing what a mix knob does (LabComponent.h).
//
//   carve-lab <song.carve>
//
// Only in a build with carve-core (CARVE_RUST_WAVETABLE).

#include <iostream>

#include "EngineSetup.h"
#include "LabComponent.h"

namespace
{

class LabWindow : public juce::DocumentWindow
{
public:
    LabWindow (tracktion::Engine& engine, const juce::File& song, bool visible)
        : juce::DocumentWindow ("carve-lab: " + song.getFileName(), juce::Colour (0xff232327), allButtons)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (new carve::lab::LabComponent (engine, song), true);
        setResizable (true, false);
        centreWithSize (getWidth(), getHeight());
        setVisible (visible);
    }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }
};

class LabApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override     { return "carve-lab"; }
    const juce::String getApplicationVersion() override  { return "0"; }
    bool moreThanOneInstanceAllowed() override           { return true; }

    void initialise (const juce::String& commandLine) override
    {
        auto args = juce::StringArray::fromTokens (commandLine, true);
        args.removeEmptyStrings();
        for (auto& a : args)
            a = a.unquoted();
        // carve-lab <song> --snapshot <out.png> [--track N] [--knob K,P] [--view S,E]:
        // [--low A,B: compare those tracks in the low end] [--roll: show the piano roll]
        // render, pick track N, [--add TYPE: add that effect to it,] pin, set the picked track's knob K to P (0..1),
        // show seconds S to E, write the window to the PNG and quit.
        auto option = [&args] (const juce::String& name)
        {
            const auto at = args.indexOf (name);
            if (at < 0 || at + 1 >= args.size())
                return juce::String();
            const auto value = args[at + 1];
            args.removeRange (at, 2);
            return value;
        };
        const auto snapshot = option ("--snapshot");
        const auto track = option ("--track");
        const auto knob = option ("--knob");
        const auto view = option ("--view");
        const auto addType = option ("--add");
        const auto low = option ("--low");
        const auto roll = args.contains ("--roll");
        auto file = args.isEmpty() ? juce::File() : juce::File::getCurrentWorkingDirectory().getChildFile (args[0].unquoted());
        if (! file.existsAsFile())
        {
            std::cerr << "usage: carve-lab <song.carve>\n";
            setApplicationReturnValue (2);
            quit();
            return;
        }
        engine = carve::createEngine (std::make_unique<carve::HeadlessUIBehaviour>(), false, true);
        window = std::make_unique<LabWindow> (*engine, file, snapshot.isEmpty());

        if (snapshot.isNotEmpty())
            if (auto* lab = dynamic_cast<carve::lab::LabComponent*> (window->getContentComponent()))
                lab->onIdle = [this, lab, snapshot, track, knob, view, addType, low, roll]
                {
                    if (low.isNotEmpty())
                    {
                        std::vector<int> lines;
                        for (const auto& t : juce::StringArray::fromTokens (low, ",", {}))
                            lines.push_back (t.getIntValue());
                        lab->setLowEnd (lines);
                    }
                    lab->showPianoRoll (roll);
                    if (track.isNotEmpty())
                        lab->selectLine (track.getIntValue());
                    auto turn = [this, lab, snapshot, knob, view]
                    {
                        auto finish = [this, lab, snapshot, view]
                        {
                            if (view.isNotEmpty())
                                lab->setView (view.upToFirstOccurrenceOf (",", false, false).getDoubleValue(),
                                              view.fromFirstOccurrenceOf (",", false, false).getDoubleValue());
                            const auto image = lab->createComponentSnapshot (lab->getLocalBounds(), true, 2.0f);
                            juce::FileOutputStream out (juce::File::getCurrentWorkingDirectory().getChildFile (snapshot));
                            out.setPosition (0);
                            out.truncate();
                            juce::PNGImageFormat().writeImageToStream (image, out);
                            std::cout << "wrote " << snapshot << "\n";
                            juce::ignoreUnused (this);
                            quit();
                        };
                        if (knob.isEmpty())
                            return finish();
                        lab->pinBefore();
                        lab->onIdle = finish;
                        if (! lab->turnKnob (knob.upToFirstOccurrenceOf (",", false, false).getIntValue(),
                                             knob.fromFirstOccurrenceOf (",", false, false).getFloatValue()))
                        {
                            std::cerr << "no knob " << knob << "\n";
                            lab->onIdle = nullptr;
                            finish();
                        }
                    };
                    if (addType.isEmpty())
                    {
                        lab->onIdle = turn;
                    }
                    else
                    {
                        lab->onIdle = [lab, addType, turn]
                        {
                            lab->addEffect (addType);
                            lab->onIdle = turn;
                            lab->checkIdle();
                        };
                    }
                    lab->checkIdle();
                };
    }

    void shutdown() override
    {
        window.reset();
        engine.reset();
    }

private:
    std::unique_ptr<tracktion::Engine> engine;
    std::unique_ptr<LabWindow> window;
};

} // namespace

START_JUCE_APPLICATION (LabApplication)

// Checking for a newer version: at startup once the user has said yes, on
// request from the menu, and offering the release that was found. And what a
// new version says of itself the first time it runs.

#include "MainComponent.h"
#include "AppSettings.h"
#include "MessageBoxes.h"

namespace carve::app
{

//==============================================================================
void MainComponent::startupUpdateCheck()
{
    if constexpr (! updates::available)
        return;

    auto& settings = AppSettings::get();

    if (! settings.containsKey (updates::automaticKey))
    {
        askAboutUpdateChecks();
        return;
    }

    if (settings.getBoolValue (updates::automaticKey, false)
         && updates::isDue (settings.getValue (updates::lastCheckKey).getLargeIntValue(),
                            juce::Time::currentTimeMillis()))
        checkForUpdates (false);
}

void MainComponent::introduceTouchEditing()
{
    if constexpr (! isTouchUi)
        return;

    constexpr const char* introducedKey = "touchEditingIntroduced";
    auto& settings = AppSettings::get();

    if (settings.getBoolValue (introducedKey, false))
        return;

    settings.setValue (introducedKey, true);
    settings.saveIfNeeded();

    // Nobody who is new to it has anything to unlearn.
    if (recentSongNames().isEmpty())
        return;

    showMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Editing by touch has changed"),
                 juce::StringArray { TRANS ("Drag to move the view. What is selected moves when you drag it."),
                                     TRANS ("Tap to add or to select. Hold for a menu, or hold and drag to select a range."),
                                     TRANS ("To draw along a drag as before, turn on the pencil.") }.joinIntoString ("\n\n"));
}

void MainComponent::askAboutUpdateChecks()
{
    // Asked, not assumed: the app goes online only when the user has said it
    // may (website/privacy.html). Either answer is kept, so this is asked once;
    // Settings changes it afterwards.
    juce::AlertWindow::showOkCancelBox (
        juce::MessageBoxIconType::QuestionIcon,
        TRANS ("Check for updates automatically?"),
        TRANS ("Carve DAW can check once a day whether a newer version is out. It reads a small file from "
               "hashrock.github.io; nothing about you or this computer is sent. You can change this in Settings."),
        TRANS ("Check Automatically"), TRANS ("Don't Check"),
        this,
        juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer (this)] (int result)
    {
        if (safe == nullptr)
            return;

        auto& settings = AppSettings::get();
        settings.setValue (updates::automaticKey, result == 1);
        settings.saveIfNeeded();

        if (result == 1)
            safe->checkForUpdates (false);
    }));
}

void MainComponent::checkForUpdates (bool userAsked)
{
    if constexpr (! updates::available)
        return;

    // One at a time. A menu check asked for while the daily one runs gets
    // that one's answer -- told as though asked, since now it was.
    if (updateChecker != nullptr)
    {
        updateCheckUserAsked = updateCheckUserAsked || userAsked;
        return;
    }

    updateCheckUserAsked = userAsked;
    updateChecker = std::make_unique<UpdateChecker> ([safe = juce::Component::SafePointer (this)] (UpdateChecker::Outcome outcome)
    {
        if (safe != nullptr)
            safe->finishUpdateCheck (std::move (outcome), safe->updateCheckUserAsked);
    });
}

void MainComponent::finishUpdateCheck (UpdateChecker::Outcome outcome, bool userAsked)
{
    updateChecker.reset();

    auto& settings = AppSettings::get();
    const auto running = juce::JUCEApplication::getInstance() != nullptr
                           ? juce::JUCEApplication::getInstance()->getApplicationVersion()
                           : juce::String();

    // A day from the last check that got an answer: one that found no network
    // is tried again at the next launch.
    if (outcome.reached)
    {
        settings.setValue (updates::lastCheckKey, juce::String (juce::Time::currentTimeMillis()));
        settings.saveIfNeeded();
    }

    if (outcome.release
         && updates::shouldOffer (*outcome.release, running, settings.getValue (updates::skippedVersionKey), userAsked))
    {
        if (userAsked)
        {
            offerUpdate (*outcome.release);
        }
        else
        {
            // Not a window over whatever the user was doing: a line they can
            // act on or let go.
            showTransientMessage (TRANS ("Carve DAW <version> is available").replace ("<version>", outcome.release->version),
                                  TRANS ("Details..."),
                                  [safe = juce::Component::SafePointer (this), release = *outcome.release]
                                  {
                                      if (safe != nullptr)
                                          safe->offerUpdate (release);
                                  });
        }

        return;
    }

    // The check of its own says nothing unless there is something new.
    if (! userAsked)
        return;

    const auto message = ! outcome.reached  ? TRANS ("Could not reach the server. Check the internet connection.")
                       : ! outcome.release  ? TRANS ("This version cannot read the update information. See the website for the latest version.")
                                            : TRANS ("Carve DAW <version> is the latest version.").replace ("<version>", running);

    showMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Check for Updates"), message);
}

void MainComponent::offerUpdate (const updates::Release& release)
{
    const auto running = juce::JUCEApplication::getInstance() != nullptr
                           ? juce::JUCEApplication::getInstance()->getApplicationVersion()
                           : juce::String();

    // showYesNoCancelBox rather than a MessageBoxOptions alert: its three
    // buttons come back as documented values (1 / 2 / 0) whether the look and
    // feel draws the box itself or hands it to the OS, which the generic
    // showAsync does not promise.
    juce::AlertWindow::showYesNoCancelBox (
        juce::MessageBoxIconType::InfoIcon,
        TRANS ("Carve DAW <version> is available").replace ("<version>", release.version),
        TRANS ("You have <running>. The download page says what is new; replace this copy of the app with the new "
               "one, and your songs and settings stay as they are.").replace ("<running>", running),
        TRANS ("Download"), TRANS ("Skip This Version"), TRANS ("Later"),
        this,
        juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer (this), release] (int result)
    {
        if (safe == nullptr)
            return;

        if (result == 1)
        {
            release.page.launchInDefaultBrowser();
        }
        else if (result == 2)
        {
            // Not offered again by the daily check; a newer one still is, and
            // the menu still tells about this one.
            auto& settings = AppSettings::get();
            settings.setValue (updates::skippedVersionKey, release.version);
            settings.saveIfNeeded();
        }
    }));
}

} // namespace carve::app

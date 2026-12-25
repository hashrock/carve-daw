// The characters the app keeps (app::Portraits), and the page of one.

#include <set>

#include "PortraitDevice.h"
#include "app/Localisation.h"
#include "app/PortraitSettings.h"

using namespace carve;
using namespace carve::test;

TEST_CASE ("A character is kept as it was left, in a copy of its own", "[portrait-library][portrait]")
{
    Device device;
    TempFolder lent;
    const auto file = lent.dir.getChildFile ("somebody.zip");
    REQUIRE (portraitSeed ("layers.zip").copyFileTo (file));
    CHECK (device.portraits().getAll().empty());
    CHECK (device.portraits().getUsual() == nullptr);

    const auto kept = device.add (file);
    CHECK (kept.look.hasMouth());
    CHECK (kept.credit == kept.name);
    CHECK (kept.fileName == "somebody.zip");
    REQUIRE (device.portraits().getOpened (kept.id) != nullptr);

    // Put right by hand: a sung like i, and no blinking.
    auto wanted = kept.look;
    wanted.mouths[0] = wanted.mouths[1];
    wanted.eyesClosed = -1;
    const auto before = device.portraits().getOpened (kept.id)->picture;
    device.portraits().setLook (kept.id, wanted);
    device.wait();
    CHECK (device.portraits().getOpened (kept.id)->picture != before);
    device.portraits().setPlace (kept.id, 1.2f, 0.25f, 0.4f);
    device.portraits().setCredit (kept.id, "Somebody");
    device.portraits().setUsual (kept.id);

    // The same file again is the same character, not another, and as it was left.
    CHECK (device.add (file).id == kept.id);
    CHECK (device.portraits().getAll().size() == 1);
    CHECK (device.portraits().find (kept.id)->look == wanted);

    // The next time, with the file it came in gone.
    file.deleteFile();
    device.startAgain();
    device.portraits().want (kept.id);
    device.wait();
    const auto* now = device.portraits().find (kept.id);
    REQUIRE (now != nullptr);
    CHECK (device.portraits().getUsual() == now);
    CHECK (now->look == wanted);
    CHECK (now->size == 1.2f);
    CHECK (now->position == 0.25f);
    CHECK (now->down == 0.4f);
    CHECK (now->credit == "Somebody");
    CHECK (now->getReference() == kept.getReference());
    CHECK (device.portraits().getOpened (kept.id) != nullptr);
    CHECK (device.portraits().getProblem (kept.id).isEmpty());

    const auto id = kept.id;
    device.portraits().remove (id);
    device.wait();
    CHECK (device.portraits().getAll().empty());
    CHECK (device.portraits().getUsual() == nullptr);
    CHECK (app::Portraits::getFolder().getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0);
}

TEST_CASE ("A file with no character in it is said to have none, and nothing is kept", "[portrait-library][portrait]")
{
    Device device;
    juce::StringArray problems;
    const auto note = [&problems] (const juce::String& words) { problems.add (words); };

    const juce::TemporaryFile other (".zip");
    other.getFile().replaceWithText ("not a zip");
    device.portraits().look (other.getFile(), [] (const auto&) { FAIL ("nothing was in it"); }, note);
    device.wait();
    CHECK (problems.size() == 1);

    // Found by its name, and then not to be read.
    const juce::TemporaryFile broken (".psd");
    broken.getFile().replaceWithText ("not a drawing");
    device.portraits().add (broken.getFile(), {}, [] (const auto&) { FAIL ("it cannot be read"); }, note);
    device.wait();
    CHECK (problems.size() == 2);
    CHECK (device.portraits().getAll().empty());
    CHECK (app::Portraits::getFolder().getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0);
}

TEST_CASE ("A character's page fits a phone", "[portrait-library][portrait]")
{
    Device device;
    app::PortraitSettings page (device.add (portraitSeed ("layers.zip")).id);

    for (const auto size : { juce::Point<int> (400, 600), juce::Point<int> (390, 640), juce::Point<int> (320, 480), juce::Point<int> (820, 1000) })
    {
        INFO (size.x << " wide");
        page.setSize (size.x, size.y);
        checkNothingOverlaps (page);
    }
}

TEST_CASE ("Any layer can be chosen for a face, and the readme read", "[portrait-library][portrait]")
{
    Device device;

    for (const auto* name : { "layers.zip", "pictures.zip" })
    {
        INFO (name);
        const auto kept = device.add (portraitSeed (name));
        const auto* opened = device.portraits().getOpened (kept.id);
        REQUIRE (opened != nullptr);
        app::PortraitSettings page (kept.id);
        page.setSize (390, 640);

        const auto& parts = opened->drawing->getParts();
        const auto& look = kept.look;
        const bool inLayers = kept.source.kind == visual::PortraitSource::Kind::layers;

        for (int face = 0; face < 8; ++face)
        {
            const auto menu = page.buildLayerMenu (face);
            const auto current = face < 6 ? look.mouths[(size_t) face] : face == 6 ? look.eyesOpen : look.eyesClosed;
            std::set<int> offered;

            for (juce::PopupMenu::MenuItemIterator items (menu, true); items.next();)
            {
                const auto& item = items.getItem();

                if (item.itemID <= 0 || item.subMenu != nullptr)
                    continue;

                const auto part = item.itemID - app::PortraitSettings::firstLayerId;
                CHECK (part < (int) parts.size());
                CHECK (item.isTicked == (part == current));
                offered.insert (part);
            }

            CHECK (offered.count (-1) == 1);

            if (inLayers)
                CHECK (offered.size() == parts.size() + 1);
            else
                CHECK (offered.size() > 1);
        }

        for (auto* child : page.getChildren())
            if (auto* button = dynamic_cast<juce::TextButton*> (child); button != nullptr && button->getButtonText() == TRANS ("Readme and Terms..."))
            {
                REQUIRE (button->isEnabled());

                if (opened->notes.size() == 1)
                {
                    const auto before = page.getNumChildComponents();
                    button->onClick();
                    REQUIRE (page.getNumChildComponents() == before + 1);
                    checkNothingOverlaps (*page.getChildren().getLast());
                }

                break;
            }
    }
}

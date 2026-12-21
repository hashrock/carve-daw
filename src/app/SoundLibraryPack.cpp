#include "SoundLibraryPack.h"

namespace carve::app
{

namespace
{
    juce::String kindName (LibraryKind kind)
    {
        return kind == LibraryKind::soundFont ? "soundfont" : kind == LibraryKind::sfz ? "sfz" : "voicebank";
    }

    // A kind this build does not know is not guessed at: installed as a
    // voicebank, an .sfz would be a folder that is not one.
    std::optional<LibraryKind> kindNamed (const juce::String& name)
    {
        for (const auto kind : { LibraryKind::voicebank, LibraryKind::soundFont, LibraryKind::sfz })
            if (name == kindName (kind))
                return kind;
        return std::nullopt;
    }

    // What comes after "scheme://", up to the path: "localhost:8000",
    // "user@host", "[::1]:8000".
    juce::String authorityOf (const juce::String& url, int schemeLength)
    {
        const auto rest = url.substring (schemeLength);
        const auto end = rest.indexOfAnyOf ("/?#");
        return end < 0 ? rest : rest.substring (0, end);
    }

    juce::String hostOf (const juce::String& authority)
    {
        if (authority.startsWithChar ('['))
            return authority.upToFirstOccurrenceOf ("]", true, false);

        return authority.upToFirstOccurrenceOf (":", false, false);
    }
} // namespace

namespace library
{
    bool isSafeId (const juce::String& id)
    {
        return id.isNotEmpty() && id.length() <= 64
               && id.containsOnly ("abcdefghijklmnopqrstuvwxyz0123456789-");
    }

    bool isSafeRelativePath (const juce::String& path)
    {
        return path.isNotEmpty() && ! path.startsWithChar ('/') && ! path.contains ("..")
               && ! path.containsChar ('\\') && ! path.containsChar (':');
    }

    bool isAllowedUrl (const juce::String& url)
    {
        if (url.containsAnyOf (" \t\r\n"))
            return false;

        const bool https = url.startsWithIgnoreCase ("https://");

        if (! https && ! url.startsWithIgnoreCase ("http://"))
            return false;

        const auto authority = authorityOf (url, https ? 8 : 7);

        // A user name ("https://localhost@example.com/") would make the host
        // something other than what a reader of the url takes it to be.
        if (authority.containsChar ('@'))
            return false;

        const auto host = hostOf (authority).toLowerCase();

        if (host.isEmpty())
            return false;

        return https || host == "localhost" || host == "127.0.0.1" || host == "[::1]";
    }

    bool isSha256 (const juce::String& text)
    {
        return text.length() == 64 && text.containsOnly ("0123456789abcdefABCDEF");
    }

    juce::String categoryName (LibraryCategory category)
    {
        switch (category)
        {
            case LibraryCategory::voice:   return "voice";
            case LibraryCategory::keys:    return "keys";
            case LibraryCategory::guitar:  return "guitar";
            case LibraryCategory::bass:    return "bass";
            case LibraryCategory::drums:   return "drums";
            case LibraryCategory::multi:   return "multi";
            case LibraryCategory::other:   return "other";
        }
        return "other";
    }

    LibraryCategory categoryOf (LibraryKind kind, const juce::String& named)
    {
        for (const auto category : allCategories)
            if (named == categoryName (category))
                return category;

        // Unnamed, or named by a newer list: grouped by what the pack is.
        return kind == LibraryKind::voicebank ? LibraryCategory::voice
             : kind == LibraryKind::soundFont ? LibraryCategory::multi
                                              : LibraryCategory::other;
    }
}

//==============================================================================
juce::String LibraryPack::displayName() const
{
    if (nameEn.isEmpty() || nameEn == name)
        return name;

    return name + " (" + nameEn + ")";
}

std::optional<LibraryPack> LibraryPack::fromVar (const juce::var& v)
{
    if (! v.isObject())
        return std::nullopt;

    const auto urlText = v["url"].toString();
    const auto readmeText = v["readmeUrl"].toString();

    LibraryPack p;
    p.id = v["id"].toString();
    const auto kind = kindNamed (v["kind"].toString());
    if (! kind.has_value())
        return std::nullopt;
    p.kind = *kind;
    p.category = library::categoryOf (p.kind, v["category"].toString());
    p.name = v["name"].toString();
    p.nameEn = v["nameEn"].toString();
    p.version = v["version"].toString();
    p.author = v["author"].toString();
    p.homepage = v["homepage"].toString();
    p.description = v["description"].toString();
    p.licenseSummary = v["licenseSummary"].toString();
    p.credit = v["credit"].toString();
    p.entry = v["entry"].toString();
    p.url = juce::URL (urlText);
    p.readmeUrl = juce::URL (readmeText);
    p.size = (juce::int64) v["size"];
    p.installedSize = (juce::int64) v["installedSize"];
    p.sha256 = v["sha256"].toString().toLowerCase();

    if (! library::isSafeId (p.id) || ! library::isSafeRelativePath (p.entry) || p.version.isEmpty())
        return std::nullopt;

    // The download is checked against this before anything is unpacked, so
    // a pack without one is never fetched at all.
    if (! library::isSha256 (p.sha256) || p.size <= 0)
        return std::nullopt;

    // No README is allowed (the window says there is none); an address
    // that is not allowed is not.
    if (! library::isAllowedUrl (urlText) || (readmeText.isNotEmpty() && ! library::isAllowedUrl (readmeText)))
        return std::nullopt;

    if (p.name.isEmpty())
        p.name = p.nameEn.isNotEmpty() ? p.nameEn : p.id;

    return p;
}

juce::var LibraryPack::toVar() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("id", id);
    o->setProperty ("kind", kindName (kind));
    o->setProperty ("category", library::categoryName (category));
    o->setProperty ("name", name);
    o->setProperty ("nameEn", nameEn);
    o->setProperty ("version", version);
    o->setProperty ("author", author);
    o->setProperty ("homepage", homepage);
    o->setProperty ("description", description);
    o->setProperty ("licenseSummary", licenseSummary);
    o->setProperty ("credit", credit);
    o->setProperty ("entry", entry);
    o->setProperty ("url", url.toString (false));
    o->setProperty ("readmeUrl", readmeUrl.toString (false));
    o->setProperty ("size", size);
    o->setProperty ("installedSize", installedSize);
    o->setProperty ("sha256", sha256);
    return juce::var (o);
}

} // namespace carve::app

#!/usr/bin/env python3
"""Write the update feed Carve DAW reads (src/app/UpdateFeed.h) from a release.

    gh api repos/hashrock/carve-daw/releases/latest | python3 scripts/update-feed.py > website/update.json

The release is GitHub's JSON for one, as `gh api .../releases/latest` gives it:
the latest *published* release, never a draft, so the feed never names a
version whose downloads are still being built. The Pages workflow runs this
on every deploy and on every release published (.github/workflows/pages.yml).

The app reads "schema", "version" and "page". "downloads" lists each
platform's file for a build that updates itself (Sparkle / WinSparkle) or an
appcast made from this; the check that only tells does not need it.

A change an older build would misread needs a new "schema": those builds then
say nothing rather than something wrong.
"""

import json
import re
import sys

SCHEMA = 1

# The release assets, as the release workflows name them.
DOWNLOADS = {
    "mac": re.compile(r"^CarveDAW-.*\.dmg$"),
    "windows": re.compile(r"^carve-daw-.*-windows-.*\.zip$"),
    "linux": re.compile(r"^carve-daw-.*-linux-.*\.tar\.gz$"),
}


def feed_for(release):
    if release.get("draft") or release.get("prerelease"):
        raise ValueError("not a published release: " + release.get("tag_name", "?"))

    tag = release["tag_name"]
    version = tag[1:] if tag.startswith("v") else tag

    # Numbers, and an optional semver pre-release ("1.0.0-alpha.1"). Builds
    # up to 0.34.0 split it at every dot and read each part's leading digits
    # ({1, 0, 0, 1}), so a pre-release whose numbers are higher than theirs
    # is still newer to them (src/app/UpdateFeed.h, compareVersions).
    if not re.match(r"^\d+(\.\d+)*(-[0-9A-Za-z-]+(\.[0-9A-Za-z-]+)*)?$", version):
        raise ValueError("not a version: " + tag)

    downloads = {}

    for asset in release.get("assets", []):
        for platform, pattern in DOWNLOADS.items():
            if pattern.match(asset["name"]):
                downloads[platform] = asset["browser_download_url"]

    return {
        "schema": SCHEMA,
        "version": version,
        "published": release.get("published_at"),
        "page": release["html_url"],
        "downloads": downloads,
    }


def main():
    source = open(sys.argv[1], encoding="utf-8") if len(sys.argv) > 1 else sys.stdin

    try:
        feed = feed_for(json.load(source))
    except (KeyError, ValueError) as error:
        sys.exit("update-feed: " + str(error))

    json.dump(feed, sys.stdout, indent=2)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()

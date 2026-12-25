#!/usr/bin/env python3
"""Bake the product site's Japanese page and sitemap from one copy source.

English and Japanese wording both live in website/i18n.json. website/index.html
is the layout: its data-i18n text is the English page (what a crawler reads
with JavaScript off). This script checks that text still matches i18n.json,
then writes:

  website/index.html     English, with canonical / hreflang / JSON-LD
  website/ja/index.html  the same layout, Japanese already in the HTML
  website/sitemap.xml    both URLs

The language control is a link between / and /ja/, not a script that swaps
the text after load. Edit copy in i18n.json (and the layout in index.html),
then run:

    python3 scripts/build-website.py
    python3 scripts/build-website.py --check

--check exits 1 when a generated file is stale. The Pages workflow runs it
before upload, so a deploy cannot publish a Japanese page that drifted.

The Search Console token is website/site.config.json "googleSiteVerification"
(the content value only). The script copies it into both pages.
"""

import difflib
import html
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WEB = ROOT / "website"
INDEX = WEB / "index.html"
JA_INDEX = WEB / "ja" / "index.html"
SITEMAP = WEB / "sitemap.xml"
I18N_PATH = WEB / "i18n.json"
CONFIG_PATH = WEB / "site.config.json"

SITE = "https://hashrock.github.io/carve-daw/"
JA_URL = SITE + "ja/"
GITHUB = "https://github.com/hashrock/carve-daw"
RELEASES = GITHUB + "/releases/latest"
APP_STORE = "https://apps.apple.com/app/carve-daw/id6833316222"

# In i18n.json but not the text of a data-i18n element.
META_KEYS = {
    "title",
    "description",
    "toggleLabel",
    "downloadHref",
    "manualHref",
    "supportHref",
    "privacyHref",
}

HREF_BY_CLASS = {
    "manual-link": "manualHref",
    "support-link": "supportHref",
    "dl-btn": "downloadHref",
}
HREF_BY_ID = {"link-support": "supportHref", "link-privacy": "privacyHref"}

SEO_RE = re.compile(r"<!-- seo:start -->.*?<!-- seo:end -->", re.DOTALL)
# open includes the key group, so replacements must use the names, not
# group numbers: a numbered close-tag group would be the text instead.
I18N_EL = re.compile(
    r'(?P<open><(?P<tag>[a-zA-Z][\w-]*)\b[^>]*\bdata-i18n="(?P<key>[^"]+)"[^>]*>)'
    r"(?P<text>[^<]*)"
    r"(?P<close></(?P=tag)>)"
)
LEGACY_I18N = re.compile(
    r"<script>\s*\(\(\) => \{\s*const copy = \{.*?\}\)\(\);\s*</script>\s*",
    re.DOTALL,
)

REDIRECT_SCRIPT = """<script>
/* carve-lang-url: this page or ja/. ?lang= opens the other one. */
(() => {
  const pageLang = document.documentElement.lang === "ja" ? "ja" : "en";
  const queryLang = new URLSearchParams(location.search).get("lang");
  if ((queryLang !== "ja" && queryLang !== "en") || queryLang === pageLang) return;
  location.replace(pageLang === "ja" ? "../" : "ja/");
})();
</script>
"""


def fail(message):
    print("build-website: " + message, file=sys.stderr)
    sys.exit(1)


def load_json(path):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        fail(f"{path.relative_to(ROOT)}: {error}")


def load_copy():
    data = load_json(I18N_PATH)
    if set(data) != {"en", "ja"}:
        fail("website/i18n.json must contain exactly the keys en and ja")
    en, ja = data["en"], data["ja"]
    if set(en) != set(ja):
        missing = sorted(set(en) ^ set(ja))
        fail("en and ja have different keys: " + ", ".join(missing))
    if not META_KEYS <= set(en):
        fail("i18n.json is missing " + ", ".join(sorted(META_KEYS - set(en))))
    return en, ja


def load_verification():
    if not CONFIG_PATH.is_file():
        fail("website/site.config.json is missing")
    data = load_json(CONFIG_PATH)
    token = data.get("googleSiteVerification", "")
    if not isinstance(token, str):
        fail("googleSiteVerification must be a string")
    if token and not re.fullmatch(r"[A-Za-z0-9_-]+", token):
        fail(
            "googleSiteVerification must be the content token only, "
            "not the whole <meta> tag"
        )
    return token


def page_href(lang, href):
    if lang == "en" or href.startswith(("#", "http://", "https://", "mailto:")):
        return href
    return "../" + href


def json_ld(strings):
    data = {
        "@context": "https://schema.org",
        "@type": "SoftwareApplication",
        "@id": SITE + "#app",
        "name": "Carve DAW",
        "applicationCategory": "MultimediaApplication",
        "operatingSystem": "macOS, Windows, Linux, iPadOS",
        "offers": {"@type": "Offer", "price": "0", "priceCurrency": "USD"},
        "isAccessibleForFree": True,
        "url": SITE,
        "downloadUrl": RELEASES,
        "installUrl": APP_STORE,
        "sameAs": [GITHUB, APP_STORE],
        "description": strings["description"],
        "inLanguage": ["en", "ja"],
    }
    text = json.dumps(data, ensure_ascii=False, indent=2)
    return text.replace("<", "\\u003c")


def seo_block(lang, strings, verification):
    page = JA_URL if lang == "ja" else SITE
    locale, alternate = ("ja_JP", "en_US") if lang == "ja" else ("en_US", "ja_JP")
    lines = [
        "<!-- seo:start -->",
        f'<link rel="canonical" href="{page}">',
        f'<link rel="alternate" hreflang="en" href="{SITE}">',
        f'<link rel="alternate" hreflang="ja" href="{JA_URL}">',
        f'<link rel="alternate" hreflang="x-default" href="{SITE}">',
        f'<meta property="og:url" content="{page}">',
        f'<meta property="og:locale" content="{locale}">',
        f'<meta property="og:locale:alternate" content="{alternate}">',
        "<!-- Google Search Console: paste the content token into "
        'website/site.config.json ("googleSiteVerification") and rerun '
        "python3 scripts/build-website.py. -->",
    ]
    if verification:
        lines.append(
            '<meta name="google-site-verification" content="'
            + html.escape(verification, quote=True)
            + '">'
        )
    lines.append(
        '<script type="application/ld+json">\n' + json_ld(strings) + "\n</script>"
    )
    lines.append("<!-- seo:end -->")
    return "\n".join(lines)


def set_meta(document, attr, name, content):
    pattern = re.compile(
        rf'(<meta {re.escape(attr)}="{re.escape(name)}" content=")[^"]*(")'
    )

    def repl(match):
        return match.group(1) + html.escape(content, quote=True) + match.group(2)

    document, count = pattern.subn(repl, document, count=1)
    if count != 1:
        fail(f"missing <meta {attr}=\"{name}\">")
    return document


def apply_strings(document, strings):
    seen = set()

    def repl(match):
        key = match.group("key")
        seen.add(key)
        if key not in strings:
            fail(f"data-i18n=\"{key}\" is not in website/i18n.json")
        current = html.unescape(match.group("text"))
        if current == strings[key]:
            return match.group(0)
        return (
            match.group("open")
            + html.escape(strings[key], quote=False)
            + match.group("close")
        )

    document, count = I18N_EL.subn(repl, document)
    attrs = re.findall(r'\bdata-i18n="([^"]+)"', document)
    if count != len(attrs):
        fail(
            "a data-i18n element has nested markup; "
            "the baker only replaces plain text"
        )
    expected = set(strings) - META_KEYS
    if seen != expected:
        fail(
            "data-i18n keys do not match i18n.json: "
            + ", ".join(sorted(seen ^ expected))
        )
    return document


def rewrite_open_tags(document, predicate, href):
    def repl(match):
        tag = match.group(0)
        if not predicate(tag):
            return tag
        tag, count = re.subn(r'\bhref="[^"]*"', f'href="{href}"', tag, count=1)
        if count != 1:
            fail("a localized link has no href")
        return tag

    return re.sub(r"<a\b[^>]*>", repl, document)


def set_toggle(document, lang, strings):
    if lang == "ja":
        href, hreflang, lang_attr = "../", "en", "en"
    else:
        href, hreflang, lang_attr = "ja/", "ja", "ja"
    label = html.escape(strings["toggleLabel"], quote=True)
    opening = (
        f'<a class="lang-toggle" id="lang-toggle" href="{href}" '
        f'hreflang="{hreflang}" lang="{lang_attr}" data-i18n="toggle" '
        f'data-i18n-aria="toggleLabel" aria-label="{label}">'
    )
    document, count = re.subn(
        r'<a\b[^>]*\bid="lang-toggle"[^>]*>', opening, document, count=1
    )
    if count != 1:
        fail('the language switch must be <a id="lang-toggle">')
    return document


def set_hrefs(document, lang, strings):
    for class_name, key in HREF_BY_CLASS.items():
        href = page_href(lang, strings[key])
        document = rewrite_open_tags(
            document,
            lambda tag, name=class_name: re.search(
                rf'\bclass="[^"]*\b{name}\b', tag
            )
            is not None,
            href,
        )
    for id_name, key in HREF_BY_ID.items():
        href = page_href(lang, strings[key])
        document = rewrite_open_tags(
            document, lambda tag, name=id_name: f'id="{name}"' in tag, href
        )
    return document


def ensure_lang_script(document):
    # The old switcher rewrote the text from JavaScript, so a crawler that
    # did not run it saw English only. The URL is the language now.
    document = LEGACY_I18N.sub("", document)
    if "/* carve-lang-url:" in document:
        return document
    needle = '<script src="mock.js"'
    if needle not in document:
        fail("mock.js script tag is missing")
    return document.replace(needle, REDIRECT_SCRIPT + needle, 1)


def prefix_assets(document):
    document = document.replace('href="img/', 'href="../img/')
    document = document.replace('src="img/', 'src="../img/')
    document = document.replace('url("img/', 'url("../img/')
    document = document.replace('url("font/', 'url("../font/')
    document = document.replace('src="mock.js"', 'src="../mock.js"')
    return document


def render(template, lang, strings, verification):
    document = ensure_lang_script(template)
    document = apply_strings(document, strings)
    document = set_toggle(document, lang, strings)
    document = set_hrefs(document, lang, strings)
    document, count = re.subn(
        r"<html lang=\"[^\"]*\">", f'<html lang="{lang}">', document, count=1
    )
    if count != 1:
        fail("missing <html lang>")
    document, count = re.subn(
        r"<title>.*?</title>",
        "<title>" + html.escape(strings["title"], quote=False) + "</title>",
        document,
        count=1,
        flags=re.DOTALL,
    )
    if count != 1:
        fail("missing <title>")
    document = set_meta(document, "name", "description", strings["description"])
    document = set_meta(document, "property", "og:title", strings["title"])
    document = set_meta(document, "property", "og:description", strings["description"])
    block = seo_block(lang, strings, verification)
    if not SEO_RE.search(document):
        fail("index.html is missing <!-- seo:start --> ... <!-- seo:end -->")
    document = SEO_RE.sub(lambda _match: block, document, count=1)
    if lang == "ja":
        document = prefix_assets(document)
        document = document.replace(
            "<!doctype html>\n",
            "<!doctype html>\n"
            "<!-- Generated by scripts/build-website.py from "
            "website/index.html and website/i18n.json. Edit those, then rerun it. -->\n",
            1,
        )
    return document


def sitemap():
    alternate = (
        '    <xhtml:link rel="alternate" hreflang="en" href="{en}"/>\n'
        '    <xhtml:link rel="alternate" hreflang="ja" href="{ja}"/>\n'
        '    <xhtml:link rel="alternate" hreflang="x-default" href="{en}"/>'
    ).format(en=SITE, ja=JA_URL)
    body = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9"\n'
        '        xmlns:xhtml="http://www.w3.org/1999/xhtml">\n'
        "  <url>\n"
        f"    <loc>{SITE}</loc>\n"
        f"{alternate}\n"
        "  </url>\n"
        "  <url>\n"
        f"    <loc>{JA_URL}</loc>\n"
        f"{alternate}\n"
        "  </url>\n"
        "</urlset>\n"
    )
    ET.fromstring(body)
    return body


def visible_text(document):
    without = re.sub(r"<script\b[^>]*>.*?</script>", "", document, flags=re.DOTALL)
    without = re.sub(r"<style\b[^>]*>.*?</style>", "", without, flags=re.DOTALL)
    return without


def local_urls(document):
    found = re.findall(r'\b(?:href|src)="([^"]+)"', document)
    found += re.findall(r'url\("([^"]+)"\)', document)
    return found


def check_local_url(url, page_path):
    if url.startswith(("http://", "https://", "mailto:", "#", "data:")):
        return None
    path = url.split("#", 1)[0].split("?", 1)[0]
    if path == "":
        return None
    target = page_path.parent / path
    if path.endswith("/"):
        target = target / "index.html"
    target = target.resolve()
    if not target.is_file():
        return f"{page_path.relative_to(ROOT)}: {url} -> {target} is missing"
    return None


def assert_page(document, lang, strings, verification, page_path):
    head = document.split("</head>", 1)[0]
    if f'<html lang="{lang}">' not in document:
        fail(f"{lang}: html lang is wrong")
    if f"<title>{html.escape(strings['title'], quote=False)}</title>" not in document:
        fail(f"{lang}: title was not baked in")
    canonical = JA_URL if lang == "ja" else SITE
    for needed in (
        f'<link rel="canonical" href="{canonical}">',
        f'<link rel="alternate" hreflang="en" href="{SITE}">',
        f'<link rel="alternate" hreflang="ja" href="{JA_URL}">',
        f'<link rel="alternate" hreflang="x-default" href="{SITE}">',
        f'<meta property="og:url" content="{canonical}">',
        '"@type": "SoftwareApplication"',
        '"name": "Carve DAW"',
        '"price": "0"',
        '"operatingSystem": "macOS, Windows, Linux, iPadOS"',
        APP_STORE,
        GITHUB,
    ):
        if needed not in head:
            fail(f"{lang}: head is missing {needed}")
    if verification:
        tag = (
            '<meta name="google-site-verification" content="'
            + verification
            + '">'
        )
        if tag not in head:
            fail(f"{lang}: Search Console verification tag is missing")
    if "const copy" in document:
        fail(f"{lang}: the old JavaScript dictionary is still in the page")
    if "/* carve-lang-url:" not in document:
        fail(f"{lang}: language-link script is missing")

    matches = list(I18N_EL.finditer(document))
    attrs = re.findall(r'\bdata-i18n="([^"]+)"', document)
    if len(matches) != len(attrs):
        fail(f"{lang}: a data-i18n element lost its closing tag")
    for match in matches:
        key = match.group("key")
        current = html.unescape(match.group("text"))
        if current != strings[key]:
            fail(f"{lang}: data-i18n={key} is {current!r}, not {strings[key]!r}")

    shown = visible_text(document)
    if lang == "ja":
        body = shown.split("<body", 1)[-1]
        for word in ("UTAU", "iPad", "DAW", "無料"):
            if word not in body:
                fail(f"ja page body does not contain {word} without JavaScript")
        for leftover in ("A friendly DAW", "Free, no ads, no AI."):
            if leftover in body:
                fail(f"ja page still contains English copy: {leftover}")
    else:
        if "これから始める人のための" in shown:
            fail("English page contains the Japanese hero line")

    for url in local_urls(document):
        problem = check_local_url(url, page_path)
        if problem:
            fail(problem)


def assert_sitemap(text):
    root = ET.fromstring(text)
    ns = {"sm": "http://www.sitemaps.org/schemas/sitemap/0.9"}
    locs = [node.text for node in root.findall("sm:url/sm:loc", ns)]
    if locs != [SITE, JA_URL]:
        fail(f"sitemap locs are {locs}")


def show_diff(path, current, built):
    diff = difflib.unified_diff(
        current.splitlines(keepends=True),
        built.splitlines(keepends=True),
        fromfile=str(path.relative_to(ROOT)) + " (on disk)",
        tofile=str(path.relative_to(ROOT)) + " (built)",
    )
    lines = []
    for index, line in enumerate(diff):
        if index >= 80:
            lines.append("... diff truncated\n")
            break
        lines.append(line)
    sys.stderr.write("".join(lines))


def main():
    check = "--check" in sys.argv[1:]
    if any(arg not in ("--check",) for arg in sys.argv[1:]):
        fail("usage: python3 scripts/build-website.py [--check]")
    en, ja = load_copy()
    verification = load_verification()
    template = INDEX.read_text(encoding="utf-8")
    pages = {
        INDEX: render(template, "en", en, verification),
        JA_INDEX: render(template, "ja", ja, verification),
        SITEMAP: sitemap(),
    }
    if check:
        stale = False
        for path, built in pages.items():
            current = path.read_text(encoding="utf-8") if path.is_file() else ""
            if current != built:
                stale = True
                print(f"stale: {path.relative_to(ROOT)}", file=sys.stderr)
                show_diff(path, current, built)
        if stale:
            fail("run python3 scripts/build-website.py and commit the result")
    else:
        for path, built in pages.items():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(built, encoding="utf-8")
            print(f"wrote {path.relative_to(ROOT)}")

    assert_page(pages[INDEX], "en", en, verification, INDEX)
    assert_page(pages[JA_INDEX], "ja", ja, verification, JA_INDEX)
    assert_sitemap(pages[SITEMAP])
    # ja/index.html has to be on disk before the English page's href="ja/"
    # is checked. --check compared it; a write created it. Either way it
    # is there now, so re-check the links against the files just produced.
    for path, built in pages.items():
        if path.suffix != ".html":
            continue
        for url in local_urls(built):
            problem = check_local_url(url, path)
            if problem:
                fail(problem)


if __name__ == "__main__":
    main()

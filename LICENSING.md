# Licensing

Carve DAW has two distributions. They are built from this same tree, and they
are not the same licence.

The **source**, and the **GitHub Releases** disk images produced by
`scripts/release.sh`, stay under the **GNU Affero General Public License,
version 3 or later**. That text is [LICENSE](LICENSE). Nothing in this
document changes it, and this document is not a relicensing.

The **Mac App Store** binary is a separate build. It is compiled with
`-DCARVE_APP_STORE=ON` and is offered under the commercial licences below,
plus Apple's App Store terms. It is not offered under the AGPL. Its About
window says so, and it does not tell the recipient they may redistribute that
binary under the AGPL. It hosts no third-party plugins.

| | GitHub source and Developer ID disk image | Mac App Store build |
| --- | --- | --- |
| Carve DAW | AGPL-3.0-or-later | Not AGPL. App Store terms, built with the commercial licences below |
| JUCE 8.0.17-security | AGPL-3.0 | JUCE 8 Starter (free, individual) |
| ASIO SDK 2.3.4 (Windows build only) | GPL-3.0 (combined with the AGPL under section 13 of each) | Not included: the App Store build is the Mac and the iPad |
| Third-party plugins | VST3 and Audio Unit hosting | None |
| Configure | default | `-DCARVE_APP_STORE=ON` |

The build fetches JUCE's 8.0.17-security release directly (`CARVE_JUCE_TAG`
in CMakeLists.txt). The Starter seat is the JUCE 8 licence
described at <https://juce.com/legal/juce-8-licence/>. This tree does not
contain JUCE 9. If JUCE moves to another major version, read that version's
licence again before shipping another App Store build.

## What has to be visible

Until December 2026 the app played through tracktion_engine 3.2.0, and the
App Store build used the Tracktion Engine Personal licence, whose branding
(**Powered by Tracktion Engine**) the About window and the website showed.
carve-core (Carve's own engine, in `carve-core/`) replaced it (M3); no
Tracktion code is in either binary any more, so neither the licence nor the
branding applies to a build from this tree.

### JUCE Starter

JUCE 8 removed the splash screen. In the 8.0.17 sources (as in 8.0.6),
`JUCE_DISPLAY_SPLASH_SCREEN` and `JUCE_USE_DARK_SPLASH_SCREEN` are ignored,
and defining either one only produces a compiler warning
(`juce_gui_basics.cpp`). `JUCE_REPORT_APP_USAGE` is not a macro in this JUCE.
The build does not define them. There is no splash to turn off, and turning
the old flags on would not satisfy anything.

JUCE 8 Starter does not require a splash or a logo. The About window still
names JUCE, Raw Material Software Limited, <https://juce.com> and
<https://juce.com/legal/juce-8-licence/>, and
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) carries the third-party
notices. That file is copied into `Carve DAW.app/Contents/Resources/` and is
what **Third-Party Notices** displays.

## Revenue limits, and what to do when one is crossed

Crossing the cap means that binary cannot keep shipping on that tier. Moving the App Store binary onto the AGPL (or
onto the GPL) does not make it an App Store binary: the store's terms are the
reason this split exists. The step that keeps the app on the store is to buy
the next commercial tier, or to stop distributing that build.

### JUCE 8 Starter — 20,000 USD a year

From <https://juce.com/legal/juce-8-licence/> (page read 2026-11-10):

- Starter is free and perpetual, for one user, up to **20,000 USD** annual
  revenue or funding, measured over the previous 12 months.
- For an individual (or an entity with no legal identity separate from that
  individual) the cap is revenue or funding **from use of the JUCE
  framework**, including donations, sponsorship, advertising and other
  indirect revenue from that use. It is not, on the wording of that clause,
  the person's unrelated income.
- For a company, the cap is all revenue or funding of the company and its
  affiliates, from any source.
- If the cap is crossed: buy a licence type that covers the new figure, or
  immediately stop developing and distributing products (clause 1.14). The
  next type is Indie (up to 300,000 USD; 40 USD a month with a one-month
  minimum, or 800 USD perpetual). Pro has no revenue cap.
- Every person who contributes copyrightable work that depends on JUCE needs
  a seat, and the product owner is the one who provides it. Starter is one
  individual seat. See the open question at the bottom.

## Decided by the owner

**One developer, one seat.** The owner's position (2026-11-10): Carve DAW has
one developer, hashrock. `git shortlog -sn` also lists Claude
(`noreply@anthropic.com`) and Cursor Agent (`cursoragent@cursor.com`); those
commits were made by coding assistants at the owner's direction, on the
owner's machine and accounts, and are not a second contributor. No one else
has contributed source. On that basis the single JUCE Starter seat covers the product, and no contributor
licence agreement is in place because there are no outside contributors. If
a pull request from someone else is ever merged, both of those change: that
person needs a seat, and the App Store build needs their
permission to ship their code outside the AGPL.

## Open questions, and ones that have been closed

**SoundTouch** is not an open question any more: it is not in either
binary. The Pitch Shifter effect is built on Signalsmith Stretch (MIT).

**JUCE patches.** The build applies three small fixes to JUCE
(`patches/juce-*.patch`), each for malformed input that fuzzing found to hang
or overflow its XML and number parsers. They are modifications of the
framework under its licence; whether Starter permits modifying the framework
has not been checked with a lawyer. The loop points a game-loop export needs
(`LOOPSTART` / `LOOPLENGTH`) are written by `src/sync/VorbisComments`, Carve's
own code, not by a JUCE patch.

**Plugins on the store** are off altogether in the App Store configuration:
for both formats because of the sandbox (the VST3 SDK's own licence, MIT
since JUCE 8.0.17, no longer stands in the way). If
hosting ever comes back to that build it will be Audio Units loaded out of
process (AUv3), which is a different piece of work.

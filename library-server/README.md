# carve-library

The Worker that serves Carve DAW's downloadable sound library out of the
`carve-library` R2 bucket, at <https://carve-library.hashrock.workers.dev>.

| Path | What |
| --- | --- |
| `/v2/library.json` | The list the app reads: each pack's category, version, sizes, URL and SHA-256 |
| `/v1/library.json` | The same for apps from before the SFZ Player: only the `voicebank` and `soundfont` packs |
| `/v1/packs/<id>/<version>/<id>-<version>.zip` | A pack: `README-Carve.txt` and the author's folder, unchanged |
| `/v1/packs/<id>/<version>/README.txt` | Its credits and the author's terms, UTF-8, readable before downloading |

GET and HEAD only, with Range and ETag. Pack files are immutable; a new
version is a new path, and `library.json` (cached 5 minutes) points at it.

## Packs

| id | Pack | Author | Terms |
| --- | --- | --- | --- |
| `adachi-rei` | 足立レイ 3.5.0 (UTAU) | みさいる | Redistribution and use in programs allowed; corporate commercial use needs permission |
| `koharune-ami` | 小春音アミ 単独音 3.00 (UTAU) | あみたろ | Redistribution allowed, notify the author afterwards |
| `koharune-ami-vcv` | 小春音アミ 連続音 1.10 (UTAU) | あみたろ | Same |
| `zetto` | Zetto 2.0 (UTAU) | ZipZap Productions | Redistributed with ZipZap's permission (X, 2026-12-04); credit and the [Terms of Use](https://www.zipzapproductions.com/utau/tou) link required |
| `passo` | Passo 3.0 (UTAU) | ZipZap Productions | Same |
| `nerim-kr-cvvc` | ネリム (네림 / Nerim) 韓国語 CVVC, Act1 (UTAU) | ponguin | Redistributed unmodified with ponguin's permission (email, 2026-12-24); credit, the official site and the [guidelines](https://pongguin.wixsite.com/utaunerim/blank-2) shown |
| `generaluser-gs` | GeneralUser GS 2.0.3 (SF2) | S. Christian Collins | Free to use and to include in software; host your own copy |
| `emilyguitar-lite` | Emilyguitar, lightened (SFZ) | Karoryfer Lecolds | CC0 |
| `fashionbass-lite` | Fashionbass, lightened (SFZ) | Karoryfer Lecolds | CC0 |
| `virtuosity-drums-lite` | Virtuosity Drums, lightened (SFZ) | Versilian Studios / Virtuosity Musical Instruments | CC0 |
| `osiris-piano-lite` | Osiris Piano 0.925, lightened (SFZ) | Versilian Studios / Karoryfer Lecolds | CC0 |
| `vsco-upright-piano-lite` | VSCO 2 CE Upright Piano, lightened (SFZ) | Versilian Studios, recorded by Simon Dalzell / Ivy Audio | CC0; the authors ask for credit, and that the samples not be sold |
| `shinyguitar-lite` | Shinyguitar, lightened (SFZ) | Karoryfer Lecolds | CC0 |
| `meatbass-lite` | Meatbass, lightened (SFZ) | Karoryfer Lecolds | CC0 |
| `gogodze-phu-vol-ii-lite` | Gogodze Phu Vol II, lightened (SFZ) | Karoryfer Lecolds | CC0 |
| `big-rusty-drums-lite` | Big Rusty Drums, lightened (SFZ) | Karoryfer Lecolds | CC0 |

`kind` is `voicebank` (the entry is the voicebank folder), `soundfont` (an
`.sf2`) or `sfz` (an `.sfz`, its samples in the folders it names beside it).
An app from now on drops an entry of a kind it does not know. Apps from
before `sfz` read every kind but `soundfont` as a voicebank, so they would
list an SFZ pack as a singer that does not load: they read `v1/library.json`,
which leaves SFZ packs out, and the app from now on reads `v2/library.json`,
which lists them all. The pack files themselves stay under `v1/packs/`.

`category` groups the list in the app's window, one button for each category
the list has: `voice`, `keys`, `guitar`, `bass`, `drums`, `multi` (a General
MIDI set of everything) or `other`. Every entry in `packs.json` needs one
(the script refuses a pack without). An app reading an entry without one, or
with one it does not know, files it by its kind (a voicebank under voice, an
SF2 under multi, an SFZ under other). The SFZ packs
are described below and in [docs/sfz.md](../docs/sfz.md).

Each pack's entry in `packs.json` names where its terms are, and they are
copied into its README in full.
Where the terms forbid redistribution and the author allowed Carve to, `permission`
says so in the README's own sentence.
Terms an author keeps only on the web go in `termsUrl`, which the README
prints beside the homepage; files taken out of the author's distribution
beyond system files (an editor's project, a cache) are listed in `omitted`.

## Publishing

    cd library-server && wrangler deploy        # the Worker (rarely)
    scripts/package-library.py                  # build into build-library/, check it
    scripts/package-library.py --upload         # build and put everything into R2

To add or update a pack: unpack the author's distribution, add or edit its
entry in `packs.json` (bump `version` for an update), then upload. On a machine without every pack's source, `--keep-published` lists the packs
it cannot build as they are published now. The script
uploads the two `library.json` last, so a list never names a file that is not there.
After the change to v2, deploy the Worker once (it serves `/v2/` too) and
upload, or the app finds no list until then and shows the copy it cached.
The zips are deterministic: the same sources give the same SHA-256.

## Light SFZ instruments

Nine CC0 SFZ instruments are offered as light copies rather than the authors'
full distributions, which are 0.2 to 1.4 GB each. `sfz-lite.json` says, for
each, which mapping to start from and how much to keep;
`scripts/make-lite-sfz.py` reads it, thins the mapping (velocity layers, round
robins, sampled pitches, silent tails) and writes one flat `.sfz` beside its
samples as 16-bit FLAC.

| id | Instrument | Source mapping | Kept | Size |
| --- | --- | --- | --- | --- |
| `emilyguitar` | Emilyguitar (Karoryfer) | `emily_basic.sfz` | 4 velocities, 3 round robins, pitches a minor third apart | 14 MB |
| `fashionbass` | Fashionbass (Karoryfer) | `fashionbass.sfz` | 4 of 5 velocities, 2 of 3 round robins, minor thirds | 21 MB |
| `virtuosity-drums` | Virtuosity Drums | `Programs/06-mid-mic.sfz` | the stereo mid mic, 5 velocities × 2 hits, no snares-off or Epic layers, 44.1 kHz | 35 MB |
| `osiris-piano` | Osiris Piano | `Programs/01-natural.sfz` | mic B, pedal up, noise reduced; both velocities | 29 MB |
| `vsco-upright-piano` | VSCO 2 CE Upright Piano | `UprightPiano.sfz` (`SFZ` branch) | every region; its volumes put into the samples | 35 MB |
| `shinyguitar` | Shinyguitar | `Programs/main.sfz` | pickup and mic with their Blend, one voice, 4 velocities × 3, minor thirds | 42 MB |
| `meatbass` | Meatbass | `Programs/04_pizz.sfz` and `02_arco_3vel.sfz` | pizzicato and looped arco on keyswitches (10, 11), one voice | 28 MB |
| `gogodze-phu-vol-ii` | Gogodze Phu Vol II | `Programs/Kit.sfz` | five of seven mics, 4 velocities × 3 hits | 20 MB |
| `big-rusty-drums` | Big Rusty Drums | `Programs/02-basic.sfz` | the basic kit (sticks), 5 velocities × 3 hits | 63 MB |

The packs are downloaded by apps from before the SFZ Player read controllers
(1.2.0) as well. A mapping that leans on them is therefore written so that it
plays as its author starts it without them (`rebase`, `fix`); such an app plays
its softer velocity layers quieter than they should be (`amp_velcurve_N`), as it
does the first three packs'.

    git clone --depth 1 https://github.com/sfzinstruments/karoryfer.emilyguitar ~/sfz/karoryfer.emilyguitar
    git clone --depth 1 https://github.com/sfzinstruments/karoryfer.fashionbass ~/sfz/karoryfer.fashionbass
    git clone --depth 1 https://github.com/sfzinstruments/virtuosity_drums ~/sfz/virtuosity_drums
    for r in Osiris_Piano karoryfer.shinyguitar karoryfer.meatbass karoryfer.gogodze-phu-vol-ii karoryfer.big-rusty-drums; do
        git clone --depth 1 https://github.com/sfzinstruments/$r ~/sfz/$r; done
    git clone --depth 1 --branch SFZ https://github.com/sgossner/VSCO-2-CE ~/sfz/VSCO-2-CE
    scripts/make-lite-sfz.py                    # into build-sfz-lite/, about 280 MB in all
    scripts/make-lite-sfz.py --dry-run          # only count what would be kept

Each output folder is a pack in `packs.json` (kind `sfz`, id with `-lite` after
it): make them before running `package-library.py`, which reads them from
`build-sfz-lite/`. `modified` in the entry makes the pack's README say it is
not the author's own distribution.

# carve-library

The Worker that serves Carve DAW's downloadable sound library out of the
`carve-library` R2 bucket, at <https://carve-library.hashrock.workers.dev>.

| Path | What |
| --- | --- |
| `/v1/library.json` | The list the app reads: each pack's version, sizes, URL and SHA-256 |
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
| `generaluser-gs` | GeneralUser GS 2.0.3 (SF2) | S. Christian Collins | Free to use and to include in software; host your own copy |

Each pack's entry in `packs.json` names where its terms are, and they are
copied into its README in full.
Terms an author keeps only on the web go in `termsUrl`, which the README
prints beside the homepage; files taken out of the author's distribution
beyond system files (an editor's project, a cache) are listed in `omitted`.

## Publishing

    cd library-server && wrangler deploy        # the Worker (rarely)
    scripts/package-library.py                  # build into build-library/, check it
    scripts/package-library.py --upload         # build and put everything into R2

To add or update a pack: unpack the author's distribution, add or edit its
entry in `packs.json` (bump `version` for an update), then upload. The script
uploads `library.json` last, so the list never names a file that is not there.
The zips are deterministic: the same sources give the same SHA-256.

## Light SFZ instruments

Three CC0 SFZ instruments are offered as light copies rather than the authors'
full distributions, which are 0.2 to 1.4 GB each. `sfz-lite.json` says, for
each, which mapping to start from and how much to keep;
`scripts/make-lite-sfz.py` reads it, thins the mapping (velocity layers, round
robins, sampled pitches, silent tails) and writes one flat `.sfz` beside its
samples as 16-bit FLAC.

| id | Instrument | Source mapping | Kept | Size |
| --- | --- | --- | --- | --- |
| `emilyguitar` | Emilyguitar (Karoryfer) | `emily_basic.sfz` | 4 velocities, 3 round robins, pitches a minor third apart | 14 MB |
| `fashionbass` | Fashionbass (Karoryfer) | `fashionbass.sfz` | 4 of 5 velocities, 2 of 3 round robins, minor thirds | 21 MB |
| `virtuosity-drums` | Virtuosity Drums | `Programs/06-mid-mic.sfz` | the stereo mid mic, 5 velocities × 2 hits, no snares-off or Epic layers, 44.1 kHz | 32 MB |

    git clone --depth 1 https://github.com/sfzinstruments/karoryfer.emilyguitar ~/sfz/karoryfer.emilyguitar
    git clone --depth 1 https://github.com/sfzinstruments/karoryfer.fashionbass ~/sfz/karoryfer.fashionbass
    git clone --depth 1 https://github.com/sfzinstruments/virtuosity_drums ~/sfz/virtuosity_drums
    scripts/make-lite-sfz.py                    # into build-sfz-lite/, about 66 MB in all
    scripts/make-lite-sfz.py --dry-run          # only count what would be kept

The output folders are meant to become packs in `packs.json` (kind `sfz`) once
the app reads SFZ.

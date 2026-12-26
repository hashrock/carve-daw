# Notice

Carve DAW is licensed under the **GNU Affero General Public License, version 3
or later** (AGPL-3.0-or-later). The full text is in [LICENSE](LICENSE).

## Why AGPL, and not something more permissive

The choice is not really a choice: it follows from what the app is built on.

| Dependency | Version here | Licence |
| --- | --- | --- |
| [JUCE](https://juce.com) | 8.0.17-security | AGPL-3.0, or a commercial JUCE licence |
| [VST3 SDK](https://steinbergmedia.github.io/vst3_dev_portal/) (inside JUCE, for hosting) | bundled | MIT |
| [ASIO SDK](https://www.steinberg.net/asiosdk) (Windows build only, for ASIO devices) | 2.3.4 | GPL-3.0, or Steinberg's ASIO licence |
| [TinySoundFont](https://github.com/schellingb/TinySoundFont) (the SF2 player) | commit 853a0a1 | MIT |
| [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) (the pitch shifter) | 1.4.0 | MIT |
| [world-rs](https://github.com/JamesFysh/world-rs) (the UTAU singer's vocoder, a Rust port of [WORLD](https://github.com/mmorise/World)) | v0.2.0 with one fix, from [our fork](https://github.com/hashrock/world-rs), commit 0d3560d | BSD-3-Clause |
| [CMU Pronouncing Dictionary](https://github.com/cmusphinx/cmudict) (Modelled Voice (EN)'s word list) | bundled, `assets/voice/en-dict.txt` | BSD-2-Clause-style |
| [Host Grotesk](https://github.com/Element-Type/HostGrotesk) (the letters of the Carve logo a video can end with) | weight 500, five letters as outlines in `src/visual/LogoEnding.cpp` and `web/www/logo.js`; the font itself is not included | OFL-1.1 |
| [Iconoir](https://iconoir.com) (the button icons) | 7.12.2, bundled as `src/app/IconoirPaths.h` and, for the web version, `web/www/iconoir.js` | MIT |
| FLAC, Ogg Vorbis, zlib, HarfBuzz, and the rest inside JUCE | bundled | Apache-2.0 / BSD / zlib / MIT |

The source tree and the GitHub Releases disk images use JUCE's copyleft arm,
the AGPL, and that combined work is distributed under the AGPL. A separate
Mac App Store build uses JUCE's commercial arm instead (JUCE 8 Starter). It
is not a relicensing of this repository. The cap and the CMake switch are in
[LICENSING.md](LICENSING.md). The text the app shows is
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

The network clause the AGPL is known for (section 13) is about software users
interact with over a network. Carve DAW is a desktop application and does not
talk to anyone, so in practice the obligation is the ordinary GPL one: whoever
receives the program can have the source it was built from, which is what this
repository is.

## The GitHub releases and the App Store build

The App Store's terms add restrictions -- DRM, a limit on the number of devices,
no redistribution -- that the AGPL and the GPL forbid adding: their whole point
is that whoever receives the program keeps the same freedoms. That conflict is
not about money, and giving the app away for free does not resolve it. VLC was
removed from the App Store over exactly this in 2011 and only returned after
being relicensed.

So the GitHub releases stay notarised disk images, built by `scripts/release.sh`
and published on the releases page. They are signed with a Developer ID and
stapled, and they stay under the AGPL. They do not go through Apple's store.

The App Store binary is a different compile (`-DCARVE_APP_STORE=ON`). It is
built under the commercial licences named above, it does not offer AGPL
redistribution of that binary, and it hosts no third-party plugins: the VST3
SDK is not linked, and Audio Unit hosting is switched off, because the App
Store sandbox does not load other vendors' code. Details, and the questions
that are still the owner's to answer, are in [LICENSING.md](LICENSING.md).

## Third-party notices

The permissive licences above ask for little, but they do ask that their
copyright notice and terms travel with every copy of the program, binaries
included. `scripts/release.sh` ships this file beside the app, so the texts are
reproduced here in full.

### WORLD

The UTAU singer's vocoder, played by world-rs, James Fysh's port of it to Rust
(v0.2.0 with one fix, from https://github.com/hashrock/world-rs). Its FFT
is RustFFT (MIT), not the C++ WORLD's. World-rs's own notice, then WORLD's.

```
Copyright (c) 2026 James Fysh

All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
this list of conditions and the following disclaimer in the documentation
and/or other materials provided with the distribution.
3. Neither the name of James Fysh nor the names of its contributors may be
used to endorse or promote products derived from this software without
specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

```
Copyright (c) 2010  M. Morise

All rights reserved.

Redistribution and use in source and binary forms, with or
without modification, are permitted provided that the following
conditions are met:

- Redistributions of source code must retain the above copyright
  notice, this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above
  copyright notice, this list of conditions and the following
  disclaimer in the documentation and/or other materials provided
  with the distribution.
- Neither the name of the M. Morise nor the names of its
  contributors may be used to endorse or promote products derived
  from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED
TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

### TinySoundFont

Used at commit 853a0a1. The notice is the one in `tsf.h`, the file that is
compiled in.

```
Copyright (C) 2017-2025 Bernhard Schelling
Based on SFZero, Copyright (C) 2012 Steve Folta (https://github.com/stevefolta/SFZero)

Permission is hereby granted, free of charge, to any person obtaining a copy of this
software and associated documentation files (the "Software"), to deal in the Software
without restriction, including without limitation the rights to use, copy, modify, merge,
publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons
to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### Signalsmith Stretch

The phase vocoder behind the Pitch Shifter, with Signalsmith Linear for its
FFT. Both are under the same MIT text. The Pitch Shifter plays carve-core's
line-for-line translation of the two into Rust
(`carve-core/src/effects/pitch_shifter`), which carries the same notice.
<https://github.com/Signalsmith-Audio/signalsmith-stretch>
<https://github.com/Signalsmith-Audio/linear>

```
MIT License

Copyright (c) 2022 Geraint Luff / Signalsmith Audio Ltd.
Copyright (c) 2025 Signalsmith Audio (Signalsmith Linear)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

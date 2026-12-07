# 動画書き出しの Windows / Linux 対応 — 調査と推奨

調査日: 2026-12-05（0.27.0 時点）。実装済み。

## TL;DR（推奨）

| OS | 方式 | 形式 | 追加依存 | CI 影響 |
| --- | --- | --- | --- | --- |
| macOS / iPad | **現状維持**（AVFoundation） | MP4 (H.264 / AAC) | なし | なし |
| Windows | **Media Foundation Sink Writer** | MP4 (H.264 High / AAC-LC) | なし（OS 標準。`mfplat` `mfreadwrite` `mfuuid` をリンクするだけ） | なし |
| Linux | **ffmpeg 外部プロセス**（同梱しない・PATH 検出） | MP4 (H.264 / AAC)。H.264 エンコーダが無い ffmpeg なら WebM (VP9 / Opus) に落とす | なし（ビルド時依存ゼロ。実行時に ffmpeg が必要） | なし（スモークテストを足すなら `apt install ffmpeg`） |

- 3 OS とも「SNS にそのまま上げられる MP4 (H.264 / AAC)」を出すのが最優先で、それを**ビルド時の追加依存ゼロ**・**特許ライセンスをこちらが負わない**形で満たせるのはこの組み合わせだけだった。
- エンコーダを自前で組み込む案（libvpx + libwebm、openh264 + minimp4 など）は、ビルド難易度か特許・ライセンス条件か再生互換性のどれかで割に合わない（後述）。ffmpeg 必須が受け入れられなくなったときの第 2 段階として「Linux のみ libvpx + libwebm + libopus を静的リンクして WebM」を残しておく。
- Apple 版を共通実装に置き換える価値はない（VideoToolbox のハードウェアエンコードと iPad / App Store ビルドが失われるだけ）。ただし「フレームを描く」「WAV を読んでインターリーブする」「進捗と中断」の部分は共通化して、各バックエンドを薄くする。

## 実装の状況

推奨案を実装した (154bfc0)。実装前の構成の調査と実装の設計は git の履歴にある。ファイルと、設計からの差分:

| ファイル | 中身 |
| --- | --- |
| `src/export/VideoEncoder.h` | `getVideoFormat()`（形式名と拡張子、無ければ `nullopt`）、`getVideoUnavailableReason()`、`VideoEncodeJob::paint`（テストカード用） |
| `src/export/VideoEncoderCommon.*` | `FrameRenderer`、`MixdownReader`（float / int16 でインターリーブ）、`totalFramesFor` / `frameTime` / `progressFor` |
| `src/export/VideoEncoderApple.mm` | 共通部品を使う形に整理（動作は従来どおり） |
| `src/export/VideoEncoderWindows.cpp` | Media Foundation Sink Writer。`mfplat.dll` / `mfreadwrite.dll` は遅延ロードし、`LoadLibraryExW` で存在を確かめてから使う |
| `src/export/FfmpegVideoPlan.*` | ffmpeg の `-encoders` の解析、エンコーダ選択、コマンドライン組み立て（juce_core のみ。`tests/FfmpegVideoPlanTests.cpp` で検査） |
| `src/export/VideoEncoderFfmpeg.cpp` | ffmpeg の検出（`$CARVE_FFMPEG` → `PATH` → 定番の場所）、`posix_spawn` + パイプでの起動、SIGPIPE 対策、`.carve-partial` に書いて完了時にリネーム |
| `src/export/VideoEncoder.cpp` | どのバックエンドも無いときのスタブ（`CARVE_VIDEO_ENCODER=NONE`） |
| `tests/VideoExportCheck.*` + `carve-render --check-video` | 2 秒のテストカード（上が赤・下が青・白い棒）を書き出す |
| `scripts/check-video-file.sh` | ffprobe / ffmpeg でコーデック・サイズ・長さ・上下と色を確認 |
| CMake | `CARVE_VIDEO_ENCODER`（`APPLE` / `MEDIA_FOUNDATION` / `FFMPEG` / `NONE`）と `carve_add_video_encoder()`。carve と carve-render の両方に付ける |
| CI | `windows.yml` と `build-linux.yml` に `--check-video` を追加。エンコーダのファイルを変える PR でも両ワークフローが走る |

設計からの差分:

- MF の `MF_MPEG4SINK_MOOV_BEFORE_MDAT`（faststart 相当）は SDK での定義を確かめられていないので入れていない。Windows 版の MP4 は moov が末尾になる（X などへのアップロードには支障なし、ブラウザでのプログレッシブ再生が少し遅れるだけ）。
- MF はハードウェア MFT を有効にしていない（`MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS` 無し）。Direct3D デバイスマネージャ無しで RGB を渡すと失敗する GPU ドライバがあるため、ソフトウェアの H.264 エンコーダに固定した。720p30 ならフレーム描画の方が重い。
- ffmpeg の H.264 経路は BT.709 / limited range を明示して変換・タグ付けする。
- ffmpeg 経路では音声を自前でエンコードせず、ミックスダウン WAV をそのまま ffmpeg に渡す。
- 「使えない理由」は `NEEDS_TRANS` で英語のまま保持し、表示時に翻訳する（`scripts/check-translations.py` を通すため）。

検証済み（macOS）: Apple 版と、`-DCARVE_VIDEO_ENCODER=FFMPEG` にした ffmpeg 版（Homebrew の ffmpeg）で `--check-video` → `check-video-file.sh` が通る。ffmpeg 版は H.264 が無い ffmpeg での WebM フォールバック、ffmpeg が見つからない場合、ffmpeg が途中で落ちる場合（エラーに ffmpeg の出力が付き、partial が残らない）も確認した。Windows 版と Linux 上での実行は CI で確認する。

---

## ライセンス上の前提

GitHub 配布物は AGPL-3.0-or-later（`LICENSING.md`）。GPL 系ライブラリをリンクすること自体は問題ないが、**特許**（H.264 / AAC のプール）は著作権ライセンスとは別の問題で、自前でエンコーダを同梱・配布すると配布者側の問題になりうる。App Store ビルドは Apple のみなので今回の検討対象外（AVFoundation のまま）。

---

## 1. 候補の比較

### 1.1 Windows

| 案 | 依存 | ビルド | ライセンス / 特許 | 再生互換 | 速度 | 備考 |
| --- | --- | --- | --- | --- | --- | --- |
| **A. Media Foundation Sink Writer (H.264/AAC MP4)** | OS 標準 | `mfplat mfreadwrite mfuuid` をリンクするだけ | OS 側でライセンス済み | 最良（Mac 版と同じ形式） | HW エンコーダがあれば GPU、無ければ MS のソフトウェア MFT | N/KN エディションは Media Feature Pack 未導入だと MF が無い → 実行時検出で無効化 |
| B. ffmpeg 外部プロセス | 実行時のみ | ゼロ | ユーザーの ffmpeg 次第 | 最良 | 速い | Windows ユーザーに ffmpeg 導入を求めるのは酷。A のフォールバック程度 |
| C. 自前組み込み（libvpx 等） | 数 MB | libvpx の MSVC ビルドは configure → vcxproj 生成 → msbuild で壊れやすい | BSD | WebM は SNS 不可 | 中 | 不採用 |

MF の要点（出典: [MPEG-4 Support in Media Foundation](https://learn.microsoft.com/en-us/windows/win32/medfound/mpeg-4-support-in-media-foundation), [Tutorial: Encoding an MP4 File](https://learn.microsoft.com/en-us/windows/win32/medfound/tutorial--encoding-an-mp4-file-), [Overview of Encoding in Media Foundation](https://learn.microsoft.com/en-us/windows/win32/medfound/overview-of-encoding-in-media-foundation), [H.264 Video Encoder](https://msdn.microsoft.com/en-us/library/dd797816(v=VS.85).aspx)）:

- Sink Writer は非圧縮データを受け取り、必要なエンコーダ MFT を自分で挟んで MP4 に書く。H.264 の High プロファイルは Windows 8 以降、AAC エンコーダは Windows 7 以降。
- MS の AAC エンコーダは入力が **16-bit PCM、44.1k / 48k、ビットレートは 96/128/160/192 kbps のみ**（`MF_MT_AUDIO_AVG_BYTES_PER_SECOND` = 12000/16000/20000/24000）。Mac 版の 256 kbps は出せないので Windows はステレオ 192 kbps にする。サンプルレート制約は既存の「MP4 なら 48k 以下」で満たされている。
- N / KN エディションには MF が入っておらず、Media Feature Pack（Windows 10/11 では「オプション機能」）が必要。導入に失敗する報告もある（[Media Feature Pack for Windows N](https://support.microsoft.com/windows/media-feature-pack-for-windows-n-8622b390-4ce6-43c9-9b42-549e5328e407), [Media Feature Pack list for Windows N editions](https://support.microsoft.com/en-us/help/3145500)）。→ `canEncodeVideo()` で `MFStartup` と H.264 / AAC エンコーダ MFT の列挙が通るかを見て、無ければメニューに出さない（または無効化して理由を出す）。

### 1.2 Linux

Linux には OS 標準のエンコード API が無い（GStreamer はデスクトップに入っていることが多いが、H.264 エンコーダ `x264enc` は plugins-ugly で既定では入っていないことが多く、結局 ffmpeg 案と同じ「ユーザー環境次第」になるうえ API が重い）。

| 案 | 追加依存（同梱サイズ） | ビルド難易度 | ライセンス / 特許 | 再生互換 | エンコード速度 ※ |
| --- | --- | --- | --- | --- | --- |
| **D. ffmpeg 外部プロセス（推奨）** | ゼロ（実行時に PATH の ffmpeg） | ゼロ。JUCE の `ChildProcess` は stdin に書けないので posix_spawn + pipe を自前で ~100 行 | 配布物に特許対象コードを含まない。ffmpeg は別プログラムとして起動するだけなので AGPL との結合も問題なし | MP4 なら最良 | x264 veryfast: 1.6 s |
| E. WebM: libvpx (VP9) + libwebm + libopus | 静的で ~3–4 MB | **libvpx が autotools 風の独自 configure**（CMake 無し）。Linux なら ExternalProject + make + nasm で可。MSVC は壊れやすい ([libvpx README](https://chromium.googlesource.com/webm/libvpx/+/main/README), [cerbero MR](https://gitlab.freedesktop.org/gstreamer/cerbero/-/merge_requests/26))。libwebm・libopus は CMake で FetchContent 可 | BSD、VP9/Opus はロイヤリティフリー | ブラウザ・YouTube・Discord は可。**X(Twitter)/Instagram は不可**。Safari は 14.1+ (Big Sur 11.3+)、WebM Opus の安定は Safari 17.4 から ([caniuse webm](https://caniuse.com/webm), [WebKit 238546](https://bugs.webkit.org/show_bug.cgi?id=238546)) | VP9 realtime: 2.7 s |
| E'. WebM: SVT-AV1 / libaom + libwebm | ~5–10 MB | CMake あり。nasm 推奨 | AOM ロイヤリティフリー | E より悪い（古い端末・Windows は AV1 拡張が要る） | SVT-AV1 preset10: 1.9 s |
| E''. 音声だけ Vorbis | 追加ゼロ（JUCE が libvorbis を同梱、Ogg 書き出しで既に使用） | JUCE 内部の `OggVorbisNamespace` を直接触る必要があり脆い | BSD | WebM Vorbis は Safari で不安定 ([WebKit 302554](https://bugs.webkit.org/show_bug.cgi?id=302554)) | — |
| F. MP4: openh264 + minimp4 + 音声 | openh264 ~1 MB + minimp4（ヘッダオンリー、CC0） | openh264 は meson/make。minimp4 は 1 ヘッダ | **ソースからビルドした openh264 は Cisco の特許費用負担の対象外**。対象になるのは Cisco 配布のバイナリを**エンドユーザーが別途ダウンロード**した場合だけで、"OpenH264 Video Codec provided by Cisco Systems, Inc." 表示も必要（[Debian copyright](https://metadata.ftp-master.debian.org/changelogs/main/o/openh264/stable_libopenh264-cisco7.copyright), [webrtcHacks](https://webrtchacks.com/cisco-openh264/), [Fedora FESCo #1359](https://pagure.io/fesco/issue/1359)）。Firefox 同様の実行時ダウンロード機構を作る必要がある | H.264 なので映像は最良。ただし音声が問題（下） | openh264 は x264 より遅く画質も劣る |
| F の音声 | — | — | **AAC**: fdk-aac は GPL 非互換の独自ライセンス、FAAC は品質と特許の問題。**Opus-in-MP4**: minimp4 の muxer は `mp4a`（AAC）しか書けない（`minimp4.h` の sample entry を確認。`dOps` 無し）ので自前で box を足す必要があり、さらに X は「AAC-LC 必須」と明記 ([X media best practices](https://docs.x.com/x-api/media/quickstart/best-practices)) | → SNS 互換という F の利点が音声で消える | — |
| G. MJPEG-AVI / 非圧縮 AVI（依存ゼロ・自前 muxer） | ゼロ | 自前 RIFF muxer ~300 行 + JUCE の JPEG 書き出し | 問題なし | **ブラウザ・SNS 不可**、30 秒で 59 MB（MJPEG）、非圧縮なら 30 秒 3 GB 超 | 1.2 s |

※ 速度は参考値。M 系 Mac 上の Homebrew ffmpeg で 1280×720 / 30fps / 30 秒の `testsrc2`（BGRA 入力）+ 48k ステレオ音声を、映像 8 Mbps 目安で書き出した wall time。実際の書き出しは `renderFrame()`（JUCE のソフトウェア描画）が支配的になるはずで、どの方式でもエンコードはボトルネックにならない見込み。

| 計測 | 時間 | サイズ |
| --- | --- | --- |
| libx264 veryfast + AAC 256k (MP4) | 1.59 s | 30.8 MB |
| h264_videotoolbox + AAC (MP4, Mac 版相当) | 2.69 s | 29.5 MB |
| libvpx-vp9 realtime cpu-used 8 + Opus (WebM) | 2.65 s | 19.0 MB |
| libvpx VP8 realtime + Opus (WebM) | 6.34 s | 30.9 MB |
| SVT-AV1 preset 10, 4 Mbps + Opus (WebM) | 1.93 s | 16.4 MB |
| MJPEG q3 + PCM (AVI) | 1.24 s | 59.1 MB |

**ffmpeg のエンコーダ事情**: ディストリによって入っている H.264 エンコーダが違う。Fedora 標準の `ffmpeg-free` は `libx264` を含まず `libopenh264` のみ（RPM Fusion 版に差し替えれば libx264）([Fedora devel ML](https://lists.fedoraproject.org/archives/list/devel@lists.fedoraproject.org/thread/QHM7FLJZJZ7UQDU3ICGVCXQ2W55TXYLX/), [Fedora Discussion](https://discussion.fedoraproject.org/t/h-264-support-in-fedora-workstation-by-default/114521))。KDE の KPipeWire も同じ理由で libopenh264 フォールバックを持っている ([KDE bug 476187](https://bugs.kde.org/show_bug.cgi?id=476187))。→ `ffmpeg -hide_banner -encoders` を 1 回読み、`libx264` → `libopenh264` → （H.264 無し）`libvpx-vp9` + `libopus` で WebM、の順に選ぶ。Fedora ffmpeg-free でネイティブ `aac` エンコーダが有効かは**要確認**（無ければ `libopus` を MP4 に入れる案も ffmpeg なら容易だが SNS 互換は落ちる）。

### 1.3 再生互換性のまとめ

| 形式 | X / Instagram | YouTube / Discord | Chrome / Firefox / Edge | Safari | Windows 標準プレイヤー |
| --- | --- | --- | --- | --- | --- |
| MP4 H.264 / AAC-LC | ○（AAC-LC・yuv420p・プログレッシブ必須） | ○ | ○ | ○ | ○ |
| WebM VP9 / Opus | ×（公式に WebM 対応の記述なし） | ○ | ○ | 14.1+（Opus 安定は 17.4+） | 新 Media Player は WebM (VP8/VP9) 可とされる（Microsoft 公式の一覧は見つからず） |
| WebM AV1 / Opus | × | ○ | ○ | AV1 HW のある機種のみ | Store の AV1 拡張が必要 |
| MJPEG-AVI | × | △（再エンコード前提） | × | × | ○ |

出典: [X media best practices](https://docs.x.com/x-api/media/quickstart/best-practices), [Typefully: supported media formats](https://support.typefully.com/en/articles/8717768-supported-media-formats), [caniuse: WebM](https://caniuse.com/webm), [MacRumors: Safari WebM](https://www.macrumors.com/2021/02/18/safari-to-support-webm-after-11-years/), [Windows Media Player (2022) - Wikipedia](https://en.wikipedia.org/wiki/Windows_Media_Player_(2022)), [Codecs in Media Player - Microsoft Support](https://support.microsoft.com/en-au/windows/codecs-in-media-player-d5c2cdcd-83a2-4805-abb0-c6888138e456)

この DAW の動画書き出しは「曲 + 絵を SNS に上げる」用途が中心と考えられるので、MP4 (H.264 / AAC) を出せない案は第 1 候補にしない。

### 1.4 全 OS 共通実装にする価値

- 共通にできるのは「ffmpeg 外部プロセス」か「自前組み込み」だが、前者は Mac / iPad（サンドボックス・App Store）で使えず、後者は上記のとおり Linux でも割に合わない。
- AVFoundation と Media Foundation はどちらも OS が HW エンコーダとコーデック特許を面倒みてくれるので、**エンコード API は OS ごと、周辺ロジックだけ共通**が最適。

---

## 2. 第 2 段階の選択肢（ffmpeg 必須をやめたくなったら）

Linux のみ、**libvpx (VP9) + libwebm + libopus を静的リンクして WebM** を内蔵する。

- libwebm（`mkvmuxer`）と libopus は CMake を持つので FetchContent で入る（[libwebm](https://github.com/webmproject/libwebm) は `CMakeLists.txt` あり、BSD）。
- libvpx は CMake が無いので `ExternalProject_Add` で `configure --disable-examples --disable-tools --disable-docs --disable-unit-tests --enable-vp9 --disable-vp8-decoder --disable-vp9-decoder --enable-pic && make` を回す。nasm が必要（Ubuntu ランナーは apt で入る）。初回ビルドで数分増える。
- 内蔵 WebM と ffmpeg の両方がある場合は ffmpeg（MP4）を優先する。
- SNS（X / Instagram）に上げられない点は変わらないので、MP4 を内蔵で出したい要望が強くなった場合のみ「Cisco openh264 バイナリの実行時ダウンロード + minimp4（AAC は無いので音声だけ別途）」を再検討する。現時点では音声の AAC 問題が解けないため推奨しない。

---

## 3. 未確認・要検証事項

- GitHub Actions の Windows Server ランナーで MF の H.264 / AAC エンコーダ MFT が使えるか。
- MF Sink Writer に RGB32 を渡したときの上下の向き（`MF_MT_DEFAULT_STRIDE`）と、色変換が BT.709 / limited range になるか（Mac 版との色差）。
- `MF_MPEG4SINK_MOOV_BEFORE_MDAT` の有効 Windows バージョン。
- Fedora `ffmpeg-free` のネイティブ `aac` エンコーダの有無。
- Windows 11 の新 Media Player の WebM (VP9 / Opus) 対応（Microsoft 公式の形式一覧が見つからなかった）。

## 参考 URL

- Media Foundation: [MPEG-4 Support](https://learn.microsoft.com/en-us/windows/win32/medfound/mpeg-4-support-in-media-foundation) / [Tutorial: Encoding an MP4 File](https://learn.microsoft.com/en-us/windows/win32/medfound/tutorial--encoding-an-mp4-file-) / [Overview of Encoding](https://learn.microsoft.com/en-us/windows/win32/medfound/overview-of-encoding-in-media-foundation) / [H.264 Video Encoder](https://msdn.microsoft.com/en-us/library/dd797816(v=VS.85).aspx) / [Supported Media Formats](https://learn.microsoft.com/en-ca/windows/win32/medfound/supported-media-formats-in-media-foundation)
- Windows N: [Media Feature Pack for Windows N](https://support.microsoft.com/windows/media-feature-pack-for-windows-n-8622b390-4ce6-43c9-9b42-549e5328e407) / [Media Feature Pack list](https://support.microsoft.com/en-us/help/3145500)
- OpenH264: [Debian copyright (Cisco binary license)](https://metadata.ftp-master.debian.org/changelogs/main/o/openh264/stable_libopenh264-cisco7.copyright) / [webrtcHacks: Cisco OpenH264](https://webrtchacks.com/cisco-openh264/) / [Fedora FESCo #1359](https://pagure.io/fesco/issue/1359) / [cisco/openh264 releases](https://github.com/cisco/openh264/releases)（最新 v2.7.0, 2026-10）
- minimp4: [lieff/minimp4](https://github.com/lieff/minimp4)（CC0、muxer の音声 sample entry は `mp4a` のみ）
- libvpx / libwebm: [libvpx README](https://chromium.googlesource.com/webm/libvpx/+/main/README) / [cerbero: Build libvpx with msvc](https://gitlab.freedesktop.org/gstreamer/cerbero/-/merge_requests/26) / [webmproject/libwebm](https://github.com/webmproject/libwebm)
- Fedora の ffmpeg: [devel ML](https://lists.fedoraproject.org/archives/list/devel@lists.fedoraproject.org/thread/QHM7FLJZJZ7UQDU3ICGVCXQ2W55TXYLX/) / [Fedora Discussion](https://discussion.fedoraproject.org/t/h-264-support-in-fedora-workstation-by-default/114521) / [KDE bug 476187](https://bugs.kde.org/show_bug.cgi?id=476187)
- 再生互換: [X media best practices](https://docs.x.com/x-api/media/quickstart/best-practices) / [Typefully supported formats](https://support.typefully.com/en/articles/8717768-supported-media-formats) / [caniuse WebM](https://caniuse.com/webm) / [WebKit 238546](https://bugs.webkit.org/show_bug.cgi?id=238546) / [WebKit 302554](https://bugs.webkit.org/show_bug.cgi?id=302554) / [MacRumors: Safari WebM](https://www.macrumors.com/2021/02/18/safari-to-support-webm-after-11-years/) / [Windows Media Player (2022)](https://en.wikipedia.org/wiki/Windows_Media_Player_(2022)) / [Codecs in Media Player](https://support.microsoft.com/en-au/windows/codecs-in-media-player-d5c2cdcd-83a2-4805-abb0-c6888138e456)

# Carve DAW

曲を彫刻のように、盛ったり削ったりしながら作る macOS / Windows / Linux 用の DAW。
Synapse Audio の **Orion** を参考にした、Generator 中心・パターンベースの作り。
**パターンが第一級**で、パターンを直せば曲中の全配置に反映される。

**[ダウンロード (macOS 12 以降、Apple silicon のみ、署名・公証済み)](https://github.com/hashrock/carve-daw/releases/latest)**
・ [App Store (Mac・iPad)](https://apps.apple.com/app/carve-daw/id6833316222)
・ [紹介ページ](https://hashrock.github.io/carve-daw/)

App Store 版は Mac (Apple silicon / Intel のユニバーサル) と iPad (iPadOS 16 以降) で、
内蔵の楽器とエフェクトだけを使う (プラグインは読み込めない)。

Windows 版 (x64、`.zip`) と Linux 版 (x86_64、`.tar.gz`) も同じリリースページにある。
Windows 版はコード署名をしていないので、初回起動で SmartScreen の
「Windows によって PC が保護されました」が出る。「詳細情報」→「実行」で起動できる。
オーディオインターフェースの ASIO ドライバーがあれば、設定画面で ASIO を選べる。
Linux 版で動画を書き出すには ffmpeg が要る (`sudo apt install ffmpeg` など。
同梱はしていない)。

## 機能

- **楽器**: Slate Synth (内蔵シンセ) / **Wavetable Synth** (2 オシレーター + サブ + ノイズのウェーブテーブルシンセ。64 テーブル・52 プリセット、WAV 読み込み) / Drum Synth / Kick Designer (ガバキック) / **Acoustic Drums** (実録キットの再合成) /
  **Electric Bass** (実録ベースの再合成、ハンマリング・スライド) / **Modelled Piano** (物理モデルのアコースティックピアノ) /
  **Modelled Bass** (物理モデルのエレキベース。弦・両手・ピックアップ・アンプを計算) /
  Sampler / Drum Sampler (64 パッド) /
  SF2 Player (.sf2) / **UTAU Singer** (ピアノロールで歌詞を打つと UTAU 形式の音源が歌う) /
  **Modelled Voice (JP) / (EN)** (録音を使わない物理モデルの歌声。肺・声帯・声道を計算して日本語または英語の歌詞を歌う) /
  **Break Slicer** (ドラムループを切って刻む) / VST3・AU / オーディオトラック
- **作曲**: パターンとプレイリスト、ピアノロール、テンポ・拍子の変更、
  オートメーションと LFO
- **ミキサー**: インサートエフェクト、センド / リターン、グループバス、
  サイドチェイン。自前の Overtop (マルチバンドの上下コンプ)・Multiband Compressor / Limiter・Bus Compressor (パラレル)・Stereo Imager・Delay・Limiter など。
  重い仕上げ用エフェクトはマスタリングチェーンに置き、マスタリングモードの
  間だけ鳴らす (書き出しには常に入る)
- **マスタリング**: Analyzer (LUFS・LRA・True Peak・スペクトラム・ベクトル
  スコープ・位相相関。配信や放送の目標と比べる)、リファレンストラックとの A/B
  (ソロでミックスと差し替え、ラウドネスをそろえて切り替え、スペクトルも重ねて比べる)、Stereo Imager、
  書き出し時のラウドネス正規化と 16 bit ディザー
- **演奏と録音**: MIDI キーボードと PC キーボードで弾き、録音する。録音して
  いなくても直前のフレーズを拾える (Capture)。macOS / iPhone / iPad では、
  マイクやつないだ楽器の音もオーディオトラックに録れる (カウントインとメトロノームつき)
- **映像**: ビデオトラック (動画・GIF・静止画を曲に合わせて流す) と Flipbook
  (コマ単位で描くパラパラ漫画。8 段階のブラシ、網点のトーン、背景色)。その上に、
  流れるピアノロール (UTAU のピッチの線も)、スペクトラム、文字を重ねられる。
  プレイリストの「+ Generator > Visual」から足し、Video ウィンドウで見る
- **書き出し**: WAV / Ogg Vorbis / AAC / MP3、ミックスダウンかステム。ゲーム用の
  イントロ付きループ (`LOOPSTART` / `LOOPLENGTH`) にも対応。ビデオトラックの
  ある曲は MP4 (H.264 / AAC、720p30。横長 16:9 か縦長 9:16 のショート動画) にも書き出せる。macOS / iPad / Windows は
  OS のエンコーダ、Linux はインストール済みの ffmpeg を使う
- **付属**: サンプル曲 6 曲、ドラムキット、ドラムループ 2 つ

画面ごとの使い方と各機能の詳細は [docs/GUIDE.md](docs/GUIDE.md)。

## 主なショートカット

各ウィンドウ下部のヘルプバーが「その時できる操作」を表示する。標準的なもの
(Space, ⌘Z, ⌘S, ⌘C/X/V, ⌘スクロールでズーム) は省く。
Windows / Linux では ⌘ を Ctrl に読み替える (アプリ内の表記もそうなっている)。
やり直しは ⇧⌘Z (Windows / Linux では Ctrl+Y も)。

| キー | 動作 |
|---|---|
| ⌘E | 書き出し (WAV / Ogg / AAC / MP3 / MP4、ゲームループ) |
| ⌘R | 録音の開始 / 停止 (停まっていれば再生も始まる)。オーディオトラックを選んでいればマイクの音、それ以外は MIDI |
| ⇧⌘R | Capture: 直前に弾いたフレーズを新しいパターンにする |
| ⌘K | PC キーボードで弾く / やめる |
| ⇧⌘M | マスタリングモード (マスタリングチェーンを鳴らす / バイパスする) |
| `\` | リファレンス A/B (最後にソロにしたリファレンストラックのソロを切り替える) |
| ⇧⌘A | Analyzer (ラウドネス・スペクトラム・ステレオのメーター) |
| ⌘, | 設定 (オーディオ出力・MIDI 入力) |
| ⌘B | ブラウザの表示 / 非表示 |
| ⌘D | 複製 (プレイリストではクリップ、ピアノロールでは選択ノート。選択がなければパターンを Clone) |
| ⌘A | すべて選択 (ピアノロール・プレイリスト) |
| Return / Home | 先頭へ (LOOP の範囲があればその頭) |
| ↑ / ↓ | ピアノロール: 選択ノートを半音 (Shift で 1 オクターブ) 移調 |
| ← / → | ピアノロール: 選択ノートをグリッド 1 つずらす / プレイリスト: 選択クリップを 1 小節ずらす |
| Alt + ← / → / ↑ / ↓ | 画面の 1/4 ずつスクロール (プレイリスト・ピアノロール。選択があっても効く)。量と加速は設定の Editing で変えられる |
| = / - | 横方向に拡大 / 縮小 (プレイリスト・ピアノロール) |
| Alt + Shift + ↑ / ↓ | ピアノロールの行を高く / 低く |
| Esc | ドラッグ中ならそのドラッグを取り消す。そうでなければ選択を外す (ピアノロール・プレイリスト) |
| Q | クオンタイズ (選択ノート。選択がなければパターン全体) |
| B / E | ペイント / 選択ツール (プレイリスト)。Shift 押下中は一時的に選択ツールで、ペイント中はクリップの上からでも矩形選択できる |
| D / E | 描画 / 選択ツール (ピアノロール)。Shift 押下中は一時的に選択ツール |
| ⌘ + ノートをドラッグ | 複製して移動 (ドラッグ途中の押下 / 解放でも切り替わる) |
| Alt 押下中 | Snap を一時的に無視 (ピアノロールはドラッグ・描画の途中でも。プレイリストはオーディオ / ビジュアルクリップとオートメーションのポイント) |
| 右クリック | ピアノロール: 選択中のノート上で選択を削除、それ以外は消しゴム / 行ラベル: Generator のメニュー |
| 右ドラッグ | 消しゴム (ピアノロール・プレイリスト)。Mac では Ctrl + クリック / ドラッグも右クリック扱い |

## ビルド

### macOS

```sh
./run.sh            # ビルドして起動 (初回は JUCE の取得で ~300MB)
./run.sh --test     # テスト (モデル層)
```

素の CMake なら `cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel 8`。ジョブ数は省かないこと (Makefile では `-j` 無制限になる。[build-time-profile.md](docs/build-time-profile.md))。

### Linux (Ubuntu 22.04/24.04)

依存パッケージ (ALSA / X11 / FreeType / curl など) の一覧とビルド手順は
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#linux-ubuntu-22042404)。

テスト・ヘッドレスレンダラ (`carve-render`)・配布の手順と実装メモは
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)。

## ライセンス

ソースと GitHub Releases の配布物は **AGPL-3.0-or-later** ([LICENSE](LICENSE))。
Mac App Store 向けは別ビルドで、JUCE Starter を使う。売上の上限と `-DCARVE_APP_STORE=ON` は
[LICENSING.md](LICENSING.md)。依存関係の文言は [NOTICE.md](NOTICE.md) と
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)。経緯も NOTICE.md にある。

JUCE のライセンスの都合で、プルリクエストは受け付けていない (理由は [LICENSING.md](LICENSING.md))。
作っている動機は、一般的なオープンソースソフトウェアと同じ。不具合の報告や質問は
[Issues](https://github.com/hashrock/carve-daw/issues) へ。

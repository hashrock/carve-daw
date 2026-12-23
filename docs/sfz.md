# SFZ Player

SFZ 音源 (`.sfz` と、それが名前で指すサンプルのフォルダー) を鳴らすジェネレーター。
型は `Generator::sfzType` (`"sfz"`)、プラグインは `carveSfz`。

## どこに何があるか

| 層 | ファイル | 中身 |
|---|---|---|
| `kernels` | `src/kernels/sfz/SfzFile.*` | SFZ のテキストを `Instrument` (リージョンの並び、キースイッチ、作者のつまみ、曲線、未対応のオペコード) に読む。ファイルは読まない (`#include` は呼び出し側が渡す関数で読む) |
| `kernels` | `src/kernels/sfz/SfzKernel.*` | 再生の C++ 版 (Rust 版の基準)。ボイス 96、線形補間、DAHDSR のアンプ EG、ループ、ラウンドロビン、乱数、キースイッチ、リリーストリガー、チョークグループ、サスティンペダル、ピッチベンド。`Source::index` が音源を平らな `RegionView` / `SourceView` に並べ、再生はそれだけを読む |
| carve-core | `carve-core/src/instruments/sfz.rs` | 再生の Rust 版。`SfzKernel.cpp` を 1 行ずつ移したもの。同じ `SourceView` のバイト列を読む |
| `plugins` | `src/plugins/SfzPlugin.*` | `.sfz` を読み、サンプルをデコードして (`readSamplerFile`。同じファイルは 1 度だけ) カーネルの `Shared` に渡す |
| `model` | `Generator::getSfzFile` / `setSfzFile` | SF2 Player と同じく SOUND ノード 1 つで `.sfz` を持つ。つまみはプラグインの状態 (`keepsPluginState`)。別のファイルにすると、CC の値 (`cc0`〜`cc127`) だけを消す |
| `sync` | `InstrumentTypes.h`、`LiveSync.cpp`、`CoreRender.cpp` | 再生用の Shared を埋め、書き出しでは自前の Shared に読ませる |
| `app` | `SfzEditor.*`、`GeneratorController.cpp` | Inst タブ (ファイル、つまみ、奏法の一覧、未対応の表示)、追加メニュー、Sound Library |

再生は SF2 Player と同じく Rust 版が受け持つ (`SfzPlugin` = `PluginType<kernels::Ported<SfzKernel>>`)。

- **native** (carve-core が曲を鳴らすとき): パッチは `{ "path", "modified" }` だけ。carve-core が
  ホストに `lend_sfz` で音源を借りる。ホスト側 (CoreRender.cpp の `lendSfz`) は `loadSfz` で読んだもの
  (ウィンドウの Shared と同じ 1 つ) を `SourceView` にして貸す
- **hosted** (ウィンドウ、`CARVE_HOSTED_INSTRUMENTS`): `SfzKernel::PortBridge` が Shared の Source を持ち、
  新しいものが出たら `carve_fx_set_sfz` で `SourceView` を渡す
- いま効いているキースイッチは、ポートがメーターとして毎ブロック返し (`meters()[0]`)、
  `SfzKernel::publishMeters` が `Shared::currentSwitch` に書く。エディターはそれを読む

`.sfz` の読み込み (パーサー) は C++ のまま。Rust 版は読まれたものを鳴らすだけ。

C++ 版と Rust 版が同じ音であることは `carve-render --check-rust-ports` (ランダムな音源・ノート・CC・
差し替えで 1 サンプルずつ比べる) と、`carve-sync-tests "[sfz]"` の native と hosted の書き出しの比較で確かめる。
`SfzKernel.cpp` は `CARVE_PORTED_KERNEL_SOURCES` に入っていて `-ffp-contract=off` で組む。乱数は
juce::Random ではなく xorshift32 (両方に同じものを書いた)。

## 読むオペコード

- ヘッダー: `<control>` `<global>` `<master>` `<group>` `<region>`。上のヘッダーの値が下に引き継がれる
- `<control>`: `default_path`、`note_offset`、`octave_offset`、`set_ccN` (小数も可)、`set_hdccN`、`label_ccN`
- `<curve>`: `curve_index` (なければ 7 以降の次の番号)、`v000`〜`v127` (間は直線)。組み込みの 0〜6 もある
- 前処理: `#define $NAME 値`、`#include "path"` (8 段まで)、`//` と `/* */` のコメント
- 範囲: `lokey` `hikey` `key` `lovel` `hivel` `loccN` `hiccN`
- 音程: `pitch_keycenter` `pitch_keytrack` `transpose` `tune` `bend_up` `bend_down`
- 音量: `volume` `amplitude` `pan` `width` `amp_veltrack` `amp_velcurve_N` (点の間は直線。なければベロシティの 2 乗)
- サンプル: `sample` (値に空白を含んでよい。`\` は `/` に直す) `offset` `end` `loop_mode` `loop_start` `loop_end`
- EG: `ampeg_delay` `ampeg_attack` `ampeg_hold` `ampeg_decay` `ampeg_sustain` `ampeg_release`
- CC による変化: `tune` (`pitch`) `volume` (`gain`) `amplitude` `pan` `width` `ampeg_*` に `_onccN` (`_ccN`) と
  `_curveccN`。`ampeg_*` は発音したときの値、ほかは鳴っている音も 5 ms かけて追う (`_smoothccN` は読み飛ばす)
- 発音条件: `trigger` (attack / release / first / legato) `seq_length` `seq_position` `lorand` `hirand`
- キースイッチ: `sw_lokey` `sw_hikey` `sw_last` `sw_down` `sw_up` `sw_previous` `sw_default` `sw_label`
- チョーク: `group` `off_by` `off_mode`

ループの最後のフレームは、ループの先頭につながる (ファイルの最後まで使うループも続く)。
`sample=*silence` は音を出さず、`group` による消音だけをする (閉じたハイハットが開いたほうを止めるのに使われる)。

それ以外 (フィルター、LFO、`*sine` などの内蔵波形、`<effect>`) は鳴らさずに
`Instrument::unsupported` に名前を残し、エディターの下に出す。

ノート名は c4 = 60 (SFZ の慣例)。`sw_default` がない音源は、いちばん低いキースイッチで始める
(仕様どおり -1 にすると、キースイッチのある音源が最初は何も鳴らないため)。

## つまみ

どの音源にもあるもの (既定値なら、音源に書いてあるとおりの音):

| つまみ | 働き |
|---|---|
| Attack | 音源のアタックに足す (0〜5 秒) |
| Release | 中央が音源のまま。左は短く (端で 0)、右は長く (端で +5 秒)。放したときの値を使う |
| Velocity | 強弱の差 (dB) を何倍にするか。0 % で一定、100 % で音源のまま、200 % で 2 倍 |
| Tune | ±1200 セント |
| Level | 音量 |

音源の作者が決めたもの (`Instrument::controls`): `label_ccN` で名前が付いていて、再生が実際に読む CC
(`loccN` / `hiccN` か、深さが 0 でない `_onccN`) だけを出す。効かないつまみは出さない。

- パラメーターは CC 0〜127 の全部にある (`SfzKernel::firstController` から)。既定値は範囲の外の `unset` (-1) で、
  「音源の初期値 (`set_ccN`) に任せる」という意味
- パラメーターは**変わったときだけ**コントローラーを動かす。MIDI の CC と後勝ちになる
- 名前と初期値は音源によるので、`offeredParameter` (`CorePlugin.h`) が読み込んである音源に聞く。
  オートメーションの一覧はこれを使う。別の音源に替えて名前がなくなった CC も、レーンが残っていれば「CC 76」として出す

## 奏法 (キースイッチ) とピアノロール

奏法の切り替えは、キースイッチのキーのノートを、鳴らしたいノートより前に送ることで行う。
プレイヤーはスイッチのキーを受けると `currentSwitch` を変え、そのキーに `sw_last` の条件を
持つリージョンだけを鳴らす。スイッチのキー自体には (リージョンがなければ) 音はない。
いまはパターンにスイッチのノートを置けばそのまま切り替わる。

ピアノロールの奏法 UI はこの上に載せる。予定している形:

1. 音源の奏法の一覧は `Instrument::articulations` (キーと `sw_label`)。エディターは
   `SfzTarget::getLoad()` から読む。レーンが出す選択肢もこれ
2. ノートごとの奏法をモデルに持たせる (Electric Bass の `Note::Technique` と同じ考え方で、
   ただし値は音源ごとのキー番号)。`GeneratorTypeInfo` に読むかどうかのフラグを足す
3. `sync/InstrumentTypes.h` の SFZ の行に新しい `NoteContent` (例: `keyswitchNotes`) を書き、
   `ClipContent.cpp` のコンパイラーが、奏法の変わるノートの直前に長さの短いスイッチのノートを
   差し込む。カーネルは変えなくてよい (同じブロック内で スイッチ → ノート の順なら新しい奏法で鳴る。
   `tests/SfzTests.cpp` が確かめている)

## ダウンロード (Sound Library)

`LibraryKind::sfz` (library.json の `"kind": "sfz"`)。`entry` は `.sfz` のパスで、サンプルは
その `.sfz` が指すとおりにパックのフォルダーに入れる。インストール済みのパックは追加メニューの
Sound Library と、空の SFZ Player の Recent に並ぶ。
読み込んだ後も、Inst タブの上の音源名のボタン (`SoundButton`。SF2 Player と UTAU の歌い手も同じ部品) から差し替えられる。

載せているパック (どれも CC0 の軽量版):

| id | 音源 | ダウンロード |
|---|---|---|
| `emilyguitar-lite` | Emilyguitar | 11 MB |
| `fashionbass-lite` | Fashionbass | 19 MB |
| `virtuosity-drums-lite` | Virtuosity Drums | 31 MB |
| `osiris-piano-lite` | Osiris Piano (とても静かなグランドピアノ) | 24 MB |
| `vsco-upright-piano-lite` | VSCO 2 CE Upright Piano | 32 MB |
| `shinyguitar-lite` | Shinyguitar (アーチトップ) | 36 MB |
| `meatbass-lite` | Meatbass (ウッドベース。ピチカートとアルコ) | 23 MB |
| `gogodze-phu-vol-ii-lite` | Gogodze Phu Vol II (響きを殺したドラム。シンバルなし) | 14 MB |
| `big-rusty-drums-lite` | Big Rusty Drums (スティック) | 56 MB |

軽量化 (音源ごとの中身は `library-server/README.md`): ベロシティ 2〜5 段、ラウンドロビン 1〜4、ギターとベースは短 3 度おきに間引いて
`pitch_keycenter` と `lokey` / `hikey` で埋める、16 bit の FLAC。間引いた後の `.sfz` は書き直す
(Carve の読み込みは FLAC をそのまま読む)。

packs.json の 1 行の例:

```json
{
  "id": "virtuosity-drums-lite",
  "kind": "sfz",
  "category": "drums",
  "name": "Virtuosity Drums (Lite)",
  "nameEn": "Virtuosity Drums (Lite)",
  "version": "1.0-1",
  "author": "...",
  "homepage": "...",
  "description": "...",
  "licenseSummary": "CC0: no rights reserved.",
  "credit": "...",
  "source": "~/sfz/virtuosity-drums-lite",
  "folder": "Virtuosity Drums Lite",
  "entry": "Virtuosity Drums Lite.sfz",
  "terms": ["LICENSE.txt"]
}
```

一覧は `v2/library.json` (全部) と `v1/library.json` (ボイスバンクと SF2 だけ) の 2 つを書く。
古いアプリは `soundfont` 以外の kind をボイスバンクとして読むので、SFZ のパックが歌い手として
並ばないよう v1 を読ませ続け、このアプリからは v2 を読む。

パックには `category` (`voice` `keys` `guitar` `bass` `drums` `multi` `other`) を付け、
Sound Library のウィンドウは一覧の上にカテゴリのボタン (すべて + 一覧にあるカテゴリ) を出して絞り込む。
軽量版の SFZ は `keys`、`guitar`、`bass`、`drums` のどれか。

## まだないもの

- サンプルはすべてメモリーに float で展開する (ストリーミングなし)。軽量版 3 つで数百 MB
- 読み込みはメッセージスレッドで同期 (SF2 と同じ理由。大きな音源では数秒止まる)
- 曲のバンドル (`SongBundle`) は `.sfz` だけを入れ、サンプルのフォルダーは入れない
- フィルター、LFO、CC によるクロスフェード (`xfin_loccN` など)、`rt_decay`、`<effect>`

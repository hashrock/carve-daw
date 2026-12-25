# UI Playground (carve-playground)

アプリ全体（carve-core・曲・オーディオデバイス）を立ち上げずに、
`src/app` の UI コンポーネントを 1 つずつダミーデータで表示する開発用アプリ。
Storybook と同じく、左のリストで「ストーリー」（コンポーネント）を選ぶと、右に
その「バリエーション」（空・データ多め・選択中…）が表示される。

コマンドラインからストーリーを指定して PNG に書き出して終了できるので、
エージェントが GUI の見た目を確かめる用途にも使える（画面にウィンドウは出ない）。

## 使い方

```sh
./run.sh --playground                                  # ビルドしてウィンドウを開く
./run.sh --playground --story PhonemeBand              # そのストーリーを開いた状態で起動
./run.sh --playground --list                           # ストーリーとバリエーションの一覧
```

ビルド済みのバイナリを直接叩くほうが速い（`run.sh` は毎回 make の依存チェックを挟む）:

```sh
PG=build/carve-playground_artefacts/Release/carve-playground.app/Contents/MacOS/carve-playground
cmake --build build --target carve-playground --parallel 8

$PG --story Knob --variant Values --snapshot knob.png   # 1 枚書いて終了
$PG --snapshot-all shots/                               # 全ストーリー × 全バリエーション + shots/index.html
$PG --snapshot-all shots/ --lang en,ja                  # 英語と日本語の両方（Name.en.png / Name.ja.png）
$PG --story FlipbookEditor --chrome --snapshot pg.png   # 左リストとバーも含めた画面全体
$PG --story SingBar --lang ja --scale 1 --snapshot s.png
```

| 引数 | 意味 |
|---|---|
| `--list` | `Group/Name<TAB>variant \| variant \| ...` を標準出力に出して終了 |
| `--story <名前>` | 開くストーリー。`Name` だけでも `Group/Name` でもよい（大文字小文字は無視） |
| `--variant <名前>` | 開くバリエーション（省略時は先頭） |
| `--snapshot <file.png>` | ウィンドウを開かずに描画して PNG を書き、終了する |
| `--snapshot-all <dir>` | 全ストーリーの全バリエーションを `<dir>/Group-Name-Variant.png` に書き、全部を並べた `<dir>/index.html` も書く（ブラウザで一覧できる） |
| `--chrome` | スナップショットにリスト・バー込みの Playground 全体（1280x800）を写す |
| `--scale <n>` | スナップショットの倍率（既定 2 = Retina 相当） |
| `--lang en\|ja` | `TRANS()` の言語。既定は英語（誰のマシンで撮っても同じ絵になるように）。`CARVE_LANG` も見る。`--snapshot-all` では `en,ja` のように複数指定でき、各バリエーションを言語ごとに `Name.en.png` / `Name.ja.png` として書く |
| `--accent rrggbb` | 設定 > アクセントカラーで選んだ色として使う（既定はアプリのオレンジ）。直書きのオレンジが残っていないか、暗い色や無彩色でも読めるかを見るのに使う |

スナップショットは成功したものを 1 行ずつ `Group/Name<TAB>WxH<TAB>絶対パス` で出す。
ストーリー・バリエーションが見つからない、書き込めないときは終了コード 1。

ウィンドウでは ↑↓ でストーリー、`[` `]` でバリエーションを切り替え、
Cmd+R（Rebuild ボタン）でコンポーネントを作り直す。右上で英語 / 日本語を切り替えられる。

## 設計

```
src/playground/
  Story.h / Story.cpp     登録 API (CARVE_STORY マクロ)、Owning / Gallery / clickAt の補助
  PlaygroundMain.cpp      JUCEApplication、ウィンドウ (リスト + バー + ステージ)、CLI
  stories/*.cpp           ストーリー本体。このフォルダの .cpp は CMake が glob で拾う
```

- **リンクするもの**: JUCE モジュール（`juce_audio_utils` まで。専用の静的ライブラリ
  `carve-playground-juce` に 1 回だけコンパイル）と、ストーリーが表示するコンポーネントの
  `.cpp`（`PianoRollComponent.cpp`, `PlaylistComponent.cpp`, `TransportBar.cpp` など）、それらが
  読むモデル層の数ファイル（`SongModel.cpp`, `Flipbook.cpp`, `Voicebank.cpp` など。carve-tests が
  エンジンなしでコンパイルしているのと同じ範囲）。**carve-core も carve-engine も
  リンクしない。** テンポの換算は本物（`src/sync/SongTempo.cpp`、`TempoSequence.cpp`）をリンクする。
- **速さのための設定**（Playground ターゲットだけ）:
  - JUCE ヘッダをプリコンパイルヘッダにする（`target_precompile_headers`）。1 TU の
    コンパイル時間の大半は JUCE ヘッダのパースだった。
  - Playground 自身のソースは `-O0`。見た目を確認するだけなので最適化は要らない。
    JUCE ライブラリ側は通常どおり `-O3`。
- **ストーリーの登録**: `CARVE_STORY ("Group", "Name") { story.add ("Variant", factory); }`。
  マクロは静的初期化子で関数を登録し、`allStories()` が `main` の後で初めて呼ばれたときに
  組み立ててソートする。ファイルは glob で拾うので CMakeLists.txt の変更は要らない
  （新しいファイルを足したときは `cmake -B build` か、次のビルドで CONFIGURE_DEPENDS が
  再構成する）。
- **ファクトリ**は表示したいサイズに `setSize` 済みのコンポーネントを返す。Stage がそれを
  アプリの背景色（`0xff1e1e22`）の上、16px の余白付きで中央に置き、細い枠線で境界を示す。
  大きければ Viewport でスクロールする。
- **スナップショット**はウィンドウを作らず、Stage（`--chrome` なら Playground 全体）を
  オフスクリーンで作り、150ms メッセージループを回してから（タイマーや非同期の初回
  レイアウトを待つ）`createComponentSnapshot` で PNG にする。待ち時間はバリエーションごとに
  変えられる（`story.add (name, factory, settleMs)`。`juce::ProgressBar` のように値へ
  向かってアニメーションするものは長めに待つ。`stories/Windows.cpp` の BounceProgress）。画面に何も出ないので、
  ユーザーの画面を汚さず、アクセシビリティ権限も要らない。
- **ルック & フィール**はアプリと同じ `CarveLookAndFeel`（`Fonts.h`）。ダーク / ライトの
  テーマはアプリにない（色は各コンポーネントに直書き）ので切り替えも用意していない。
  代わりに言語（英語 / 日本語）を切り替えられる。
- **タッチ（iPad）レイアウト**は `isTouchUi` がコンパイル時定数なので実行時には切り替えられない。
  `-DCARVE_FORCE_TOUCH_UI=ON` で構成したビルドディレクトリでは Playground もタッチ版になる:

  ```sh
  cmake -B build-touch -DCMAKE_BUILD_TYPE=Release -DCARVE_FORCE_TOUCH_UI=ON
  cmake --build build-touch --target carve-playground --parallel 10
  build-touch/carve-playground_artefacts/Release/carve-playground.app/Contents/MacOS/carve-playground --snapshot-all shots-touch/
  ```
- **フェイク tracktion はもうない**。tracktion_engine を使っていたころ（M3 13d、2026-12 まで）は、
  tracktion の型を名前で使うアプリのヘッダを `src/playground/fakes/` の差し替えヘッダで
  コンパイルし、テンポは `FakeTempoMap.cpp`（最初のテンポで一定）で代わりにしていた。
  tracktion がなくなって、どちらも消した。以下の節で「フェイク」と書いてあるのは、その当時の
  分け方の名残り。

### アプリ側の変更（最小限）

最初の導入時:

- `KnobPanel.h` を分割し、tracktion に依存しない部分（`RotaryDial`, `Knob`, `ValueKnob`,
  `PropertyKnob`, `PropertyChoiceBox`, `PropertyToggleButton`, `KnobSection`, `KnobPage`）を
  新しい `Knobs.h` に移した。`KnobPanel.h` は `Knobs.h` + `ParameterKnob`（`te::AutomatableParameter`
  を編集するノブ）だけになり、従来どおり `KnobPanel.h` を include しているファイルは何も変わらない。
- 行ラベルの文字サイズ `EditorRow::rowFontHeight` を `fonts::row`（`Fonts.h`）に移した
  （`Knobs.h` が `ParameterRows.h`＝tracktion を include せずに済むように）。値は同じ。
- `SingBar.h` の include を `KnobPanel.h` → `Knobs.h` に変更（`ParameterKnob` は使っていなかった）。
  これで SingBar も tracktion なしでコンパイルできる。

ストーリーを増やしたときの追加（どちらも挙動は変わらない）:

- `PlaylistComponent.cpp` から使っていない include を 2 つ外した（`DrumPadGrid.h` と
  `visual/VisualRenderer.h`。どちらの宣言も参照していなかった）。これで PlaylistComponent は
  フェイクなしでコンパイルできる。
- `BounceProgressWindow.h` の `Content`（ウィンドウの中身）を `private` から `public` に
  移した。ウィンドウを開かずに中身だけ表示するため。

### Foresight のあるエフェクトのウィンドウ

この先の音にどうかかるかを見せる 4 つのエフェクト (Foresight) は、ウィンドウの中身を丸ごと見られる:
`Effects/Compressor window`、`Bus Compressor window`、`Limiter window`、`EQ window`。
つまみや帯をつかんだ状態、バッジの説明を開いた状態、描き出し中、無音、画面が低くて縮んだ状態がある。曲は作り物、エフェクトはアプリと同じ carve-core のもの。

```sh
$PG --story "EQ window" --variant "Edge held for Q" --lang ja --snapshot eq-q.png
```

## ストーリーの足し方

`src/playground/stories/` に `.cpp` を置く（既存のファイルに足してもよい）:

```cpp
#include "app/ShortcutHelpBar.h"
#include "playground/Story.h"

CARVE_STORY ("Bars", "ShortcutHelpBar")
{
    story.add ("Piano roll", []
    {
        auto bar = std::make_unique<carve::app::ShortcutHelpBar>();
        bar->setEntries ({ { "drag", "draw a note" }, { "Cmd+D", "duplicate" } });
        bar->setSize (900, 24);
        return bar;
    });
}
```

補助:

- `carve::playground::Owning<T>` — コンポーネントが参照するだけで所有しないもの
  （`MidiKeyboardState` など）を一緒に生かしておく入れ物。`holder->owned` に T、
  `setContent()` に本体を渡す（`stories/Bars.cpp` の OnScreenKeyboard）。
- `carve::playground::Gallery` — 小部品を格子状に並べ、下にキャプションを付ける
  （`stories/Controls.cpp` のノブ・アイコン一覧）。
- `carve::playground::clickAt (component, point)` — クリックでしか行けない状態
  （ツール選択など）を作るための疑似クリック（`stories/Flipbook.cpp`）。
- 曲やパターンが要るものは `model::Song::create()` → `addGenerator()` → `addPattern()` で
  その場で作る（`stories/Singer.cpp` の `RollHarness`、`stories/Playlist.cpp`）。UTAU 音源は
  一時フォルダに oto.ini だけ書いて `Voicebank::load` する（録音ファイルは不要。
  `playground/StoryData.h` の `makeBank`、歌詞付きの旋律 `sakura` も同じファイル）。
- ウィンドウ（`DocumentWindow`）は作らず、その中身のコンポーネントを返す（`stories/Windows.cpp`）。
- エンジンの状態を表示するコンポーネントには、表示する値をストーリーが渡す。
  メーターには carve-core と同じ形のピーク (`PeakSource`) を渡す (`stories/EngineViews.cpp` の `peaksOf`)。
- ノブやスライダー行が編集するパラメータ（`plugins::Parameter`）は本物で、
  自分の木だけを持つものを `playground/StandInParameter.h` の `standInParameter` で作る。
- クリックでしか行けない状態（Song モード、クリップの選択）は、ハーネスの `resized()` で
  一度だけ `clickAt` する（`stories/EngineViews.cpp` の TransportHarness）。

コンポーネントが `.cpp` を持つ場合は、CMakeLists.txt の Playground ブロックの
`target_sources` にその `.cpp`（と、リンクエラーになったモデル層のファイル）を足す。

## 載っているストーリー（43 個・215 バリエーション）

| ストーリー | バリエーション |
|---|---|
| Bars/ClipActionBar | Can open / Cannot open |
| Bars/NoteActionBar | Default（ピアノロールのノート操作バー。タッチ版で出る） |
| Bars/OnScreenKeyboard | Middle C / Chord held / Kick (C1) / iPad mini portrait / Phone width / Wide / Top of range |
| Bars/ShortcutHelpBar | Piano roll / Narrow / One entry / Empty / Very narrow / Wide / Long text / Japanese |
| Controls/Buttons | Enabled / Disabled（`app/Palette.h` のボタンの共通ルール: 3 種類、スイッチの入切、チェックボックス・スライダー・ステッパー） |
| Controls/IconButton | 全アイコン × Bordered / Bordered on / Flat / Flat filled when on、With a word、Disabled |
| Controls/Knob | Sizes / Values / Long name / Japanese names |
| Controls/KnobPage | One section / Page / Many sections |
| Controls/ParameterKnob | Small / Large（`standInParameter`） |
| Controls/ParameterSliderRow | Rows / Narrow |
| Effects/Ducker | Classic pump (playing) / Synced 1/4, slow swell / Hardcore: hold, steep / Gentle, springs back / No trigger (passes through)（エフェクト画面の上部: トリガー・`DuckerGraph`・スライダー。パラメータはプラグインと同じ範囲のダミー） |
| Generators/LayoutPage | Drum Synth / Drum Synth, turned / Header controls and bands（配置表 `kernels/plugin/EditorLayout.h` から `app::LayoutPage` が作るパネル。値はストーリーが持つ。[carve-core/docs/web.md](../carve-core/docs/web.md)） |
| Generators/WavetableEditor | Default / Busy（Wavetable シンセのエディタ全体。エンジンの代わりにカーネルの `StandaloneWavetable` を渡す。[kernels.md](kernels.md)） |
| Flipbook/FlipbookColourPicker | Palette colour |
| Flipbook/FlipbookEditor | Empty / Drawn / Many frames and layers / Eraser thick / Pen after a thick eraser / Fill 50% tone / Pen at one pixel / Small window / Below the limit（リサイズ下限未満） / Backdrop checker / black / white / grey 10% / grey 50% / Paper and palette recoloured / Moving a frame / Rectangle selection / Lasso selection / Floating, scaled and moved / Layer and frame duplicated / Panel on the right / Large window |
| Flipbook/FlipbookSizePicker | Pen's size / Thickest |
| Instruments/CompressorPanel | Working / Off / Limiting / Narrow（プラグイン型をストーリーのダミーで渡す） |
| Instruments/DrumPadGrid | Empty kit / Filled / Used by pattern / Pads playing（フェイクのノートモニタ） / Bank B / Long sample names / Narrow / Wide |
| Mixer/FaderStrip | Kinds and states（track / bus / master、mute / solo、0 dB 超え、-inf。FaderLookAndFeel + LevelMeterView をストーリーで組んだ 1 ストリップ） |
| Mixer/LevelMeter | Levels / Horizontal |
| Parts/ActionPad | Pads |
| Parts/CarveLogo | Sizes / Colours |
| Parts/HandleGraph | Envelope / As recorded (hollow) / Extremes / Tiny / Wide（`InstrumentGraphs.h` の `HandleGraph` をストーリーで派生） |
| Parts/PlayModeGlyphs | Off / On / Ramped / Disabled |
| Parts/SampleBrowser | Places and favourites / In a place / No favourites yet / iPad places |
| Singer/PhonemeBand | CV bank / CVVC bank / One note selected / No lyrics / Narrow |
| Singer/PianoRoll | Empty / Melody / Selected / Lyrics and sung pitch / Drum rows / Selected drums / Narrow / Wide |
| Singer/SingBar | Nothing selected / One note / Several differing / Squeezed / Narrow |
| Song/ClipPropertiesPanel | Nothing selected / Pattern clip / Four pattern clips / Audio clip / Missing audio file / Picture clip / Pattern and audio / Short |
| Song/GeneratorWindow | Split / Split, short window / Split, divider dragged up / Split, instrument closed / Inst tab / Pianoroll tab / No roll (audio track)（Generator ウィンドウの枠: `GeneratorTabBar` と `InstrumentRollSplit`。楽器はノブのダミー、下は `PianoRollContent`。Split は設定 > Generator ウィンドウをオンにした状態でタブ行がない。short window と dragged up は楽器が縮まずにスクロールする状態） |
| Song/Phone | Playlist / Piano Roll / Details / Empty song / Pattern mode / Lyrics panel / Small phone, Lyrics panel / Pattern length / Small phone, Playlist / Small phone, Piano Roll（iPhone のメインウィンドウ: `PhoneLayout`。タッチ版の `build-touch` で見る） |
| Song/PianoRollWindow | Synth / Empty pattern / Drum kit / UTAU singer / Break slicer (play modes) / Electric bass (techniques) / Small window / Large window / Notes selected (copy) / Pasted at the playhead（`PianoRollContent` 全体: ツールバー、歌詞バー、SingBar、プレイモード / 奏法バー、ルーラー、ベロシティレーン、ショートカットバー） |
| Song/Playlist | Empty song / Generators, no clips / Arrangement / Clip selected / Mute and solo / Row dragged by its name（行ラベルを持って 3 行目の下まで運んでいる途中: 落ちる位置の線と持ち上げたラベル） / Row dropped（離した後: 1 行目が 3 行目の下へ） / Clip hovered（ポインタが乗ったクリップだけシェブロンとグリップが出る） / Corner tapped（タッチ版: 選択していないクリップの右上をタップすると選択になる） / Tempo, metre and loop / Pattern mode (rack) / Pattern mode, row tapped / Many generators / Long names / Japanese names / Narrow / Wide |
| Song/TransportBar | Stopped (Pattern mode) / Song mode / Playing, loop, meter / Clipping / Reference soloed / Recording / No MIDI input / Unsaved, long name / Japanese name / Browser shown / iPad portrait / Narrow (strip folds) / Wide |
| Video/VideoView | Flipbook on clear paper over a backdrop（上の行が手前、透明部分から下の行が見える） / Backdrop row moved to the top（背景の行を上へ動かすと全面を覆う） / Flipbook on white paper over a backdrop（白い紙の Flipbook は下を全部隠す） |
| Windows/About | Default / With sound credits / Long version |
| Windows/BounceProgress | Starting / Halfway / Long name |
| Windows/MissingMedia | One file / Several / Many (scrolls) |
| Windows/Notices | Third-party notices |
| Windows/PhoneAlerts | Unsaved changes / Save song / Two buttons（iPhone の幅でのダイアログ。タッチ版の `build-touch` で見る） |
| Windows/QuickVideo | First time / Picture and character / Across / Again / iPhone / Smallest iPhone（簡易動画作成。`CARVE_PORTRAIT_FILE`・`CARVE_PICTURE_FILE` で本物を映せる） |
| Windows/PortraitSettings | Window / iPhone / Smallest iPhone / iPad / Pictures (YMM4)（立ち絵の表情とクレジット。絵はファジングの種。`CARVE_PORTRAIT_FILE=<zip か psd>` で本物を映せる） |
| Windows/SettingsLanguage | Same as System / English / Japanese / English, no restart / Japanese, no restart（設定画面の言語の欄。再起動の案内は --lang と選択が違うときに出る） |
| Windows/SettingsPages | General / Editing / General, iPad mini sideways / Editing, iPad mini sideways（タブと 2 ページ。音の出ないデバイスを使う。MIDI 入力の欄にはこの Mac のものが出る。iPad mini の横向きでは「一般」がスクロールする） |
| Windows/SettingsGeneratorWindow | Tabs (off) / Split (on)（設定画面の言語の欄と、その下のアクセントカラー・Generator ウィンドウの欄。`AccentSettings`、`GeneratorWindowSettings`。色を選ぶと Playground 全体の色が変わる） |
| Windows/SoundLibrary | Two installed / Nothing installed / Selected (installed) / Offline / Empty list（一時フォルダに library.json と pack.json を置く。ネットワークには出ない） |

「日本語 UI」は `--lang ja`（ウィンドウでは右上）で全ストーリーに効くので、バリエーションに
しているのは名前やデータ側の日本語（Japanese names など）だけ。「タッチ UI」は
`CARVE_FORCE_TOUCH_UI` のビルドで全ストーリーがタッチ版になる（上の「設計」）。

確認: macOS で `--snapshot-all --lang en,ja` と、タッチ版ビルドの `--snapshot-all` を撮って
目視した（CompressorPanel は後から足したので英語版だけ）。見つかった表示の問題は dfdde4a で直した。

## 分類表（src/app）

「単体」= エンジンも曲も要らない。「軽スタブ」= エンジンは要らないが、モデル
（`SongModel` は `juce::ValueTree` なのでその場で作れる）や小さな入れ物が要る。
「フェイク」= ヘッダが tracktion を名前で使っていて、当時は `src/playground/fakes` の差し替えで
コンパイルしていた（いまはそのままコンパイルできる）。「残り」= まだ載っていない。
「残り」の表の「依存しているもの」は tracktion があったころの調べで、`te::` の型は
いまは carve-core（`LiveSync`、`ModelInstances`）や `plugins::Parameter` に置き換わっている。

### 単体で表示できる — すべて載せた

| コンポーネント | 備考 |
|---|---|
| `IconButton.h`, `Knobs.h`, `FlipbookEditor.h`, `ShortcutHelpBar.h`, `OnScreenKeyboard.h` | 載せた（`FlipbookEditor` は `app/FlipbookEditor.cpp` もコンパイルする） |
| `ActionBar.h`（`ClipActionBar`, `ActionPad`, `LatchedKeyButtons`） | ClipActionBar と ActionPad を載せた。`LatchedKeyButtons` はタッチ版でだけ見えるボタン 1 つで、ツールバーの中（タッチ版の Playlist / PianoRollWindow）に出る |
| `CarveLogo.h` | 載せた（Parts/CarveLogo） |
| `LegalNotices.h`（`AboutContent`, `NoticesContent`） | 載せた。ウィンドウではなく中身を表示する |
| `BounceProgressWindow.h` | 載せた（`Content` を public に） |
| `LanguageSettings.h` | 載せた（Windows/SettingsLanguage。設定画面の背景と幅で包んでいる） |
| `GeneratorWindowSettings.h`、`AccentSettings.h` | 載せた（Windows/SettingsGeneratorWindow） |
| `InstrumentGraphs.h`（`HandleGraph`） | 載せた。ストーリーで封筒形の派生を作っている |
| `PlayModeGlyphs.h`（`GlyphButton`, `drawGlyph`） | 載せた |
| `LongPress.h`, `TouchUi.h`, `RecentMediaList.h`, `TimelineView.h`, `NoteLanes.h`, `TimeSigSupport.h` | 表示部品ではない（ヘルパ・定数・モデルの読み書き）。NoteLanes はベロシティレーンと SingBar、TimeSigSupport はロールとクリップパネルの中で使われていて、そこで見える |

### 少しのスタブで表示できる — すべて載せた

| コンポーネント | 要るもの |
|---|---|
| `PianoRollComponent`（`PianoRollRuler`, `PianoRollVelocityLane` 込み） | `Song`/`Pattern` をその場で作る |
| `PhonemeBand`, `SingBar.h` | 一時フォルダの oto.ini から読んだ `Voicebank`、`Shown` 構造体 |
| `PlaylistComponent` | `Song` をその場で作る。`.cpp` の未使用 include を外した |
| `MissingMediaWindow`（`MissingMediaComponent`） | 存在しないファイルを指すサウンドを持つ `Song`、`SandboxAccess.mm` |
| `SoundLibraryWindow`（`SoundLibraryComponent`） | 一時フォルダをルートにした `SoundLibrary`、`file://` の library.json |

### フェイクで表示できる — 載せた

| コンポーネント | フェイクで代わりにしたもの |
|---|---|
| `PianoRollWindow.h`（`PianoRollContent` と、その中の `QuantisePanel` / `LyricsPanel` / `LyricsBar` / `PlayModeBar` / `TechniqueBar` / `NoteActionBar`） | なし（設定ファイルの置き場所は `AppSettings`。Playground では一時フォルダー） |
| `SampleBrowser`（Parts/SampleBrowser） | 試聴を鳴らす `AudioDeviceManager`（ストーリーが作る、デバイスを開かないもの）。設定ファイルの置き場所は `AppSettings`（Playground では一時フォルダー）、読める形式は `model::AudioFormats`。場所とフォルダーはストーリーが一時フォルダーに作る |
| `TransportBar`（`LogoButton`, `NumberDisplay`, `PlayModeSwitch` 込み） | 再生エンジン（`OtherTransport`、止まったまま）、メーターのピーク |
| `LevelMeterView`, `FaderLookAndFeel` | なし（ピークはストーリーが渡す。テーパーは `FaderTaper.h`） |
| `KnobPanel.h`（`ParameterKnob`）、`ParameterRows.h`（`ParameterSliderRow`） | なし（`plugins::Parameter` はエンジンなし） |
| `DrumPadGrid` | なし（パッドの光は `NoteMonitorKernel::Shared` の打鍵数。ストーリーが増やす） |
| `ClipPropertiesPanel`, `VisualClipPanel`, `VideoView` | なし（`visual/VisualRenderer.h` は `sync::Audition` を自分で前方宣言するので、エンジンなしで読める） |
| `InstrumentFxPanels.h` の `CompressorPanel<Plugin>` | プラグイン型がテンプレート引数なので、ストーリーのダミー型（パラメータ 6 個と数メソッド）を渡す |

### 残り（未掲載）と、載せるには

効果の大きい順。どれも Playground の方針（carve-core をリンクしない、再ビルド数秒）のまま
載せられる見込みで、必要なアプリ側の変更は機械的な分割にとどまる。

| コンポーネント | 依存しているもの | 載せるには |
|---|---|---|
| 楽器エディタ（`AcousticDrums` / `BassModel` / `DrumSynth` / `ElectricBass` / `GabberKick` / `Piano` / `Slate` / `SoundFont` / `Break` / `Utau` / `VocalModel`） | 各 `plugins::*Plugin`（`te::Plugin` 派生。DSP 本体ごと）の `getParam (P::xxx)`・`state`・`getParamInfo`、`PresetBar`（`PresetManager.cpp` が `te::Engine` / `te::ExternalPlugin` を使う） | (1) 各プラグインヘッダから **パラメータの enum と `ParamInfo` 表だけ**を `plugins/XxxParams.h`（tracktion なし）に機械的に切り出す。(2) エディタは `XxxPlugin&` の代わりに、`getParam (Param)` と `state` を持つ型をテンプレート引数か小さな基底で受ける（CompressorPanel と同じ形）。(3) Playground ではフェイクの `AutomatableParameter` を enum の数だけ並べたダミープラグインを渡し、`PresetBar` は `PresetManager.cpp` の代わりに何もしない実装を Playground 側でリンクする。エディタのヘッダ → .cpp 分割は済んでいるので、(1)(2) はそれと衝突しない。プラグインのヘッダを丸ごとフェイクにする手もあるが、enum の複製が本物とずれても気づけないので勧めない |
| `InstrumentFxPanels.h` の `BassAmpPanel<Plugin>` | ElectricBassPlugin のアンプのパラメータと設定 | CompressorPanel と同じく、ダミー型をストーリーに書けばアプリ側の変更なしで載る見込み（未検証。アンプのパラメータと設定を返すメンバが要る） |
| `MixerComponent`, `MixerWindow` | `te::Edit` を直接たどる（トラック、プラグイン、`te::CompressorPlugin`、`EditItemID`）。`MixerComponent.cpp` で 30 か所ほど | ストリップ 1 本分の表示（フェーダー・パン・メーター・M/S）は FaderStrip のとおり部品だけで組める。ミキサー全体は、ストリップ一覧を `model::Song` + 「トラック ID → メーター / プラグイン名」を返す小さなインターフェイスから作るよう `MixerComponent` を分ける必要がある（表示と `te::Edit` 操作の分離。作業量: 大） |
| `EffectGraphs`, `EffectParameterWindow`, `EffectSlotList` | `te::Plugin`, `te::EqualiserPlugin`, `te::Engine`（プラグイン一覧） | Ducker の画面（`DuckerGraph` とスライダー）は Effects/Ducker に載せた。ほかのグラフは CompressorPanel と同じく曲線計算に要る値だけを持つ型で受ければ載る。スロット一覧は `te::Engine` をプラグイン名一覧の供給関数に |
| `GeneratorWindow.h` | `te::Engine`、各プラグイン（楽器エディタを中に持つ）、`GeneratorController` | 枠（タブ行と Split）は Song/GeneratorWindow に、中のピアノロール（PianoRollContent）は Song/PianoRollWindow に載せた。楽器のところはノブのダミー。本物の楽器エディタは上の楽器エディタが載ってから |
| `VideoWindow.h` の `VideoWindow` | `te::Edit` の再生位置 | 中身の `VideoView` は Video/VideoView に載せた。残るのはウィンドウの枠だけ（他のウィンドウと同じく作らない） |
| `PluginWindows`, `PresetManager`, `ExportComponent`, `AnalyzerWindow`, `GeneratorController`, `MidiInputController`, `MainComponent` | `te::Engine` / `te::Edit` そのもの（デバイス、プラグインスキャン、レンダリング） | 実質エンジンが要る。表示だけなら子コンポーネントを上のように切り出して載せる |

Wavetable はこの案 (1)(2) で載った: パラメータ表と状態の形は `src/kernels/wavetable/WavetableParams.h`、
エディタは `app::WavetableControls`（小さな基底）だけを見て、本番では `WavetablePluginControls`、
Playground では `StandaloneWavetable` がそれを実装する。フェイクの
`AutomatableParameter` は使っていない（ノブは `KnobParameter` / `NormalisedKnob`）。ほかの楽器も
同じ形で移せる。型の決まりは [kernels.md](kernels.md)。

## ビルド時間

M2 Pro（10 コア）、Release 構成の `build/`。**ccache を無効にして**（`CCACHE_DISABLE=1`）、
対象ファイルの末尾にコメント行を足してから `cmake --build build --target <t> --parallel 8` を
回した壁時計時間（make の依存チェックとリンクを含む）。

ストーリーを 10 個から 29 個に増やした後の数字。「前」は同じマシン・同じ時間帯に、
増やす前のコミット（4960594）を別 worktree に置いて交互に測った値（他のビルドが走っていて
ばらつくので、2〜3 回の小さい方）。

| 変更したファイル | 前 | 後 | carve（参考） |
|---|---|---|---|
| `src/app/PianoRollComponent.h` | 1.8 秒（3 TU） | **2.6 秒**（4 TU） | 14.5 秒（3 TU） |
| `src/app/PhonemeBand.cpp` | 1.6 秒（1 TU） | **1.9 秒**（1 TU） | 6.0 秒（1 TU） |
| `src/app/FlipbookEditor.h` | 1.5 秒（1 TU） | **1.8 秒**（1 TU） | 13.5 秒（3 TU） |
| `src/app/Knobs.h` | 1.7 秒（2 TU） | **2.9 秒**（6 TU） | 14.4 秒（5 TU） |
| `src/app/IconButton.h` | 1.7 秒（3 TU） | **2.5 秒**（7 TU） | — |
| ストーリー 1 ファイル（Bars.cpp） | 1.5 秒（1 TU） | **1.8 秒**（1 TU） | — |
| `src/app/TransportBar.h` | — | **2.6 秒**（2 TU） | — |
| `src/app/PlaylistComponent.h` | — | **2.0 秒**（2 TU） | — |
| `src/playground/stories/EngineViews.cpp` | — | **2.5 秒**（1 TU） | — |
| フェイク `tracktion_engine.h` | — | **2.8 秒**（5 TU） | — |

- 1 TU だけ作り直すときの増分は 0.2〜0.3 秒（依存チェックの対象が増えた分 +0.1 秒と、
  リンクする .o が増えた分）。リンクだけなら前後とも約 1.0 秒（バイナリ 15 MB → 20 MB）、
  何も変えていないときは 0.7 → 0.8 秒。
- `Knobs.h` / `IconButton.h` は使うストーリーが増えたので、作り直す TU が 6〜8 個になった。
  並列なので秒数は TU 数ほどは増えないが、負荷の高いときは 4〜6 秒まで伸びた。
  carve の同じ変更（14 秒台）よりはまだずっと速い。
- PCH と `-O0` を入れる前は同じ計測で 4.6〜11.4 秒（JUCE ヘッダのパースが大半）だった。
- Playground のコールドビルド（`carve-playground-juce` の JUCE モジュール込み）は
  ccache なしで 36 秒、ccache が温まっていれば 8 秒（増やす前の値）。
- `--story X --snapshot` は起動から PNG まで約 0.3〜0.5 秒。`--snapshot-all` は 144 枚で約 42 秒
  （1 枚ごとに 150ms 以上待つのと PNG 書き出し）、`--lang en,ja` ならその倍。
- ccache と PCH: 別の worktree で作られた PCH が ccache から返る問題は 52fa6ad で直した
  （[DEVELOPMENT.md](DEVELOPMENT.md) の ccache の段落）。

## スナップショットで問題に見えるが意図どおりのもの

TransportBar は幅 600 以下でマスターメーターを隠す（意図的な分岐）。
Playlist とピアノロールのグリッドは曲 / パターンの終わりで止まる。Flipbook の Below the limit が
重なるのはリサイズ下限（720×560）未満だから。ParameterSliderRow を幅 200 にするとスライダーが潰れる。

## 注意

- CI は `--target carve` などターゲットを明示してビルドしているので、Playground は CI では
  ビルドされない。`src/app` のコンポーネントの API を変えたら `cmake --build build
  --target carve-playground` も通すこと（壊れたストーリーは直すか消す）。
- 既定で有効（`-DCARVE_BUILD_PLAYGROUND=OFF` で外せる）。iOS 構成では作らない。
- ストーリーがアプリ側のレイアウト定数に依存している箇所がある（Flipbook のトーン行の
  位置、Playlist の Clip selected でクリックするクリップの位置、TransportBar の
  PlayModeSwitch の位置）。レイアウトが変わったらストーリー側も直す。
- Linux (GCC) と macOS でビルドを確認した。Windows でも同じ CMake でビルドできる作りだが、未確認。
  Linux の `--snapshot` は X ディスプレイ（または Xvfb）が要る。

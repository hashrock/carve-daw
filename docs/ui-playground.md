# UI Playground (carve-playground)

アプリ全体（tracktion エンジン・曲・オーディオデバイス）を立ち上げずに、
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
cmake --build build --target carve-playground --parallel

$PG --story Knob --variant Values --snapshot knob.png   # 1 枚書いて終了
$PG --snapshot-all shots/                               # 全ストーリー × 全バリエーション
$PG --story FlipbookEditor --chrome --snapshot pg.png   # 左リストとバーも含めた画面全体
$PG --story SingBar --lang ja --scale 1 --snapshot s.png
```

| 引数 | 意味 |
|---|---|
| `--list` | `Group/Name<TAB>variant \| variant \| ...` を標準出力に出して終了 |
| `--story <名前>` | 開くストーリー。`Name` だけでも `Group/Name` でもよい（大文字小文字は無視） |
| `--variant <名前>` | 開くバリエーション（省略時は先頭） |
| `--snapshot <file.png>` | ウィンドウを開かずに描画して PNG を書き、終了する |
| `--snapshot-all <dir>` | 全ストーリーの全バリエーションを `<dir>/Group-Name-Variant.png` に書く |
| `--chrome` | スナップショットにリスト・バー込みの Playground 全体（1280x800）を写す |
| `--scale <n>` | スナップショットの倍率（既定 2 = Retina 相当） |
| `--lang en\|ja` | `TRANS()` の言語。既定は英語（誰のマシンで撮っても同じ絵になるように）。`CARVE_LANG` も見る |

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
  `.cpp`（`PianoRollComponent.cpp`, `PhonemeBand.cpp`）、それらが読むモデル層の数ファイル
  （`SongModel.cpp`, `Flipbook.cpp`, `Voicebank.cpp` など。carve-tests がエンジンなしで
  コンパイルしているのと同じ範囲）。**tracktion も carve-core / carve-engine もリンクしない。**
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
  レイアウトを待つ）`createComponentSnapshot` で PNG にする。画面に何も出ないので、
  ユーザーの画面を汚さず、アクセシビリティ権限も要らない。
- **ルック & フィール**はアプリと同じ `CarveLookAndFeel`（`Fonts.h`）。ダーク / ライトの
  テーマはアプリにない（色は各コンポーネントに直書き）ので切り替えも用意していない。
  代わりに言語（英語 / 日本語）を切り替えられる。
- **タッチ（iPad）レイアウト**は `isTouchUi` がコンパイル時定数なので実行時には切り替えられない。
  `-DCARVE_FORCE_TOUCH_UI=ON` で構成したビルドディレクトリでは Playground もタッチ版になる。

### アプリ側の変更（最小限）

- `KnobPanel.h` を分割し、tracktion に依存しない部分（`RotaryDial`, `Knob`, `ValueKnob`,
  `PropertyKnob`, `PropertyChoiceBox`, `PropertyToggleButton`, `KnobSection`, `KnobPage`）を
  新しい `Knobs.h` に移した。`KnobPanel.h` は `Knobs.h` + `ParameterKnob`（`te::AutomatableParameter`
  を編集するノブ）だけになり、従来どおり `KnobPanel.h` を include しているファイルは何も変わらない。
- 行ラベルの文字サイズ `EditorRow::rowFontHeight` を `fonts::row`（`Fonts.h`）に移した
  （`Knobs.h` が `ParameterRows.h`＝tracktion を include せずに済むように）。値は同じ。
- `SingBar.h` の include を `KnobPanel.h` → `Knobs.h` に変更（`ParameterKnob` は使っていなかった）。
  これで SingBar も tracktion なしでコンパイルできる。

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
  その場で作る（`stories/Singer.cpp` の `RollHarness`）。UTAU 音源は一時フォルダに
  oto.ini だけ書いて `Voicebank::load` する（録音ファイルは不要）。

コンポーネントが `.cpp` を持つ場合は、CMakeLists.txt の Playground ブロックの
`target_sources` にその `.cpp`（と、リンクエラーになったモデル層のファイル）を足す。

## 最初に載せたストーリー（10 個・40 バリエーション）

| ストーリー | バリエーション |
|---|---|
| Controls/Knob | Sizes / Values（最小・中・最大・バイポーラ） / Long name |
| Controls/KnobPage | One section / Page（4OSC 風のセクション 4 つ） |
| Controls/IconButton | 全 42 アイコン × Bordered / Bordered on / Flat / Flat filled when on、With a word、Disabled |
| Flipbook/FlipbookEditor | Empty / Drawn（6 フレーム 2 レイヤー、4 種のトーン） / Many frames and layers（40 フレーム 8 レイヤー、1 枚非表示） / Eraser thick / Fill stripes tone（ツールとトーンの選択状態） / Small window |
| Singer/PianoRoll | Empty / Melody / Selected / Lyrics and sung pitch / Drum rows |
| Singer/PhonemeBand | CV bank / CVVC bank / One note selected / No lyrics |
| Singer/SingBar | Nothing selected / One note / Several differing / Squeezed |
| Bars/ShortcutHelpBar | Piano roll / Narrow / One entry / Empty |
| Bars/ClipActionBar | Can open / Cannot open |
| Bars/OnScreenKeyboard | Middle C / Chord held / Kick (C1) / iPad mini portrait |

macOS（M2 Pro）で `--snapshot-all` を撮り、全 40 枚を目視で確認した（ノブの弧と目盛り、
アイコン、Flipbook のツール・トーン選択枠とレイヤーの目のアイコン、ピアノロールの歌詞と
歌唱ピッチ線、PhonemeBand の CV/VC の段、SingBar の値表示、日本語 UI）。

## 分類表（src/app）

「単体」= tracktion も曲も要らない。「軽スタブ」= エンジンは要らないが、モデル
（`SongModel` は `juce::ValueTree` なのでその場で作れる）や小さな入れ物が要る。
「難」= ヘッダが tracktion を include しているか、`te::Plugin` / `te::Engine` などの
実体を受け取る。

### 単体で表示できる

| コンポーネント | 備考 |
|---|---|
| `IconButton.h`（`IconButton`, `icons::make`） | **載せた** |
| `Knobs.h`（ノブ一式、`KnobSection`, `KnobPage`） | **載せた**（今回 `KnobPanel.h` から分離） |
| `FlipbookEditor.h` | **載せた**。`visual/Flipbook.cpp` と `app/FlipbookEditor.cpp` をコンパイルするだけ |
| `ShortcutHelpBar.h` | **載せた** |
| `ActionBar.h`（`ClipActionBar`, `ActionPad`, `LatchedKeyButtons`） | **載せた**（ClipActionBar） |
| `OnScreenKeyboard.h` | **載せた**。`juce::MidiKeyboardState` を持たせるだけ |
| `CarveLogo.h`, `LegalNotices.h`, `BounceProgressWindow.h` | 未。ウィンドウ / ロゴ。そのまま載る |
| `InstrumentGraphs.h`（`HandleGraph` ほか） | 未。`HandleGraph` は抽象なのでストーリー側で派生が要る |
| `LongPress.h`, `TouchUi.h`, `RecentMediaList.h` | 部品・ヘルパ。単独で見せるものではない |

### 少しのスタブで表示できる

| コンポーネント | 要るもの |
|---|---|
| `PianoRollComponent` | **載せた**。`Song`/`Pattern` をその場で作る（モデル層 .cpp をリンク） |
| `PhonemeBand` | **載せた**。ロール + 一時フォルダの oto.ini から読んだ `Voicebank` |
| `SingBar.h` | **載せた**。`Shown` 構造体を渡すだけ（`Knobs.h` へ include を変更済み） |
| `NoteLanes.h`, `PlayModeGlyphs.h`, `TimeSigSupport.h` | 未。モデルの値だけで描ける |
| `MissingMediaWindow` | 未。`Song` と `SandboxAccess.mm`（Foundation のみ）をリンク |
| `SoundLibraryWindow` | 未。`SoundLibrary.cpp` + `SoundLibraryApple.mm`。ダウンロードは起動しない状態で表示可能 |

### 難しい（tracktion に依存）とスタブ案

| コンポーネント | 依存しているもの | 載せるには |
|---|---|---|
| `PianoRollWindow.h`（ルーラー・ベロシティレーン・プレイモードバー・歌詞バー） | `PianoRollContent (te::Engine&, ...)` と設定ファイル作成でのみ `te::Engine` を使う | ルーラーとレーン（`PianoRollRuler`, `PianoRollVelocityLane`）を別ヘッダに出せばそのまま載る。ウィンドウ全体は `te::Engine` を設定の `PropertiesFile` 供給関数に置き換えれば載る |
| `PlaylistComponent` | ヘッダは tracktion なし。`.cpp` が `DrumPadGrid.h`（`NoteMonitorPlugin`）と `visual/VisualRenderer.h`（`sync/EditSync.h` の `sync::Audition*` の宣言だけ）を include | `VisualRenderer.h` で `sync::Audition` を前方宣言にし、DrumPadGrid のノートモニタを `std::function` 等に抽象化すれば軽スタブに落ちる |
| `ClipPropertiesPanel`, `VisualClipPanel`, `VideoWindow` | `visual/VisualRenderer.h` 経由で `sync/EditSync.h` | 上と同じ（`sync::Audition` の前方宣言） |
| `DrumPadGrid` | `plugins::NoteMonitorPlugin`（鳴ったパッドを光らせる） | 「最近鳴ったノート」を返すインターフェイスに置き換え、Playground ではダミーを渡す |
| `TransportBar` | `te::Edit`（再生位置・ループ範囲）, `LevelMeterView`（`te::LevelMeasurer`） | 再生位置・ループ・メーター値を供給する小さなインターフェイスに分離 |
| `LevelMeterView`, `FaderLookAndFeel` | `te::LevelMeasurer`、`te::decibelsToVolumeFaderPosition`（関数 1 つ） | メーターは値供給関数に、フェーダーは変換関数を自前の数式に置けば単体化 |
| 楽器エディタ（`AcousticDrums` / `BassModel` / `DrumModel` / `DrumSynth` / `ElectricBass` / `GabberKick` / `Piano` / `Wavetable` / `Slate` / `SoundFont` / `Break` / `Utau` / `VocalModel`） | 各 `plugins::*Plugin`（`te::Plugin` 派生）を受け取り、`ParameterKnob`（`te::AutomatableParameter`）でつまみを作る | 状態（`juce::ValueTree`）とパラメータ一覧を渡す薄いインターフェイスを挟む。描画だけのグラフ部分（`InstrumentGraphs.h` の派生）は先に切り出せる。`PropertyKnob` / `ValueKnob` だけで組める画面は今でも Knobs.h で再現できる |
| `InstrumentFxPanels.h` | `plugins/InstrumentFx.h` 自体は tracktion なしだが `ParameterKnob` を使う | 楽器エディタと同じ |
| `EffectGraphs`, `EffectParameterWindow`, `EffectSlotList`, `MixerComponent`, `MixerWindow` | `te::Plugin`, `te::EqualiserPlugin`, `te::Engine`（プラグイン一覧） | グラフは曲線計算をプラグインから分ければ単体化。スロット一覧は `te::Engine` をプラグイン名一覧の供給関数に |
| `SampleBrowser`, `SettingsComponent`, `PluginWindows`, `PresetManager`, `ExportComponent`, `AnalyzerWindow`, `GeneratorWindow`, `GeneratorController`, `MidiInputController`, `MainComponent` | `te::Engine` / `te::Edit` そのもの（デバイス・プラグインスキャン・レンダリング） | 実質エンジンが要る。表示だけなら `carve-core` をリンクした別ターゲット（重い）にするか、個々の子コンポーネントを上のように切り出して載せる |

## ビルド時間

M2 Pro（10 コア）、Release 構成の `build/`。**ccache を無効にして**（`CCACHE_DISABLE=1`）、
対象ファイルの末尾にコメント行を足してから `cmake --build build --target <t> --parallel` を
回した壁時計時間（make の依存チェックとリンクを含む）。

| 変更したファイル | carve-playground | carve（参考） |
|---|---|---|
| `src/app/PianoRollComponent.h` | **1.8 秒**（3 TU） | 14.5 秒（3 TU） |
| `src/app/PhonemeBand.cpp` | **1.4 秒**（1 TU） | 6.0 秒（1 TU） |
| `src/app/FlipbookEditor.h` | **1.6 秒**（1 TU） | 13.5 秒（3 TU） |
| `src/app/Knobs.h` | **1.6 秒**（2 TU） | 14.4 秒（5 TU） |
| `src/app/IconButton.h` | **1.6 秒**（3 TU） | — |
| ストーリー 1 ファイル | **1.4 秒**（1 TU） | — |

- 何も変えていないときのビルド（依存チェックだけ）は約 1.0 秒、バイナリを消してリンクだけさせると約 1.2 秒。
- PCH と `-O0` を入れる前は同じ計測で 4.6〜11.4 秒（JUCE ヘッダのパースが大半）だった。
- Playground のコールドビルド（`carve-playground-juce` の JUCE モジュール込み）は
  ccache なしで 36 秒、ccache が温まっていれば 8 秒。
- carve は再ビルドの後にアプリを起動し、曲を開いて目的の画面まで操作する時間が
  さらに乗る。Playground は `--story X --snapshot` で起動から PNG まで約 0.5 秒
  （`--snapshot-all` の 40 枚で約 18 秒。1 枚ごとに 150ms 待つのと、2 倍の PNG 書き出し）。

## 注意

- CI は `--target carve` などターゲットを明示してビルドしているので、Playground は CI では
  ビルドされない。`src/app` のコンポーネントの API を変えたら `cmake --build build
  --target carve-playground` も通すこと（壊れたストーリーは直すか消す）。
- 既定で有効（`-DCARVE_BUILD_PLAYGROUND=OFF` で外せる）。iOS 構成では作らない。
- ストーリーがアプリ側のレイアウト定数に依存している箇所がある（Flipbook のトーン行の
  位置）。レイアウトが変わったらストーリー側も直す。
- Linux / Windows でも同じ CMake でビルドできる作りだが、確認したのは macOS のみ。
  Linux の `--snapshot` は X ディスプレイ（または Xvfb）が要る。

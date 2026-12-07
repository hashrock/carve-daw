# カーネル: ジェネレーターをエンジンなしで開発する

ジェネレーターの「音・状態の形・MIDI の受け方」を tracktion からも GUI からも切り離して
`src/kernels/<名前>/` に置き、エンジンを含まない開発用ツール (`src/devhost/`) で
単体で鳴らす・書き出す・エディタを動かせるようにしたもの。いまは **Wavetable** が移っている。

目的はイテレーションの速さ。エンジンを含むアプリは、カーネルのヘッダを 1 行変えると
15 ファイルが再コンパイルされて 12 秒かかる。CLI なら 4 秒弱で、起動して音を聴くまで含めても数秒で済む。
ビルド済みの `build/` がなくても、CLI だけなら tracktion を 1 行もコンパイルせずに作れる。

## 構成

```
src/kernels/wavetable/          エンジンなし・GUI なし (carve-kernels)
  WavetableDsp.h/.cpp             シンセ本体 (テーブル、オシレーター、フィルター、エンベロープ、LFO、マトリクス)
  WavetableParams.h/.cpp          状態の形: パラメータ表 (id・範囲・既定値・値の文字列)、選択肢の
                                  プロパティ、ValueTree → Settings、テーブルの読み込みと取り込み
  WavetableEngine.h/.cpp          MIDI → 音 (サステインペダル、ピッチベンド、モジュレーション)、
                                  テーブルのスレッド間受け渡し (TableExchange)

src/plugins/WavetablePlugin       上を te::Plugin に包むだけ (パラメータを AutomatableParameter に、
                                  選択肢を CachedValue に)
src/app/WavetableControls.h       エディタが話す相手 (小さな基底)。エンジンを知らない
src/app/WavetablePluginControls.h  その本番実装: 曲の中のプラグイン
src/app/WavetableEditor           WavetableControls だけを見る。tracktion を include しない

src/devhost/StandaloneWavetable   その単体実装: ValueTree の状態 + カーネル。オーディオスレッドへは
                                  SpinLock で渡す
src/devhost/WavetableHostMain     carve-wavetable-host (鳴るウィンドウ)
src/devhost/WavetableRenderMain   carve-wavetable-render (WAV に書き出す CLI)
src/playground/stories/Wavetable  Playground のストーリー
```

状態の XML はどこでも同じ形 (`<PLUGIN type="carveWavetable" aPos="..." ...>`)。
曲の中のプラグインの要素、ファクトリープリセット、ホストの Save、CLI の `--state` が
そのまま行き来する。

## ツール

```sh
# CLI: 状態と音符から WAV。ピーク・RMS・実時間の何倍で書けたかを出し、無音か NaN なら終了コード 1
cmake --build build --target carve-wavetable-render --parallel 10
./build/carve-wavetable-render -o out.wav                                   # 既定のフレーズ (和音 + 旋律)
./build/carve-wavetable-render --set filterType=2 --set cutoff=600 --set aVoices=7 --note 45:0:1.5 -o bass.wav
./build/carve-wavetable-render --state sound.xml --midi phrase.mid -o out.wav
./build/carve-wavetable-render --list-params      # パラメータの id・範囲・既定値
./build/carve-wavetable-render --list-tables      # ファクトリーテーブルの番号

# 単体ホスト: エディタ + オーディオデバイス + 画面の鍵盤 / MIDI キーボード。Load / Save で状態の XML
cmake --build build --target carve-wavetable-host --parallel 10
open build/carve-wavetable-host_artefacts/Release/carve-wavetable-host.app

# Playground: エディタの見た目だけ (音は出ない)
$PG --story WavetableEditor --variant Busy --snapshot wt.png
```

`--set` は `--list-params` の id (単位はそのパラメータのもの: `cutoff=800` は Hz) か、
選択肢のプロパティ名 (`filterType`、`aTable`、`aVoices`、`m1Src` など、`WavetableParams.h` の `ids`)。

## 境界の守り方

- **CMake**: `carve-kernels` のインクルードパスは `src/kernels` と JUCE のモジュール
  (`carve-kernel-juce` から借りる: core / audio_basics / audio_formats / data_structures / dsp)
  だけ。tracktion、上の層のヘッダ、GUI モジュールのどれも、include した時点でコンパイルが通らない。
  JUCE 本体はリンクする側が持つ (アプリは carve-engine、テストは carve-tests-juce、Playground と
  ホストは carve-playground-juce、CLI だけが carve-kernel-juce)。二重に持つと衝突するので、
  carve-kernels 自身は JUCE をリンクしない。
- **`scripts/check-layers.py`**: `kernels` は `base` 以外を読まない。`devhost` から include を
  たどって `<tracktion_engine/...>` に届いたらエラー (エディタがエンジンなしで済んでいるかの検査)。
- **音の同一性**: 移したときは `carve-render --audition-presets <dir> Wavetable` を移す前と後の
  ビルドで回し、52 本の WAV がバイト単位で一致することを確かめた。カーネルや
  プラグインの包み方を変えるときも同じ比較が使える。

## 別のジェネレーターを移す手順

Wavetable と同じ形にする。DSP がもう tracktion なしで書けているもの
(`GabberKickDsp`、`PianoModel`、`BassModel`、`DrumModel*`、`DuckerDsp`、`voice/` の歌声) が移しやすい。

1. DSP を `src/kernels/<名前>/` へ `git mv` し、名前空間を `carve::kernels::<名前>` にする。
   プラグインのヘッダに `namespace xx = kernels::xx;` を置けば、呼ぶ側の多くは変わらない。
2. プラグインの .cpp にあるパラメータ表 (`Def` の配列、値の文字列、範囲)、選択肢のプロパティ名と既定値、
   状態から DSP の設定を作る関数を `<名前>Params.h/.cpp` に移す。プラグインはそれを呼ぶだけにする。
   オーディオスレッドで読むものは、プラグインでは CachedValue から作る (ValueTree を直接読まない)。
3. `applyToBuffer` の MIDI 処理を `<名前>Engine` に移し、プラグインは te の MIDI を渡すだけにする。
4. エディタが `XxxPlugin&` の代わりに `XxxControls` (パラメータを `KnobParameter` で返す小さな基底) を
   受けるようにし、本番用の `XxxPluginControls` を書く。`KnobPanel.h` の `EngineKnobParameter` がそのまま使える。
5. `src/devhost/` に単体実装を書き、CLI・ホスト・Playground のストーリーをつなぐ。CMake では
   `CARVE_KERNEL_SOURCES` に足し、`CARVE_CORE_SOURCES` から外す。テストに DSP の .cpp を直接並べていたら
   それも外す (carve-tests は carve-kernels をリンクしている)。
6. 移す前後のビルドで、プリセット試聴の WAV がバイト単位で一致することを確かめる。

## iOS について

カーネルは普通の静的ライブラリで、アプリに静的リンクされる。別プロセスも動的ロードも使わないので、
App Store の制約 (JIT 禁止、バンドル外のコードを読み込まない) には何も触れない。devhost のツールは
iOS では作られない (`NOT CARVE_IOS`)。境界が C++ のクラスと ValueTree なので、将来あるカーネルを
別の言語で書き直すときも、C の関数で `prepare` / `render` / 設定を渡す層を 1 枚挟めば同じ場所に収まる。

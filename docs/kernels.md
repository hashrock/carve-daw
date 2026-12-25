# カーネル: ジェネレーターとエフェクトの説明

ジェネレーターとエフェクトの「名前・パラメーターの表・状態の形」を、エンジンからも GUI からも切り離して
`src/kernels/<名前>/` に置いたもの (JUCE の GUI に近いものなど、まだ `src/plugins/<名前>Kernel` にあるものもある)。
**音は carve-core (Rust) が鳴らす。** C++ の音の実装は、Rust に移し終えたので 2026-12-25 に消した。
もとの C++ は `git log -- src/kernels src/plugins` でたどれる。

型は `src/kernels/plugin/PluginKernel.h` にある。

- `KernelDescription`: 名前とパラメーターの表 (`info`、`parameters`)。C++ に残っているのはこれと、エディターの配置表、
  ウィンドウが読む値 (`Shared`、`publishMeters`)、Rust に渡すもの (`PortBridge`)。
- `PluginKernel`: それに `prepare` と `process` を足したもの。C++ だけで鳴るもの (Master Analyzer、Reference Player) と、
  `kernels::Ported<K>` (`src/kernels/plugin/RustPort.h`。`K` の説明を Rust の音とつなぐ) が満たす。

carve-core への包みは共通の `src/plugins/CorePlugin.cpp` (`KernelCorePlugin<K>`) が受け持つ (プラグインごとに書かない)。
型の決まりは [carve-core/docs/README.md](../carve-core/docs/README.md) の「Carve 自前のプラグインの型」、足し方は
[carve-core/docs/web.md](../carve-core/docs/web.md) の「次のエフェクトを足す手順」と DEVELOPMENT.md の「ジェネレーターの型を足す」。

## Wavetable の構成

```
src/kernels/wavetable/          エンジンなし・GUI なし (carve-kernels)
  WavetableDsp.h/.cpp             テーブルの作り方 (取り込み、ファクトリー) と、設定・変調先の名前。音は出さない
  WavetableParams.h/.cpp          状態の形: パラメータ表 (id・範囲・既定値・値の文字列)、選択肢の
                                  プロパティ、ValueTree → Settings、テーブルの読み込み・取り込み・選択
  RustWavetableEngine.h/.cpp      carve-core の Wavetable (include/carve_wavetable.h) を呼ぶ

src/plugins/WavetablePlugin.h     型の名前 (PluginType)。carve-core が CorePlugin として作る
src/app/WavetableControls.h       エディタが話す相手 (小さな基底)。エンジンを知らない
src/app/WavetablePluginControls.h  その本番実装: 曲の中のプラグイン
src/app/WavetableEditor           WavetableControls だけを見る。エンジンを include しない

src/playground/StandaloneWavetable  その単体実装: ValueTree の状態 + カーネル
src/playground/stories/Wavetable    Playground のストーリー
```

状態の XML はどこでも同じ形 (`<PLUGIN type="carveWavetable" aPos="..." ...>`)。
曲の中のプラグインの要素とファクトリープリセットがそのまま行き来する。

```sh
# 曲から抜いた状態を、ファクトリープリセットと同じフレーズ・同じ測り方で
carve-render --audition-presets out/ --state my-sound.xml

# Playground: エディタの見た目だけ (音は出ない)
$PG --story WavetableEditor --variant Busy --snapshot wt.png
```

## 境界の守り方

- **CMake**: `carve-kernels` のインクルードパスは `src/kernels` と JUCE のモジュール
  (core / audio_basics / audio_formats / data_structures / dsp) だけ。上の層のヘッダ、
  GUI モジュールのどちらも、include した時点でコンパイルが通らない。このパスと定義は
  `carve-kernel-juce` から借りる。これはそのためだけのターゲットで、何もリンクせずビルドもされない。
  JUCE 本体はリンクする側が持つ (アプリは carve-engine、テストは carve-tests-juce、Playground は
  carve-playground-juce)。
- **`scripts/check-layers.py`**: `kernels` は `base` 以外を読まない。
- **音の同一性**: 音を変えないはずの変更は、前と後のビルドで `carve-render --audition-presets <dir>` を回し、
  WAV がバイト単位で一致することを確かめる。
- **`-ffp-contract=off`**: Rust に渡す数値を計算する C++ (`SfzKernel.cpp`、`SoundFontKernel.cpp`、`GabberKickDsp.cpp`) は
  FMA にまとめない設定で組む。どの CPU でも同じ値を渡すため。

## iOS について

カーネルは普通の静的ライブラリで、アプリに静的リンクされる。別プロセスも動的ロードも使わないので、
App Store の制約 (JIT 禁止、バンドル外のコードを読み込まない) には何も触れない。

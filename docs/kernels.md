# カーネル: ジェネレーターをエンジンなしで開発する

ジェネレーターの「音・状態の形・MIDI の受け方」をエンジンからも GUI からも切り離して
`src/kernels/<名前>/` に置いたもの。carve-core はそれを `CorePlugin` に包んで鳴らし、エディタは
エンジンを知らずに済むので、単体ホスト (`src/devhost/`) と UI Playground でエディタごと動かせる。
いまは **Wavetable** が移っている。

エフェクトとこれから移す楽器は、Carve 自前のプラグインの型 (`src/kernels/plugin/PluginKernel.h`) に載せる。
カーネルは名前・パラメーターの表・`prepare`・`process` だけを持ち、carve-core への包みは
共通の `src/plugins/CorePlugin.cpp` (`KernelCorePlugin<K>`) が受け持つ (プラグインごとに書かない)。最初に移したのは Bitcrusher
(`src/kernels/bitcrusher/`)。型の決まりと移し方は [carve-core/docs/README.md](../carve-core/docs/README.md) の
「Carve 自前のプラグインの型」。

ねらいは「曲を作らずに音とエディタを触れること」と「状態の形とスレッドの受け渡しを 1 か所に置くこと」。
ビルド時間そのものの差は小さい (エディタの .cpp を直したあとの再ビルドはアプリ 3.6 秒、ホスト 1.5 秒)。
音の検証・計測・プリセットの比較は、全楽器に効くように `carve-render --audition-presets` 側で行う
(DEVELOPMENT.md の CLI の節)。

## 構成

```
src/kernels/wavetable/          エンジンなし・GUI なし (carve-kernels)
  WavetableDsp.h/.cpp             シンセ本体 (テーブル、オシレーター、フィルター、エンベロープ、LFO、マトリクス)
  WavetableParams.h/.cpp          状態の形: パラメータ表 (id・範囲・既定値・値の文字列)、選択肢の
                                  プロパティ、ValueTree → Settings、テーブルの読み込み・取り込み・選択
  WavetableEngine.h/.cpp          MIDI → 音 (サステインペダル、ピッチベンド、モジュレーション)、
                                  テーブルのスレッド間受け渡し (TableExchange)

src/plugins/WavetablePlugin.h     型の名前 (PluginType)。carve-core が CorePlugin として作る
src/app/WavetableControls.h       エディタが話す相手 (小さな基底)。エンジンを知らない
src/app/WavetablePluginControls.h  その本番実装: 曲の中のプラグイン
src/app/WavetableEditor           WavetableControls だけを見る。エンジンを include しない

src/devhost/StandaloneWavetable   その単体実装: ValueTree の状態 + カーネル。オーディオスレッドへは
                                  SpinLock で渡す
src/devhost/WavetableHostMain     carve-wavetable-host (鳴るウィンドウ)
src/playground/stories/Wavetable  Playground のストーリー
```

状態の XML はどこでも同じ形 (`<PLUGIN type="carveWavetable" aPos="..." ...>`)。
曲の中のプラグインの要素、ファクトリープリセット、ホストの Save / Load がそのまま行き来する。

## ツール

```sh
# 単体ホスト: エディタ + オーディオデバイス + 画面の鍵盤 / MIDI キーボード。Load / Save で状態の XML
cmake --build build --target carve-wavetable-host --parallel 10
open build/carve-wavetable-host_artefacts/Release/carve-wavetable-host.app

# ホストで作った音を、ファクトリープリセットと同じフレーズ・同じ測り方で
carve-render --audition-presets out/ --state my-sound.xml

# Playground: エディタの見た目だけ (音は出ない)
$PG --story WavetableEditor --variant Busy --snapshot wt.png
```

## 境界の守り方

- **CMake**: `carve-kernels` のインクルードパスは `src/kernels` と JUCE のモジュール
  (core / audio_basics / audio_formats / data_structures / dsp) だけ。上の層のヘッダ、
  GUI モジュールのどちらも、include した時点でコンパイルが通らない。このパスと定義は
  `carve-kernel-juce` から借りる。これはそのためだけのターゲットで、何もリンクせずビルドもされない。
  JUCE 本体はリンクする側が持つ (アプリは carve-engine、テストは carve-tests-juce、Playground と
  ホストは carve-playground-juce)。
- **`scripts/check-layers.py`**: `kernels` は `base` 以外を読まない。`devhost` は carve-core を
  リンクしないので、エディタがエンジンに届けばリンクで落ちる。
- **音の同一性**: 移したときは `carve-render --audition-presets <dir> Wavetable` を移す前と後の
  ビルドで回し、52 本の WAV がバイト単位で一致することを確かめた。

## 別のジェネレーターを移す手順

全部を移す必要はない。エディタや DSP を本格的に直すジェネレーターだけ、そのときに移す。
DSP が別のファイルに分かれているもの (`GabberKickDsp`、`PianoModel`、`BassModel`) が移しやすい。

1. DSP を `src/kernels/<名前>/` へ `git mv` し、名前空間を `carve::kernels::<名前>` にする。
   プラグインのヘッダに `namespace xx = kernels::xx;` を置けば、呼ぶ側の多くは変わらない。
2. プラグインの .cpp にあるパラメータ表 (`Def` の配列、値の文字列、範囲)、選択肢のプロパティ名と既定値、
   状態から DSP の設定を作る関数、状態を書き換える操作 (テーブルの取り込みなど、UndoManager を引数で
   受ける) を `<名前>Params.h/.cpp` に移す。プラグインはそれを呼ぶだけにする。オーディオスレッドで
   読むものは、プラグインでは CachedValue から作る (ValueTree を直接読まない)。
3. `applyToBuffer` の MIDI 処理を `<名前>Engine` に移し、プラグインは te の MIDI を渡すだけにする。
4. エディタが `XxxPlugin&` の代わりに `XxxControls` (パラメータを `KnobParameter` で返す小さな基底) を
   受けるようにし、本番用の `XxxPluginControls` を書く。`KnobPanel.h` の `EngineKnobParameter` がそのまま使える。
5. `src/devhost/` に単体実装を書き、ホストと Playground のストーリーをつなぐ。CMake では
   `CARVE_KERNEL_SOURCES` に足し、`CARVE_CORE_SOURCES` から外す。テストに DSP の .cpp を直接並べていたら
   それも外す (carve-tests は carve-kernels をリンクしている)。
6. 移す前後のビルドで `--audition-presets` の WAV がバイト単位で一致することを確かめる。

## iOS について

カーネルは普通の静的ライブラリで、アプリに静的リンクされる。別プロセスも動的ロードも使わないので、
App Store の制約 (JIT 禁止、バンドル外のコードを読み込まない) には何も触れない。devhost のツールは
iOS では作られない。

## Wavetable を Rust (carve-core) で鳴らす

Wavetable の音は carve-core (このリポジトリの `carve-core/`、`CARVE_CORE_DIR` で変更可) の Rust 版で鳴る。
パラメータ・状態・プリセット・エディタは C++ のまま。carve-core はどのビルドでもリンクする
(以前は `CARVE_RUST_WAVETABLE` というオプションで選べたが、いまは無い)。cargo が要る。
macOS、iOS、Linux、Windows (MSVC) に配線してある。C++ のエンジン (`wt::Engine`) は、
`carve-wavetable-host` (devhost)、テスト、`carve-core/reference/wavetable` が使う。

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target carve-render --parallel 8    # cargo も一緒に走る (.rs を直すと再リンク)
```

以下は Wavetable を最初に移したとき (2026-12) の記録。

- `src/kernels/wavetable/RustWavetableEngine.h/.cpp`: wt::Engine と同じ形のアダプタ。C の関数
  (carve-core の `include/carve_wavetable.h`) を呼ぶだけ。テーブルは carve-core 側でも同じ元
  (取り込んだフレーム、またはファクトリー番号) から作り、`Exchange` で音声スレッドへ渡す。
  エディタは carve-core のテーブルのフレームを覗いて描く (`wt::rust::viewTable`)。
- `CARVE_RUST_PROFILE=dev` にすると、Rust 側の音声スレッドの入口で確保したら abort する (assert_no_alloc)。
- 比べ方: C++ を `-ffp-contract=off` でビルドすると、Rust 版とビットまで一致した (2026-12、
  `--audition-presets <dir> Wavetable` の 52 本と、取り込みテーブルを使う `--state`)。出荷ビルド
  (FMA あり) とは 51 本が最大 2e-5 (-94 dBFS) までずれ、Feedback warp を使う Bass: Growl だけは
  軌道が分かれて 0.42 ずれる。これは C++ どうしでも FMA の有無だけで同じだけずれる。いまはアプリが
  C++ の Wavetable を鳴らさないので、比べるのは `carve-core/reference/wavetable` (自前で
  `-ffp-contract=off` のビルドを作る) だけになり、そのための CMake のオプション
  (`CARVE_WAVETABLE_NO_FMA`) はなくした。
- 速さ: プラグインの `applyToBuffer` の合計時間で、Rust は出荷の C++ と同程度 (+5%、ばらつきの範囲)、
  FMA なしの C++ より 15% 速い。
- サイズ: アプリの実行ファイルが +3.2 MB (strip 後 +2.0 MB)。carve-core の静的ライブラリは
  プレーヤー (cpal、serde_json) ごと入っていて、アプリは `-dead_strip` していない。

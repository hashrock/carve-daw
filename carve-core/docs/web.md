# Web で試す (playground)

carve-core に移したジェネレーターを、ブラウザーで鳴らしていじるためのページ。
音色、パッチ、UI を素早く試すために作った。アプリをビルドし直さなくても、つまみを回して音を聞ける。
Rust を書き換えれば、開いたままのページに数秒で反映される。

```sh
./run.sh --web              # = scripts/web-playground.sh
                            # wasm をビルドし、http://127.0.0.1:8765/ で配り、変更を見張る
./run.sh --web --port 9000  # 別のポート
./run.sh --web --refresh    # 先に www/generators.json をアプリから作り直す (build/carve-render が要る)
```

開いたら「Start audio」を押す。キーボードの A〜; で弾くか、Loop をオンにする。

## できること

- **ジェネレーター**: Wavetable、Drum Synth、Kick Designer、Slate、Electric Bass、Modelled Piano、Modelled Bass、Acoustic Drums、Sampler、SF2 Player、Break、Modelled Voice。
- **つまみ**: アプリのパラメーター表 (名前、範囲、スキュー、既定値) から作る。既定から動かしたものは色が付き、ダブルクリックで既定に戻る。値の表示 (Hz、dB、% など) はアプリと同じ。
- **プリセット**: アプリのファクトリープリセットがそのまま並ぶ。Wavetable は 52 個、Drum Synth は 8 個、Kick Designer は 8 個、Slate は 12 個、Electric Bass は 8 個、Modelled Piano は 6 個、Modelled Bass は 12 個、Acoustic Drums は 7 個 Modelled Voice は 8 個 (Sampler、SF2 Player、Break は Init だけ)。
- **パッチの JSON**: いまのパッチを JSON で見られる。書き換えると、打つそばから音に反映される。
- **アプリとのやり取り**:
  - 「Copy / Download .carvepreset」で、アプリのプリセットファイルの形で書き出す。`~/Library/Carve DAW/Presets/<型>/` に置けば、アプリのプリセットメニューに出る。
  - アプリの .carvepreset、曲ファイルの `<PLUGIN>` 要素、JSON を貼り付けるか、ページにドロップすれば読み込める。
- **演奏**:
  - キーボード: A〜; で弾く。Z と X でオクターブ、C と V でベロシティを変える。Esc で全部止める。
  - 画面の鍵盤も弾ける。Web MIDI の入力もすべて受ける。
- **ループ**: 型ごとに 16 ステップのパターンを持ち、BPM に合わせて回す。つまみを回しながら聞くためのもの。Wavetable の LFO を同期にすると、この BPM に合う。
- **スコープとスペクトラム**: ジェネレーターの出力をそのまま映す。Out の音量は聞くためだけのもので、出力には掛からない。
- **見張り**:
  - carve-core の `.rs` が変わると wasm を作り直す。開いているページは新しい wasm に差し替え、パッチはそのまま。鳴っていた音だけが切れる。
  - `www/` が変わると、ページを読み直す。パッチは localStorage にあるので消えない。

## 作り

```
carve-core/web/
  src/lib.rs        Player: ジェネレーター 1 つ。MIDI のバイト列を受け、ブロックを返す。C の関数 (cw_*) で wasm から呼ぶ
  src/patch.rs      アプリのパッチ (PLUGIN 要素のプロパティ) を、carve-core が鳴らす形に直す
  www/              ページ (index.html、app.js、worklet.js、style.css) と generators.json
  www/generators.json  carve-render --dump-web-generators が書く。手では直さない
  check.mjs         wasm を node で鳴らす検査 (package.json は、www の .js を node で読むため)
  serve.py          127.0.0.1 だけで配る。キャッシュはさせない
scripts/web-playground.sh
tests/WebGenerators.cpp   --dump-web-generators の中身
```

- **パッチの形**: アプリのものと同じ。PLUGIN 要素のプロパティそのもので、`.carvepreset` が持つものと同じ。そのため、ページで作った音はプリセットファイルにすればアプリに戻せる。
- **鳴らすコード**: アプリと同じ Rust のコードを通す。
  - Wavetable は、アプリが使う `wavetable::engine::Engine` を、`WavetableParams.cpp` の `makeSettings` と同じ手順で作った設定で鳴らす。
  - Drum Synth と Kick Designer は、carve-core の `instruments::create` に渡す。この 2 つはもともとアプリのプロパティ名を読む。
  - Slate は、アプリが `kernels::Ported<Slate>` で鳴らすのと同じ Rust のカーネル (`effects::PORTS` の `carveSlate`) に、アプリの表の順のパラメーター (`patch::port_params`) と MIDI のバイトを渡す。
  - Electric Bass も同じ (`carveElectricBass`)。パラメーターでないスイッチ (奏法 `technique`、`mono`、`fretless`、`ampOn`) は、パッチのプロパティから `patch::port_inputs` が読み、`Context::inputs` で渡す。どの型が何を読むかは `PORT_INPUTS` の表。ピアノロールの奏法の印 (SysEx) は Web にはないので、重なったノートは `technique` の奏法で弾かれる。
  - Modelled Piano も同じ (`carvePiano`)。ペダルはパラメーター (`pedal`) なので、ほかのつまみと同じくパッチから読む。
  - Modelled Bass も同じ (`carveBassModel`)。弾き方 (`style`)、Legato (`legato`)、Fretless (`fretless`) もパラメーターなので、パッチから読む。重なったノートは Legato の設定どおり、ハンマリングかスライドでつながる。
  - Acoustic Drums も同じ (`carveAcousticDrums`)。パラメーターはコンプレッサーの 6 つだけ。ドラムごとのつまみ (`kick_attack` など、28 個 × 7) とコンプのスイッチ (`compOn`) は、`PORT_INPUTS` の `Input::DrumKnobs` と `Input::Flag` で `Context::inputs` に渡す。アプリと同じく、範囲の外の値は端に寄せ、ない値は既定値にする。キットの分析データ (1.7MB) は Rust のライブラリに `include_bytes!` で入っているので、wasm も 1.7MB 大きくなった (約 5.2MB)。Web は再生用の品質 (Mid) で鳴る。
  - Sampler も同じ (`carveSampler`)。パラメーターは Level だけ。鳴らす音はパッチではなくページが持つ: プレイヤーを作ると、Rust の中で作る「はじいた弦」の音 (C3、1.5 秒。`Sample::built_in`) が入る。ページにファイルをドロップするか選ぶと、ブラウザーの `decodeAudioData` で音声にし (60 秒まで)、ワークレットが `cw_set_sample` で渡す。Rust はそれを写して持ち、全部の鍵盤でルートから高さを変えて鳴らす。ルートはページで決める (既定は C3)。音声は大きいので localStorage には残さず、読み込み直すと内蔵の音に戻る。どの型が音を取るかは `patch::SAMPLE_PLAYERS`。
  - SF2 Player も同じ (`carveSoundFont`)。パラメーターはない。鳴らすフォントもページが持つ: プレイヤーを作ると、Rust の中で作る小さなフォント (サイン波、はじいた音、オルガン、パッドの 4 つのプリセット。`soundfont::built_in`) が入る。ページに .sf2 をドロップするか選ぶと、ワークレットがファイルのバイト列を `cw_set_font` で渡し、Rust の SF2 読み込み (`font::parse`) が読む。プリセットの一覧は、ワークレットが `cw_font_presets` の JSON を `presets` のメッセージでページに返し、ページが選んだものを `cw_set_preset` で渡す (一覧が出るのは音を出してから)。フォントは大きいので localStorage には残さない。どの型がフォントを取るかは `patch::FONT_PLAYERS`。ヘルプのボタンは `data-font-preset="bank:program"` でプリセットを選んでから鳴らせる。
  - Break も同じ (`carveBreak`)。パラメーターはない。鳴らすループもページが持つ: プレイヤーを作ると、Rust の中で作る 1 小節のブレイクビーツ (BPM 170、キック、スネア、ハイハット、16 分音符ごとに 16 スライス。`break_slicer::built_in_loop`) が入る。いちばん低いスライスが C1 (36)。内蔵のループはいつもページの BPM に合わせて速さ (と高さ) を変える (アプリの Repitch と同じ計算。BPM を変えると `set_bpm` が新しい速さを渡す)。ページにファイルをドロップするか選ぶと、ブラウザーの `decodeAudioData` で音声にし (60 秒まで)、等分の切れ目 (Slices: 4 / 8 / 16 / 32) と小節数 (Bars)、Repitch のありなしを付けて、ワークレットが `cw_set_loop` で渡す。音声は localStorage には残さない。ノートごとの再生モード (Reverse など、アプリではピアノロールで付ける SysEx) は、Web では送れない。どの型がループを取るかは `patch::LOOP_PLAYERS`。
  - Modelled Voice (`carveVocalModel`) は `Kind::Vocal`。アプリの声 (`vocal_model::KnobVoice`) をアプリのパラメーターの表で鳴らす。Web のページは歌い方の計算 (歌詞から口の動きを決める `vocal_model/part.rs`) をまだ呼ばないので、`--dump-web-generators` がアプリの `planPart` で計算したフレーズを `generators.json` の `phrases` に書く (ノートごとにトリガーの時刻、ノートより前に出る長さ、ノートからの相対時刻の動きの列)。ページのボタンが `sing` のメッセージを送り、ワークレットが `cw_sing` を呼ぶと、ノートごとのトリガーの時刻に動きを声に渡す。計算はつまみの最初の値のものなので、Folds、Expression、Speed を動かしても歌い方は作り直されない。鍵盤では歌わない (`render_phrase` は最初のフレーズを歌う)。ヘルプのボタンは `data-sing="番号"` でフレーズを歌う。
- **範囲、既定値、選択肢の名前、ファクトリープリセット**: どれもアプリの C++ が持っている。`carve-render --dump-web-generators` で `www/generators.json` に書き出し、ページも Rust (`include_str!`) もそこから読む。手で写した表はない。アプリでパラメーターかプリセットを変えたら、`./run.sh --web --refresh` で作り直してコミットする。
- **音の出口**: AudioWorklet。ページがコンパイルした `WebAssembly.Module` をワークレットに渡し、ワークレットの中でインスタンスにする。128 フレームずつ `cw_render` を呼ぶ。読み込んだときに、ファクトリーテーブル 64 個を作っておく (約 1 秒)。
- **道具**: wasm-bindgen も wasm-pack も使わない。Rust は `extern "C"` の cdylib、JS は手書き。要るのは `rustup target add wasm32-unknown-unknown` と python3 だけ。

## 確かめ方

```sh
cd carve-core/web
CARGO_TARGET_DIR=../target cargo test --release      # 全プリセットが鳴る、つまみが鳴っている音に届く、Drum Synth のプリセットが carve-core のものと同じ
scripts/web-playground.sh --once                     # wasm を作る (www/carve_web.wasm)
node check.mjs www/carve_web.wasm                    # wasm で全プリセットが鳴る。ワークレットと同じ呼び方でも鳴る

# 同じフレーズのネイティブの音と比べる
CARGO_TARGET_DIR=../target cargo run --release --example phrase -- carveWavetable "Bass: Reese" 48000 /tmp/n.f32
node check.mjs www/carve_web.wasm /tmp/n.f32 carveWavetable "Bass: Reese" 48000
```

- **ネイティブと wasm の差**:
  - Drum Synth と Kick Designer は、ビット単位で同じ。
  - Wavetable は、最大で -123 dBFS 違う。
  - 原因: carve-core は sin や exp などをプラットフォームの libm で計算している (C++ と合わせるため)。wasm の libm は Apple のものとも glibc のものとも違い、最後の数ビットがずれる。アプリでも Mac と Linux の間で同じ程度の差がある。
- **FFT**: wasm には vDSP がないので、テーブルは `portable-fft` で作る。Linux と Windows のアプリと同じ作り方で、Mac のアプリとは違う。

## エディターの配置表とヘルプ (2026-12-13)

楽器やエフェクトのパネルの並びを、型ごとの表 (データ) にした。アプリもこのページも、同じ表からパネルを作る。

- **表**: `src/kernels/plugin/EditorLayout.h` の `EditorLayout`。セクション (箱)、その中のつまみの並びと大きさ、見出しのメニューとスイッチ、パッドを、上から順に並べた平らな一覧。つまみはパラメーターの表 (`K::parameters`) の番号で指す。表は型のパラメーターの表の隣に置く (Drum Synth なら `DrumSynthKernel::editorLayout`)。型の一覧は `src/plugins/EditorLayouts.cpp`。
  - C++ の表にしたのは、いまパラメーターの表が C++ にあり、番号をコンパイル時に確かめられるから。中身は UI のことを何も知らないただのデータなので、型が Rust に移るときは、パラメーターの表と一緒にそのままの形で移せる。
- **アプリ**: `src/app/LayoutPage.{h,cpp}` が表からパネルを作る。部品は前と同じ `Knobs.h` の `KnobSection` と `NormalisedKnob`。Drum Synth のエディターはこれに載せ替えた。前のパネルとピクセル単位で同じ (プリセットの帯の「?」を除く)。
- **Web**: `carve-render --dump-web-generators` が表を `generators.json` の `layout` に書き出し、`www/layout.js` がアプリと同じ寸法で描く (つまみの描き方は `RotaryDial::paint` を写した)。表のある型は、playground でもスライダーの代わりにこのパネルが出る。
- **ヘルプ**: `www/help/<ページ>/index.html` が 1 型 1 ページ。左に記事、右にその型のパネル (`help/help.js`)。記事の中の `<button data-set='{"kickDecay":1.4}' data-play="36">` は、押すとつまみを動かして鳴らす。ページの名前は表の `helpPage` に書き、アプリのプリセットの帯の「?」がそのページを開く (`src/app/HelpLink.h`)。
- **UTAU のページ** (`www/help/utau/`、2026-12-24): このページだけ `help.js` を使わず、自前のパネル (`panel.js`) を持つ。ボイスバンクは配れないので、見る人のパソコンのフォルダーを `<input webkitdirectory>` で選んでもらい、ブラウザーの中だけで読む (どこにも送らない)。
  - `voicebank.js`: oto.ini (Shift_JIS / UTF-8)、prefix.map、WAV の読み込みと、録音の選び方・並べ方。アプリの `Voicebank.cpp` と `UtauLayout.cpp` の日本語の部分 (単独音、連続音、CVVC) を JS に移したもの。英語 (ARPAsing) と韓国語のバンクは、見分けて「歌えません」と出すだけ。
  - `src/utau.rs`: ページの頼み (JSON) を読んで carve-core に渡すだけ。1 ノートの合成 (`carve_core::singing::utau`)、高さの線 (`carve_core::singing::pitch`)、重ね方 (`carve_core::instruments::utau`) は、どれもアプリと同じもの。`worker.js` がノートを Web Worker で合成し、`panel.js` がつないで鳴らす。
  - `voicebank.js` はアプリの C++ と 2 つの実装になっている。どちらかの規則 (録音の選び方、並べ方) を変えたら、もう片方も直す。移したときは、連続音のバンクと、それから作った小さな CVVC のバンクで、8 ノートのフレーズを 3 通りのつまみで歌わせて比べた。並べ方はすべて一致し、音の差は最大 -156 dBFS。この比較は手元で 1 度しただけで、CI では回らない。
  - `check.mjs` は、その場で作った小さなバンクを、ページと同じコードで読んで歌わせる。
- **公開**: サイト全体を出す `.github/workflows/pages.yml` が、紹介ページ (`website/`) の下の `docs/` に `www/` と wasm を置いて GitHub Pages に出す。https://hashrock.github.io/carve-daw/docs/ が playground、`/docs/help/<ページ>/` がヘルプ。Pages の公開はサイト全体の置き換えなので、ワークフローを分けると紹介ページと更新フィードが消える (2026-12-13 に一度消えた)。公開されるのは `www/` の中身だけで、`generators.json` はアプリの工場出荷のプリセットとパラメーターの表だけを持つ。
- **確かめ方**: アプリ側は `carve-playground --story LayoutPage` (表から作ったパネルを、エンジンなしの値で出す)。Web 側はこのページを開いて比べる。

### 型を表に載せる手順

1. 型のカーネルの隣に `static const kernels::layout::EditorLayout editorLayout;` を置き、今のエディターの組み立てをそのまま表に書き写す。
2. `src/plugins/EditorLayouts.cpp` の一覧に足す。
3. エディターを `LayoutPage` に替え、前後のスナップショットを比べる。
4. `--dump-web-generators` を回して `generators.json` を更新する (Web で鳴らせる型なら)。
5. ヘルプのページを書くなら、`helpPage` に名前を入れ、`www/help/<名前>/index.html` を足し、`www/help/index.html` の一覧に載せる。

## エフェクトの Rust 移植 (2026-12-13)

Bitcrusher (`carveBitcrusher`) と Low / High Pass (`carveFilter`) を carve-core に移した。アプリも Web も、同じ Rust のコードで鳴らす。残りのエフェクトも同じ形で移す。

- **Rust**: `carve-core/src/effects/`。1 型 1 ファイルで、`KernelEffect` (`prepare` と `process`) を実装する。`process` はブロックごとのパラメーターを、アプリの表 (`K::parameters`) と同じ順の `&[f32]` で受け取る。型の一覧は `effects/mod.rs` の `PORTS` (型の名前、パラメーターの数、作り方、グラフ)。
- **アプリ**: `src/kernels/plugin/RustPort.h` の `RustPort<K>` が、C++ のカーネル `K` と同じ顔 (`info`、`parameters`、`prepare`、`process`) で Rust の型を包む (`carve_effects.h` の `carve_fx_*`)。プラグインは `KernelPlugin<kernels::Ported<K>>` と書く。アプリが鳴らすのはいつも Rust で、C++ の `K` に残っているのは名前とパラメーターの表、配置表、ウィンドウが読む値だけ (音の実装と、それと比べる `--check-rust-ports` は 2026-12-25 に消した。以下の「サンプル単位で同じ」は移したときの記録)。
- **サンプル単位で同じ**: `carve-render --check-rust-ports` が、C++ の `K` と `RustPort<K>` に同じ入力 (掃引するサイン波とノイズ、ランダムなブロック長、44.1 / 48 / 96 kHz、既定値・固定値・ブロックごとに動くパラメーター) を通し、ビット単位で比べる。いまは両方とも 1,440,000 サンプルすべて同じ。
  - そのために、移した型の C++ を `-ffp-contract=off` でコンパイルする (`CMakeLists.txt` の `CARVE_PORTED_KERNEL_SOURCES`)。clang は arm64 で `a*b+c` を FMA にまとめるが、Rust はまとめない。このため Mac (arm64) では、移す前と比べて音が最大 −130 dBFS だけ変わった (`--check-reinitialise` のダンプで確認)。x86 ではもともと FMA を使わないので変わらない。
  - libm の呼び方も合わせる。C++ が `std::pow(float)` なら Rust は `f32::powf`、`std::exp(double)` なら `f64::exp`。
- **Web**: wasm の `Player` が、ジェネレーターのあとにエフェクトの列を通す (`cw_effect_add` / `cw_effect_set` / `cw_effects_clear`)。playground の「Effect」の欄で、型・Bypass・A/B (2 つの設定を切り替えて聴き比べる) を選べる。`generators.json` の `effects` に、配置表のある (= 移植済みの) エフェクトが並ぶ。

### グラフ

配置表に `graph("response", GraphAxes::frequency, -36, 12)` を書くと、パネルにグラフの箱が出る。曲線の値は Rust が計算し、線を引くのだけが両側にある。

- 計算: `effects/mod.rs` の `Port::graphs` に、名前と関数 (`fn(params, sample_rate, xs, ys)`) を並べる。フィルターの応答は `filter::response_db` (デジタルの SVF の厳密な応答。サイン波を通して測った音量と 0.1 dB 以内で合うことを `cargo test` で確かめている)。
- アプリ: `LayoutPage::Graph` が 20 Hz〜20 kHz の対数の 192 点で `LayoutParameters::getGraph` を呼ぶ。エフェクトのウインドウでは `kernels::portGraph` (FFI の `carve_fx_graph`) に今の値とデバイスのサンプリングレートを渡す。Rust を入れないビルドでは、グラフの箱ごと出ない。
- Web: `www/effects.js` がメインスレッドに wasm をもう 1 つ作り (`cw_fx_graph`)、`layout.js` が同じ軸・同じ色で線を引く。

### 音色系の 4 つ (2026-12-13)

Distortion、Saturation、Overtop、Stereo Imager を同じ形で移した。`--check-rust-ports` は 6 型すべて 1,440,000 サンプルで同じ。

- **遅延とメーター**: `RustPort<K>` は、`K` が `latencySamples()` を持てば `carve_fx_latency` を、`K::Shared` (エディターに見せるメーターなど) を持てば `carve_fx_meters` の値を `K::publishMeters` で `Shared` に書く。Rust 側は `KernelEffect::latency_samples` と `KernelEffect::meters` (既定は 0 と空)。`--check-rust-ports` は遅延とメーターの値も比べる (`K::meterValues`)。
- **Saturation のオーバーサンプリング**: `juce::dsp::Oversampling` をやめ、同じ係数の 2 倍のポリフェーズ IIR ハーフバンド (`HalfBand2x`) を自前で書いた。係数は JUCE の FilterDesign の値をビット列で持つ。JUCE は Intel でだけフィルターの状態を 0 に丸めていたが、それはしない。
- **移す前との差** (`--check-reinitialise` のダンプ、Mac arm64): Distortion −123 dBFS、Saturation −92 dBFS、Overtop −84 dBFS、Stereo Imager −175 dBFS。どれも FMA を止めたぶん (Saturation は JUCE の dsp が FMA でコンパイルされていたぶんも)。Overtop はアタック / リリースの切り替わりがずれるので、ほかより大きく出る。
- **グラフ**: Distortion と Saturation は、波形整形の入出力の曲線 (`GraphAxes::amplitude`、横が入力・縦が出力の線形軸)。Overtop と Stereo Imager は、ドラッグやメーターのあるアプリの専用のグラフ (`createEffectGraph`) をそのまま残し、配置表のパネルの上に出す。

### 時間と変調のエフェクト (2026-12-13)

Delay (`carveDelay`)、Chorus (`carveChorus`)、Phaser (`carvePhaser`)、Reverb (`carveReverb`) を移した。`--check-rust-ports` は 4 つとも 1,440,000 サンプルすべて同じ。配置表とヘルプ (`help/delay/` など) もある。

- **テンポ**: Delay は Sync で曲のテンポに合わせる (`PluginInfo::readsTempo`)。テンポはほかのトランスポートと一緒に `Context::bpm` で毎ブロック渡る (下の「パラメーター以外のやりとり」)。Delay は `process_with` でそれを受け取る。Web の `Player` は、ページの BPM をエフェクトに毎ブロック渡す (`cargo test` の `a_synced_delay_follows_the_bpm` が、BPM で最初のリピートの位置が動くことを確かめる)。`--check-rust-ports` は、`readsTempo` の型ではブロックごとにテンポも動かす。
- **テール**: Reverb の `tailSeconds()` は `RustPort<K>` も同じ値を返す (`K` にある型だけ)。
- **`juce::roundToInt`**: 半分は偶数へ丸める (`f64::round` は 0 から遠いほうへ丸める)。Reverb のディレイの長さで使うので、`effects::round_to_int` に同じ計算を置いた。
- **FMA を止めた分の変化** (Mac、`--check-reinitialise` のダンプを移す前と比べて): Delay 最大 −138 dBFS、Chorus −137 dBFS、Reverb −129 dBFS、Phaser −115 dBFS。Phaser は全通過フィルターを帰還するので、丸めの差がほかより残る。
- **Pitch Shifter**: はじめは移さないことにしていた (中身が Signalsmith Stretch で、FFT ごと写すことになるため) が、あとで移した。ライブラリの使うところと FFT を 1 行ずつ写し、ビット単位で同じ。Web のページとヘルプ (`help/pitch-shifter/`) もある。経緯は [README.md](README.md) の「Pitch Shifter を Rust に移す」。

### 次のエフェクトを足す手順

1. `carve-core/src/effects/<名前>.rs` に音を書き、`cargo test` のテストを付ける。`NUM_PARAMS` は `K::parameters` の数。
2. `effects/mod.rs` の `PORTS` に足す (グラフがあれば `graphs` にも)。
3. C++ には説明だけの `K` (`src/kernels/<名前>/`。`info` と `parameters`、あれば `publishMeters`) を書き、`CMakeLists.txt` の `CARVE_KERNEL_SOURCES` に足す。
4. プラグインの `using` を `KernelPlugin<kernels::Ported<K>>` にする。
5. `carve-render --check-reinitialise` と `--check-signal-path` を回す。
6. 配置表を書き (上の「型を表に載せる手順」)、エフェクトのウインドウが `LayoutPage` になったことをスナップショットで確かめる (`carve-playground --story LayoutEffects`)。
7. `--dump-web-generators` で `generators.json` を更新し、`node check.mjs www/carve_web.wasm` (エフェクトが音を変えること、Bypass で元の音に戻ること、グラフが描けること) を回す。
8. ヘルプを書くなら `www/help/<名前>/index.html`。エフェクトのページは `<body data-type="carveFilter" data-source="carveWavetable" data-source-preset="Init: Init Saw">` のように、通す音源も書く。記事のボタンは `data-play="loop"` でループを鳴らす。
   - 2 つ目の音源も置ける: `data-source2` / `data-source2-preset` と、`data-source2-mix="into"` (1 つ目と一緒にエフェクトを通す。ドラムとキーボードを重ねた「曲」を EQ にかける) か `"beside"` (エフェクトのあとに素のまま足す。Ducker でよけさせるキック)。2 つ目のパートは `<script id="patterns2">` に、同じパターン名で書く。worklet が 2 つ目の `Player` を鳴らし、そのブロックを 1 つ目のバッファー (`cw_mix`) に写す。

### パラメーター以外のやりとり (2026-12-13、Compressor ほか)

Compressor、Bus Compressor、Limiter、4-Band EQ、Ducker も移した。この 5 つは、音とパラメーターのほかに、ホストとやりとりするものがある。

- **Rust**: `KernelEffect::process_with(channels, params, &Context)`。`Context` は、トランスポートとテンポ (`playing`、`time`、`bpm`)、ホストから渡す値 (`inputs`: Compressor のサイドチェインがつながっているか)、時刻つきのデータ (`events`: Ducker のキックのノート。時刻と 1 拍の秒数の組) を持つ。返す値は、ほかのエフェクトと同じ `meters` (上の「遅延とメーター」)。チャンネルは 3 つ以上でもよい (Compressor は 3 つ目をサイドチェインとして読む)。`process_with` を書かない型は `process` が呼ばれる。FFI はブロックの処理が `carve_fx_process_block` (`CarveFxBlock`) の 1 本で、あとは `carve_fx_meters` と `carve_fx_latency`。
- **アプリ**: メーターは `K::publishMeters` で書く。`Shared` からポートへ渡すもの (入力とイベント) と、C++ 側で計算してウインドウに見せるもの (Ducker の「最後のキックから何秒」) は、カーネルの中の `struct PortBridge` に書く (`numInputs`、`prepare`、ブロックの前の `before`、あとの `after`)。`KernelPlugin` の `Kernel` は、移した型でも C++ の `K` を指す (`kernels::DescriptionOf`。列挙や `settingsFor` をそのまま使うため)。
- **検査**: `--check-rust-ports` は、すべての型に 3 チャンネル (3 つ目はキックのようなバースト)、止めたり動かしたりするトランスポートを渡し、Compressor にはランダムなサイドチェインのスイッチを、Ducker にはノートを両側に同じに渡す。音に加えてメーターの値とレイテンシーもビット単位で比べる。
  - Bus Compressor の本体 (`fx::BusCompressor::process`) は Acoustic Drums と共有のヘッダーにあったので、`src/kernels/fx/InstrumentFx.cpp` に出して FMA を止めた。インラインのままだと、FMA を許した翻訳単位のコピーがリンクされることがある。
- **グラフの軸**: `GraphAxes::level` (入る dB と出る dB を同じ目盛りで。斜めの「そのまま」の線つき。コンプレッサーとリミッターの transfer) と `GraphAxes::time` (`timeGraph(name, 秒, low, high)`。0 から指定の秒数まで。Ducker の shape) を足した。アプリの `LayoutPage::Graph` と `layout.js` が同じ目盛りで描く。
- **アプリのウインドウ**: 4-Band EQ (取っ手つきの応答)、Bus Compressor (履歴つきの transfer)、Ducker (取っ手つきの形) は、もとの絵を上に残し、配置表のグラフは出さない (同じものを 2 度描かない)。EQ の絵の曲線は、Rust があれば `portGraph` から取る。Compressor と Limiter には絵がなかったので、配置表の transfer のグラフが出る。ゲインリダクションのメーターはアプリ側のまま。
- **Web**: worklet がブロックごとに `cw_set_transport` でループの位置を渡す。Web にはキックのノートがないので、Ducker は拍の頭 (4 つ打ち) をきっかけにする。Compressor のサイドチェインは Web では試せない (記事で説明し、Ducker のページを案内している)。

## まだやっていないこと

- Wavetable の取り込んだテーブル (`WAVETABLE_A` / `B` の子要素) は鳴らさない。ファクトリーテーブルの番号だけを使う。
- 移したエフェクトは 16 種類 (Bitcrusher、Low / High Pass、Distortion、Saturation、Overtop、Stereo Imager、Delay、Chorus、Phaser、Reverb、Pitch Shifter、Compressor、Bus Compressor、Limiter、4-Band EQ、Ducker)。これで自前のエフェクトは全部。Web のエフェクトは 1 つだけで、同梱のループ素材はない (音源はジェネレーター 2 つまで)。
- Web では、Compressor のサイドチェインに音を入れられない。Ducker は拍でしかきっかけを作れない。メーター (`KernelEffect::meters`) は Rust から返っているが、ページはまだ表示しない。
- `generators.json` がアプリと食い違っても、気づく検査はない。アプリ側 (パラメーター、プリセット、配置表) を変えたら `--refresh` すること。
- 表に載っているのは Drum Synth、Slate、Electric Bass、Modelled Piano、Modelled Bass、Acoustic Drums、Sampler、SF2 Player、Break、Modelled Voice と、移したエフェクト。Modelled Voice のアプリのパネルは、つまみが表から、その上の Character と鍵盤の歌詞が手組み (Web はフレーズのボタンを自前で出す)。Break の表も空 (「?」のための `helpPage` だけ) で、アプリの波形と切れ目の画面は手組み、Web はループのパネルを自前で出す。Sampler の表は Level だけで、アプリの Sampler と Drum Kit の画面は手組み。SF2 Player の表は空 (「?」のための `helpPage` だけ) で、アプリのフォントとプリセットの画面は手組み、Web は一覧を自前で出す。Acoustic Drums のアプリのパネルは、選んだパッドのつまみ (パラメーターではない) とコンプのメーターがあるので手組みのまま (表はパッドとコンプのつまみだけで、Web のパネルと「?」に使う)。Electric Bass のアプリのパネルは、取っ手をドラッグする絵でできているので手組みのまま (表は Web のパネルと「?」に使う)。Modelled Piano のアプリのパネルは、つまみが表から、その下の鍵盤が手組み。Modelled Bass も、つまみが表から、その下のネックの絵が手組み。Wavetable と Kick Designer の表は空 (「?」のための `helpPage` だけ) で、アプリの画面は手組みのまま。この 2 つは表で書けない値 (Wavetable のテーブルや Mod の行き先などのパラメーターでない選択、Kick Designer の歪みの段) を持つので、Web はパラメーターごとのスライダーで出す (`controls.js`。playground とヘルプのページで共通)。`--dump-web-generators` は、項目のない表をつまみのある型には書き出さない (書き出すと、空の表がスライダーの代わりに描かれるため)。ほかの型はまだ手で組んだパネル。

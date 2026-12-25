# carve-core: 検証メモ

Carve DAW のエンジン (tracktion_engine + JUCE) のうち、曲を鳴らすのに要る部分だけを Rust で小さく作り直せるかの実験。
まずはヘッドレスの書き出し (曲 → ノート → 楽器 → ミキサー → WAV) だけを作った。

曲 A〜H は手元の曲で、名前は伏せている。試験曲はリポジトリにあるサンプル曲。

## できたもの

```
src/song.rs          曲 (JSON): テンポ、トラック、クリップ (ループ可)、ノート
src/render.rs        オフラインレンダラ。512 サンプルのブロック、1 スレッド、サンプル単位のイベント
src/instrument.rs    楽器の trait (prepare / render)。te::Plugin の代わり
src/mixer.rs         トラックの音量とパン、マスター
src/wav.rs           32bit float WAV
src/instruments/     wavetable / drumSynth / gabberKick / testTone
songs/               デモ曲 (all-demo.json は全楽器)
```

```sh
cargo run --release --bin carve-core-render songs/all-demo.json out.wav
cargo test
```

**以下の記録に出てくる C++ との突き合わせは、もう無い。** 移し終えて音が落ち着いたので、2026-12-25 に C++ の参照カーネルと、
`carve-render` の `--check-rust-ports`、`--check-native-effects`、`--check-native-instruments`、`reference/` を消した。C++ だけが確かめていたことは
`cargo test` に移した (`tests/models.rs` ほか)。いまの音の守りは `cargo test`、`--check-core-export` の参照値、変更の前と後の WAV の比較。
歌い手の計画は、2026-12-25 に曲のノートのぶんも Rust に移した (`vocal_model/part.rs`、`score.rs`)。歌詞の読み (`vocal_model/lyric.rs`、
英語の辞書と音節は UTAU の歌い手と共用の `singing/english.rs`) も同じ日に移し、C++ の `VocalScore.cpp` と `EnglishLyric.cpp` はそれを呼ぶだけ。
UTAU の 1 ノートの合成 (`singing/utau.rs`) と高さの線 (`singing/pitch.rs`) も同じ日に移し、アプリ (`VoiceSynth.cpp`、`SungPitch.h`) と Web のページが
同じものを呼ぶ。`VoiceSynth.cpp` に残るのは、WAV の読み込みと、解析の使い回し。
ボイスバンクの読み取りと録音の選び方 (`singing/voicebank.rs`、かなとローマ字は `singing/kana.rs`)、ノートの並べ方 (`singing/layout.rs`)、英語 (ARPAsing) と韓国語のフレーズの割り付け (`singing/arpasing.rs`、`singing/korean.rs`、
両方の入口は `singing/phones.rs`) も同じ。C++ に残るのは、`Voicebank.cpp` のファイルを探すこと、文字コード、同じバンクの使い回しと、
`Arpasing.cpp`・`Korean.cpp`・`UtauLayout.cpp` の、JUCE の型との受け渡しだけ。
音ではないが、立ち絵の PSD の読み取りと合成 (`psd/`。グループ・マスク・クリッピング・合成モード、Display P3 から sRGB へ、PSDTool の `!` `*` `:flipx`) もここにある。

### Web で試す

Rust に移したジェネレーター (Wavetable、Drum Synth、Kick Designer、Slate) は、ブラウザーで鳴らしていじれる。
音色、パッチ、UI を素早く試すためのもの。`./run.sh --web` で開く。詳しくは [web.md](web.md)。

## 結果

### 音は C++ とビット単位で一致する

| 楽器 | C++ (`-ffp-contract=off`) と | carve-daw の出荷ビルド (FMA あり) と |
|---|---|---|
| Wavetable | 66/66 一致 (vDSP FFT 版、JUCE の fallback FFT 版の両方) | 最大 1e-7〜1e-6。FM warp だけ 1.3e-4 (-82 dB) |
| Drum Synth / Gabber Kick | 84/85 一致。残り 1 件は 5.7e-14 (下記。2026-12-13 に直した) | 54/85 一致、最大 2.4e-7 |

- C++ 側は carve-daw のソースを書き換えずにビルドしている。Drum Synth は本物の te::Plugin を Edit の中で作って `applyToBuffer` を呼んでいる。
- clang は arm64 で積和を FMA にまとめ、Rust はまとめない。出荷ビルドとの差はほぼすべてこれによる。つまり今の C++ の出力自体が、コンパイラの設定で変わる。
- Gabber の 1 件の差: carve-daw はステージを JSON 文字列で持ち、その JSON の小数は 15 桁に丸まる。Rust はこの丸めを再現しているので、プリセットや保存した曲とは一致する。違いが出るのは、作ったばかりのジェネレーターだけ。

### 速さは C++ と同じかやや速い (Apple Silicon、release)

| 負荷 | Rust | C++ (出荷) | C++ (FMA なし) |
|---|---|---|---|
| Wavetable bench (20.5 s、8 音 × ユニゾン、24dB フィルター) | 0.61 s | 0.64 s | 0.81 s |
| Drum Synth 60 s | 235 ms | 240 ms | 250 ms |
| Gabber のキック 16 本のオフライン生成 | 264 ms | 292 ms | 267 ms |

全楽器のデモ (19.6 s) は 0.54 s で書き出せる (約 36 倍速)。`unsafe` も高速化の工夫も使っていない。

### 規模

- 骨組み (曲・レンダラ・ミキサー・WAV・CLI): コード約 350 行。
- 楽器: Rust 約 3,400 行 (単体テスト込み) に対し、移植元の C++ も約 3,400 行 (空行・コメントを除く)。JSON の読み込みや、FFT (vDSP FFI と JUCE fallback の移植) は Rust 側で新しく足した分。

## Rust にして分かったこと

- **unsafe は FFT の FFI (`wavetable/fft.rs`) だけ**。シンセ本体にはない。C++ の「呼び出し側が生かしておく `const Table*`」は `Arc<Table>` に、`Voice*` は添字になった。
- **音声スレッドでの確保を機械的に検査できる**。debug ビルドでは `assert_no_alloc` を global allocator にしてあり、`render` の中で確保すると落ちる。carve-daw の `CARVE_REALTIME_SCOPE` + sanitizer と同じことが、ふつうの `cargo test` で済む。
- **借用で書き方が変わったのは 2 か所**: C++ のメンバー関数が `this` 越しに設定・乱数・ボイスを同時に触る箇所 (`renderVoice`、`renderVoiceSample`) を、構造体を分けて借りる形に直した。
- **C++ の未定義動作が見つかった** (今は通らない経路): 範囲外の `(int) std::floor` (`GabberKickDsp.cpp:192`) と、空のバッファでの `size - 1` (`GabberKickDsp.cpp:166`)。Rust ではどちらも動作が決まっている。
- **ビット単位で一致させるときの落とし穴**:
  - `f64::min`/`max` は NaN の扱いが `std::min`/`jmin` と違う。そのため C++ と同じ順で比べる補助関数を置いた。
  - LLVM は定数の引数の `powf` を `1/x` や `exp2f` に書き換える。これを避けるため、テーブル生成では `black_box` 越しに呼んでいる (`wavetable/util.rs`)。
- **気づいた挙動** (バグではないが知っておくこと):
  - Gabber Kick を 3 ms 以内に 3 回叩くと、真ん中の音がフェードなしで切れる (`GabberKickPlugin.cpp:251`)。
  - Wavetable のランダム LFO はシンセ全体で乱数を共有するので、値がほかのボイスの数と順番に左右される (`WavetableDsp.cpp:1155`)。

## 未解決・まだやっていないこと

- ~~Rust の出力が最適化レベルで変わる~~ (2026-12-11 に解決): Wavetable で、パンが動くと debug ビルドだけが最大 1.2e-7 ずれていた。
  - 原因: 同じ値の sin と cos を、release の LLVM は 1 回の `sincos` 呼び出しにまとめる (C++ の clang も同じ)。debug は別々に呼ぶ。Apple の `__sincosf_stret` は、`sinf`、`cosf` と最下位ビットが違うことがある。0〜π/2 の float のうち、sin で約 83 万個、cos で約 27 万個が違った。
  - 直し方: sin と cos を両方取る 4 か所 (Wavetable のパン、Gabber Kick と解析の係数、portable FFT の回転因子) で、`libm::sin_cos_f32`/`f64` を通して sincos を明示的に呼ぶ。最適化レベルによらず、release と同じ関数が呼ばれる。
  - 確かめたこと: release の出力が変わらないこと (Wavetable 67 ケース、Drums と Gabber Kick の比較表、サンプル曲の解析 JSON)。debug の出力が release と同じになったこと。C++ との比較が FMA なしの全ケースで一致したままであること。
- **OS をまたいだビット一致**: Rust も C++ も、sin/exp/pow は OS の libm を呼んでいる。Wavetable の FFT も、macOS は vDSP、それ以外は fallback を使う。どの OS でも同じビットを出すには、純 Rust の libm と、FFT を 1 本に揃えることが要る。
  - 今あるサンプル曲では、違いは 0.1 秒ごとの音量で 0.1 dB に届かない (`--check-core-export` と `--check-core-playback` が、どの OS も同じ参照と比べる)。以前 Back Room のドラムが最大 1.92 dB 違い、libm のせいとしていたのは、同じ拍の音の順番を `std::sort` に任せていたためだった (2026-12-25 に `src/sync/CoreSong.cpp` で直した)。
- **作っていないもの**: リアルタイム再生 (オーディオデバイス、トランスポート、ロックフリーなパラメータ変更)、`.carve` の読み込み、Wavetable の取り込みテーブル、テンポ同期の LFO、UI、VST3。
  - エフェクト、オートメーション (音量とパン)、オーディオクリップ、バス (グループとリターン、センド)、マスターのサイドチェインは、あとから入れた。
  - バスは tracktion のグラフと同じ順で処理する。合流点 (グループ、リターン、マスター) ごとに、入ってくる経路のレイテンシを一番遅いものに揃える。足す順は、遅延のない入力を元の順に、そのあとに遅延を入れた入力を元の順に並べたもの (tracktion の SummingNode が遅延ノードを入れた入力をリストの末尾へ回すため)。トラックの描画順もこの変換後のグラフをたどった順にする (4OSC の位相が描画順に左右されるので音に出る)。※ 2026-12-10 に carve-daw のパッチで乱数を 4OSC ごとに持たせたので、位相は描画順に左右されなくなった。順序は今もそのまま残している。
  - ミュートしたトラックでも、どこかのエフェクトがサイドチェインの音源にしていれば描画し、センドも鳴らす。tracktion がそうしている (`AudioTrack::processAudioNodesWhileMuted`)。
  - サイドチェインの信号は、それを聞くエフェクトの入力のほうが遅れている場合だけ遅延を入れて揃える。逆の場合 (音源のほうが遅い) は tracktion なら本線を遅らせるが、まだ真似していない。
  - オーディオクリップは、伸縮もループもしないものだけ。tracktion の WaveNodeRealTime と同じ手順で読む。サンプルレートが曲と違うファイルは libsamplerate の最高品質 sinc で変換する (`src/resample/`、BSD-2 の係数表を同梱)。
- 移植したのはジェネレーター 3 つ。残りの約 30 (Piano、BassModel、DrumModel、UTAU など) と、エフェクトはまだ。

## 見立て

- **DSP の移植は機械的にできる**。ビット単位で一致するところまで持っていけて、速さも落ちない。ジェネレーターを 1 つずつ移し、そのたびに `reference/` で C++ と突き合わせるやり方が通用する。
- **tracktion が実際に担っているもの**は、リアルタイム再生のグラフ、テンポマップ、オートメーション、プラグインのホスト、そして曲のモデル (ValueTree と undo)。今回の検証で置き換えたのは書き出しの経路だけ。次の山場はリアルタイム再生で、cpal による出力と、UI から音声スレッドへの状態の受け渡しがそれにあたる。
- **移行のしかた**: 一度に乗り換えるより、carve-core を C ABI の静的ライブラリにして、今の JUCE アプリからジェネレーターを 1 つずつ差し替えていくのが安全そう。src/kernels の境界がちょうどその単位になる。

## ロードマップ 1・2 の結果 (2026-12-09)

### 1. リアルタイム再生の土台
- `player.rs`: 再生・停止・シーク・ループと曲の差し替えを、ロックしないキューで音声スレッドに渡す。差し替えで外れた曲は UI スレッドに戻してから解放するので、音声スレッドではメモリの確保も解放もしない (debug ビルドでは検査している)。
- 書き出しも同じ Player を 512 サンプルずつ回す。作り直したあとも、デモ曲はすべて以前と同じビットで書き出される。
- **編集しながら鳴らす** (`Session`): 曲を読み直すたびに、いま鳴っている曲と比べて用意する。
  - id と楽器の設定が同じトラックは、楽器をそのまま引き継ぐ。鳴っているボイスも続く。
  - 設定だけが変わったトラックは、新しい設定を渡す。4 種類の楽器すべてがこれに対応している。
  - 種類が変わったときだけ楽器を作り直す。
  - 鳴っているノートは、新しい曲にも残っていれば鳴らし続け、消されていればその場で離す。音が鳴りっぱなしにはならない。
  - テンポの変化 (`tempoChanges`) を入れた。テンポが変わっても、再生位置は拍で保つ。
- テストは `tests/editing.rs` にある。どれも、わざと壊すと落ちることを確かめた。
  - 同じ曲を毎ブロック読み直しても、出力は 1 サンプルも変わらない。
  - 消したノートは離される。
  - Wavetable のつまみを動かしても、鳴っている和音は途切れない。
- Mac 実機の `carve-core-play` で 64 フレームのバッファ、負荷のピーク 7.6%、音切れなし。0.2 秒ごとに差し替えても問題なかった。
- iPad: アプリのビルドとインストールまで。実際の計測はまだ。

### 2. carve-daw に Rust の Wavetable をつなぐ
carve-daw のブランチ `carve-core-bridge` (ワークツリーは `.claude/worktrees/carve-core-bridge`) で、`-DCARVE_RUST_WAVETABLE=ON` を付けると、WavetablePlugin の中身が Rust 版になる。プラグインのパラメータ・状態・プリセット・エディタはそのまま使う。

| 項目 | 結果 |
|---|---|
| 本物のエンジンでの音 (`--audition-presets Wavetable`、52 プリセット) | FMA なしの C++ とは 52/52 がバイト一致。出荷版 (FMA あり) とは 0/52 |
| 出荷版との差 | 51 プリセットは -94 dBFS 以下。Bass: Growl は 0.42 (-7.6 dBFS)。ただし出荷版と FMA なし C++ の間にも同じ 0.42 の差があり、今の C++ 自体がコンパイラの設定で変わる |
| `applyToBuffer` の CPU 時間 (52 プリセットの合計) | 出荷 C++ 3.07 s、Rust 3.26 s、FMA なし C++ 3.87 s |
| `./run.sh --check`、`--check-signal-path`、`--check-note-offs` | 通る |
| RealtimeSanitizer | エラー 0 |
| ビルド | cargo のクリーンビルド 7 s。.rs を 1 つ直したあと、再リンクまで約 5 s |
| サイズ | carve-render を strip した状態で +1.8 MB (cpal を外したあと) |
| lldb | Rust のコードにブレークポイントを張れる。バックトレースも通る。変数を見るには debug=2 が要り、整形表示はない |
| iOS | アプリ全体が arm64 でビルドとリンクまで通る (署名・実機での実行はしていない) |
| Linux / Windows | 未対応。CI に Rust ツールチェーンを入れる必要がある。Windows は CRT を揃える必要もある |
| 量 | Rust の FFI と C++ のアダプター、合わせて約 400 行 |

### 分かった課題
- **基準のビルドを決める必要がある**: 出荷版の C++ は FMA によって出力が変わり、Feedback warp では耳でわかる差になる。移行するなら「FMA なしで一致」を基準にするか、許容誤差で比べるかを決める。
- **テーブルが二重になる**: エディタが C++ のテーブルを描くので、両方の言語でテーブルを持つ (32 フレームのテーブル 1 つで約 2.6 MB)。エディタの描画も Rust のデータを読むようにすれば解消する。
- **ブロック境界への依存**: Wavetable の出力は、ブロックをどこで区切るかで変わる (C++ も同じ)。比べるときはブロック境界を揃える。

## ミキシング解析 (試作)

`carve-core-analyze <song.json> [--json]` で、トラックごとの出力 (ステム) を付けて書き出し、ミックスで見るべきところを出す。

- **クリッピング**: マスターと各トラックで、フルスケールを超えた区間を小節.拍で出す。トラックの場合は、その直前 1 拍以内に始まったノートも出す。
- **低音域のかぶり**: sub (20–60 Hz)、low (60–120 Hz)、low-mid (120–250 Hz) の帯域ごとに、50 ms 単位で各トラックのレベルを測る。2 つのトラックがどちらも -48 dBFS 以上で、差が 6 dB 以内の区間を「かぶり」として出す。
- ステムは Player の `process_with_stems` が書く。ミックスはステムを付けない書き出しとビット一致する (テスト済み、デモ曲 3 つも変更前と `cmp` で一致)。
- all-demo (19.6 秒) は、ステム付きの書き出しが 0.55 秒、解析が 0.04 秒。編集のたびに裏で曲全体を測り直せる速さ。
- 判定の閾値は仮。かぶりの判定はレベル差だけで、聴感上のマスキングのモデルではない。

### carve-daw の中で (2026-12-10)

- C インターフェイス `carve_analysis_new` / `_run` / `_free` (`src/ffi_analysis.rs`、宣言は `include/carve_engine.h`)。楽器を作る準備と破棄はホストの UI スレッドで、書き出しと計測は別のスレッドでできるよう 3 つに分けた。レポートは `carve-core-analyze --json` と同じ JSON で、トラックの id も入る。
- carve-daw のブランチ `carve-core-bridge` に「Mix Check」ウィンドウを足した (ロゴのメニュー)。開いている間は、編集が 0.6 秒止まるたびに曲を測り直す。行をクリックすると、その位置に再生位置が移る。`carve-render --core song.carve out.json` でも同じレポートを書ける。
- 実際の曲で計った時間 (Apple Silicon): 4 トラックの試験曲は準備 0.15 秒 + 計測 0.04 秒。3 分前後のユーザー曲は準備 0.6〜0.9 秒 + 計測 1.8 秒。準備 (解析用の Edit を作り、プラグインを用意する) は UI スレッドで走るので、その間 UI が止まる。
- → UI の止まりを減らした (2026-12-10)。準備の内訳 (曲 A): 曲を Edit に同期 (プラグインを作る) 724 ms、プラグインの初期化と前置きの無音の書き出し約 400 ms (うち Pianoteq 224 ms、最初の 4OSC 136 ms)。二つ手を入れた。
  - 前置きの無音の書き出しと、外部プラグインに無音を流して落ち着かせる処理を、ホストの prepare から最初の render に移した。これで書き出しのスレッドで走る。結果はバイト単位で変わらない。
  - Mix Check は解析用の Edit を作り直さず、使い回す。曲は前回との差分だけ同期され、プラグインも作り直さない。2 回目からの準備は、試験曲で 270 ms → 5 ms、曲 A で 1215 ms → 4〜14 ms。1 回目 (ウィンドウを開いたとき) は今までどおりかかる。
  - 使い回すには、プラグインが前の書き出しの状態を持ち越さないことが要る。initialise は再生中のグラフの作り直しでも呼ばれ、音をつなぐために状態を残すので使えない。そこで `reset()` を「新しいインスタンスと同じ状態に戻す」ものと決め (tracktion は MIDI パニックでしか呼ばない)、解析のホストが書き出しの前に呼ぶようにした。carve-daw に `carve-render --check-reinitialise` を足した。全楽器と内蔵エフェクトを、新品・reset し直したもの・2 つ目の新品で鳴らし、サンプル単位で比べる。最初は 7 種類が引っかかった: 4OSC (ボイス、パラメーターの平滑化、内蔵リバーブ)、Wavetable (乱数・LFO・ボイス)、Drum Synth (ノイズの乱数とボイスの位相)、Vocal Model、tracktion の Reverb (平滑化したゲイン)、Modelled Drums (時刻で乱数を作るので直さない)。Modelled Drums 以外は直した (tracktion 側は `patches/tracktion-reset-starts-over.patch`。4OSC と Reverb を自前に置き換えたので、2026-12-12 に消した)。
  - 使い回した Edit での解析は、新しい Edit での解析とバイト単位で一致する。3 回続けて測っても、間に音量を変える編集を挟んでも同じだった (試験曲)。曲 A も自前の楽器のトラックは一致する。Vital (外部) だけが ±0.03 dB 揺れる。
- **手元の曲での突き合わせ** (2026-12-10、carve-daw の `scripts/compare-core-render.py`、48 kHz)。サンプル曲 4 曲とユーザーの曲 19 曲で、carve-core に渡せずに外したトラックは 0 本。
  - 13 曲は tracktion の 24 ビットの丸め以下で一致した。
  - 6 曲は -118〜-129 dBFS の差。外部プラグイン (Pianoteq、Passo Akapane など) と、いくつかのドラムのトラック (原因はまだ見ていない)。
  - 曲 G は Modelled Drums (時刻で乱数を作る。直さないと決めた)。
  - 曲 F の Gabber Kick (-82 dBFS) と Vocal (-91 dBFS) の差は、マスタリングのチェーンにある Ozone (外部プラグイン) が原因だった。外すと曲全体が一致する。楽器の出力、ノート、キックの元の音は両方で同じだった。Ozone はどちらのエンジンでも毎回同じ音を出すが、ホストからの渡され方 (ブロックの区切りなど) で出力が少し変わるらしい。中身は追えないので、ここまでにした。
- **分かっていないこと**: 曲 A の The Legend (Synapse Audio、VST3) は、手元でビルドした carve-daw では鳴らない。アプリでの再生でも、`carve-render` でも、Mix Check でも無音になる。/Applications の 0.33.0 (リリース版) では鳴る (ユーザー確認済み、2026-12-10)。今回の変更より前の main のビルドでも無音なので、解析の不具合ではない。
  - 曲に保存された音色を外しても無音だった。
  - 次の点はリリース版と同じ: CPU アーキテクチャ (arm64)、ad-hoc 署名、エンタイトルメント (なし)、JUCE と tracktion の版。
  - プラグインのバイナリには「シリアル番号が見つからない」「デモ期間が終わった」という文言がある。ホストの何かを見てデモ扱いにしているのかもしれない (推測)。
  - 一旦追わない。Pianoteq 8 は曲の中が空なので、無音で正しい。
  - 前の版で「同じ Edit の 2 回目には -10 dB 前後で鳴った」と書いたのは、一時的な計測コードの取り違えだった。
- 帯域の表を足した (2026-12-10、`src/spectrum.rs`)。Tonal Balance と Low End Balance の土台になる。
  - マスターと各トラックについて、10 帯域のパワーを、曲全体と小節ごとに出す。
    - 帯域の境目は 20/60/120/250/500/1k/2k/4k/8k/16k/20k Hz。下の 3 つは、重なりの判定に使う帯域と同じ。
    - 値は 1 オクターブあたりの dB。ピンクノイズが平らに出る。
  - 帯域ごとに 3 つの値を出す: 各トラックの割合 (`share`、トラックのパワーの和に対する割合)、サイドとミッドの比 (`side_db`)、小節ごとの値 (`bars_db`)。
  - 8192 点の FFT (vDSP) を、ハン窓で半分ずつずらして測る。トラックごとに 1 スレッドで並べる。
  - 時間: 19.6 秒のデモ曲で、解析全体が 0.05 秒。
  - carve-daw の Mix Check に 2 つ出した: マスターの帯域バランスの曲線 (帯域ごとに、トラックの割合を色の帯で示す)、低域の行 (帯域ごとにどのトラックが占めているかと広がり。サイドがミッドの -12 dB を超えると警告)。
  - 小節ごとの値は、まだ画面で使っていない。
  - 低域 3 帯域の細かい時系列 (`low_db`) も足した。25 ms ごとに、前後 50 ms の RMS を出す。マスターとトラックごと。3 分前後の曲でも JSON は 200 KB ほど。Mix Check では、帯域を切り替えて線グラフで出す。ホイールで 1 秒幅まで拡大でき、キックの一打ごとの山や、サイドチェインでベースが下がる谷が見える。低域の重なりの行をクリックすると、その区間と帯域に寄る。
- **エフェクトの手前の音から書き出し直す** (2026-12-10、`player.rs` の `Dry`、C の `carve_analysis_capture_dry` / `_take_dry` / `_replay_dry`)。ミックスのつまみを回したときに、楽器を鳴らさずに数十 ms で測り直すための土台。
  - 全部の書き出しのときに、各トラックの楽器とオーディオクリップの音 (エフェクトの手前) をとっておける。次の書き出しでは、楽器の代わりにその音を流す。エフェクト、フェーダー、バス、マスターはふつうに通る。
  - 設定が同じなら、全部書き出したものとサンプル単位で一致する。実際のエフェクトのつまみを回したあとも、全部書き出し直したものと一致する (carve-daw の `carve-render --check-dry-replay`)。外部プラグインのように、全部の書き出しを 2 回しても揃わない信号は比べられない。
  - 速さ (Apple Silicon): 曲 A (33 秒、6 トラック) は全部の書き出し 1690 ms に対し 65〜69 ms、曲 B (31.9 秒、5 トラック) は 1790 ms に対し 26〜35 ms。準備も約 400 ms から約 3 ms になる。測る側 (帯域と低域の時系列) が 100〜130 ms で、いまはこちらが重い。
  - メモリ: ステレオの float で 1 トラック 1 分あたり約 20 MB (曲 A で 66.6 MB)。512 サンプルのブロックで見ると、無音のブロックが曲 A で 57%、曲 B で 20%。
- **変わったトラックだけ書き出し直して測る** (2026-12-11、`Arrangement::replay_changed`、`analysis::analyse_reusing`、C の `carve_analysis_replay_changed`)。
  - 書き出しのときに、エフェクトの手前の音に加えて、各トラックのフェーダー後の音もとっておく。次の書き出しでは、変わったと印を付けたトラックと、そのトラックをサイドチェーンで聞くトラックだけを書き出し直す。ほかのトラックは、とっておいた音を写す。バスとマスターは毎回通る。
  - 写したトラックは測り直さず、前回の測定を使う。測り直すのは、書き出し直したトラックとマスターだけ。トラック同士を比べる計算 (割合、低域の取り合い) は毎回やり直す。
  - 印を付ければ、全部書き出して全部測ったものと、サンプル単位でも JSON でも一致する (`tests/hosted.rs`、carve-daw の `--check-dry-replay`)。印を付け忘れたトラックは古い音のまま出る。遅延が変わって長さがずれたときは、写さずに全部書き出し直す。
  - つまみ 1 つでの書き出しと計測: 曲 C は 100 + 60 ms から 73 + 35 ms、曲 D は 236 + 87 ms から 117 + 40 ms。残りの測定はほぼマスターの分。
- **WAV 以外の音声クリップ** (2026-12-11、carve-daw の `CoreRender.cpp` の `wavFor`)。carve-core は WAV しか読まないので、ブリッジが tracktion と同じ JUCE のリーダーでデコードし、32 ビット float の WAV にしてキャッシュに置く (元ファイルのパス・大きさ・更新時刻で引く)。これで WAV 以外のクリップがあるトラックも外れなくなった。
  - 曲 C のクリップを各形式に変えて比べた。AIFF は tracktion と一致した。FLAC と CAF は AIFF とビット単位で同じ音になった (中身が同じなので、これが正しい)。
  - tracktion は圧縮形式 (AIFF と WAV 以外) をバッファ付きのリーダーで鳴らす。同じファイルの 2 つ目以降のクリップが AIFF のときと最大 -10.6 dBFS ずれる。このため、これらの曲は比較スクリプトでは「違う」と出る。tracktion が作るプロキシは裏で書いている途中のことがあるので使わない。
- **carve-core がまだ扱わないもの** (2026-12-11 時点)。どれも Carve の画面からは作れず、手元の曲にもない。別の手段で作られた曲に備えて、見つけたらそのトラックを外して理由を出す。
  - モジュレーター (LFO): モデルとシンクはあるが、作る UI がない。既定の同期は free で、tracktion でも位相が Edit を開いてからの経過で決まるため、合わせる基準がない。
  - 音声クリップのループ・フェード・伸縮・逆再生・クリップごとの音量、MIDI クリップのループ: ClipSync はクリップを置くだけで、これらを設定しない。
- **とっておく音は無音のブロックを省く** (2026-12-11、`kept.rs` の `KeptSignal`)。512 サンプルごとに、両チャンネルとも全サンプルが +0.0 のブロックは持たない。読み出すと同じビットが返る。
  - エフェクトの手前とフェーダー後を合わせた量が、全部持つ場合の 43〜80% になった (曲 A 133 → 57 MB、曲 C 120 → 69 MB、曲 B 107 → 86 MB)。
  - f16 にはしない。値が丸まり、書き出し直したものが全部の書き出しとビット単位で一致しなくなるため。リバーブの尾のように小さな値が続く部分も、同じ理由で無音扱いにしない。
  - C の読み出しは、ポインタを渡す `carve_dry_track` から、写し取る `carve_dry_length` / `carve_dry_read` に替えた。`carve_dry_bytes` で持っている量が分かる。
  - レポートに `timing` (書き出しと計測のミリ秒) を足した。`carve_analysis_stem` で、測ったあとのステムとミックスを読める。
  - carve-daw の `carve-lab` (試作アプリ) がこれを使って、つまみを回すたびに低域の取り合いとダイナミクスを描き直す。
- ~~同じ曲を測り直すと結果が少し変わる~~ → 直した (2026-12-10)。4OSC の開始位相の乱数を、プロセス全体で 1 本からプラグインごとに 1 本に変えた (carve-daw の `patches/tracktion-deterministic-osc-phase.patch`。4OSC を Slate に置き換えたので、2026-12-12 に消した)。シードは以前と同じ 2 なので、4OSC が 1 台の曲は前とビット単位で同じ音になる。2 台以上の曲は 2 台目から位相が変わる。同じプロセスで別の Edit を先に解析しておいても、2 回目の解析の JSON は 1 回目とバイト単位で一致した (試験曲 2 曲と曲 A)。曲 B は Pianoteq 8 (外部プラグイン) だけが 10⁻⁶ dB ほどずれた。外部プラグインの決定性はこちらでは保証できない。

### M2: carve-core で再生する (2026-12-12、#167)

- 設定画面の「試験中の機能」のスイッチ (次の起動にも残る)、または起動時の環境変数 `CARVE_CORE_PLAYBACK=1` で、carve-daw は tracktion の再生グラフを使わず、carve-core で JUCE のオーディオデバイスに鳴らす (`src/sync/CoreRender.h` の `CorePlayback`)。楽器とエフェクトは、EditSync が作った本物の Edit のプラグインをそのまま使う。スイッチは再生中でも効き、再生位置とループを引き継ぐ (切り替えた瞬間は、鳴っている音が途切れる)。
  - トランスポートは `src/app/Transport.h` の窓口を通す。TransportBar、再生位置、シークはこれを見るので、どちらのエンジンでも同じに動く。
  - 編集は、EditSync が同期を終えるたびに (`EditSync::onEditChanged`) 1 メッセージ周期に 1 回まとめて曲を渡し直す。変わっていない楽器・エフェクト・オーディオクリップは、鳴っている状態のまま引き継ぐ。
  - `Instrument::locate` / `Effect::locate` を足した。シークやループで飛んだあと、ホストのプラグインが曲の位置を知るため。
- 引き継ぎで足したもの:
  - フェーダーは、前の版のゲインから新しいゲインへ 50 ms かけて移る (tracktion のフェーダーと同じ平滑化)。書き出しは今までどおり動かない。
  - サイドチェーンの遅延バッファと、オーディオクリップの再生器 (リサンプラーの履歴) も引き継ぐ。前は差し替えのたびに作り直していて、クリップのある曲 (曲 C) で差し替えた瞬間に音が変わっていた。
  - WAV は前の版が読んだものを使い回し、差し替えのたびに読み直さない。
- `carve-render --check-core-playback [song.carve]` で確かめる。hosted デバイスで鳴らして、次を見る。
  - tracktion の再生と同じサンプルが出る。
  - 再生中に同じ曲を渡し直しても 1 サンプルも変わらない。
  - 再生中にフェーダーを動かすと、動かした後だけ変わる。
  - ループの範囲から出ない。
- 結果: サンプル曲 4 曲と、手元の曲 C、D、E、B は全項目が通る。tracktion の再生とビット単位で一致し、外部プラグインのある曲 B も -130 dB 程度の差に収まる。曲 F だけは、tracktion との比較で -32 dB の差が出る。マスタリングの Ozone (外部プラグイン、遅延 9465 サンプル) が原因とみている。
- tracktion の食い違い: 遅延のあるトラックをミュートしたとき、tracktion の再生はそのトラックの遅延を数えたまま、書き出しは数えない。carve-core は書き出しに合わせている。このため、ミュートと遅延が重なると、tracktion の再生と数サンプルずれる。
- まだのもの: ~~MIDI キーボードでの演奏と録音~~、~~マスターのメーター~~、~~再生位置の遅延補正~~、~~大きな曲での渡し直しの時間~~ (どれも下で済んだ)、iPad。
- 44.1 kHz でも確かめた (アプリの出力デバイスが 44.1 kHz だったため。検査の既定は 48 kHz、512 サンプル)。曲 H は 44.1 kHz、512 サンプルで曲の終わりまで tracktion の再生と -129 dB 以内で一致し、ボーカル (UTAU 2 トラック) だけを鳴らすと 1 サンプルも違わなかった。
  - carve-core の出力はブロックの大きさ (128、512、1024) で 1 サンプルも変わらない。tracktion の再生は 1024 にすると、512 のときから -27 dB ずれる (曲 H)。
  - サンプル曲の Back Room は、44.1 kHz だとヒットのいくつかが tracktion と 1 サンプルずれる。96 BPM の拍が 44.1 kHz ではサンプルの途中に落ち、丸め方が違うためとみている。48 kHz では一致する。
  - 検査の弱点: tracktion との位置合わせを曲の頭 1 秒で探すので、頭が無音の曲 (ボーカルだけ、など) では探す範囲の端を選んで「失敗」と出る。
- 速さ: 同じ hosted デバイスで 30 秒ぶん鳴らしたときの、音声処理の時間 (44.1 kHz、1 回ずつ)。ほとんどの曲で ±15% の範囲に収まり、曲 H だけが 4 割ほど軽い。時間の大半は楽器とエフェクトの中身で、それはまだ tracktion のプラグインをそのまま呼んでいるため、carve-core に替わった部分 (ミキサーとグラフ) の分しか変わらない。tracktion がグラフを複数のスレッドで回している分は、この経過時間には表れない。

  | 曲 | 512 サンプル: tracktion → carve-core | 128 サンプル: tracktion → carve-core |
  |---|---|---|
  | Neon Streets | 521 → 412 ms | 1271 → 1258 ms |
  | Boom Bap | 413 → 316 ms | 1125 → 958 ms |
  | Slow Bloom | 924 → 775 ms | 2539 → 2237 ms |
  | Back Room | 593 → 623 ms | 1631 → 1669 ms |
  | 曲 H | 664 → 390 ms | 1286 → 1073 ms |
  | 曲 C | 756 → 792 ms | 2403 → 2271 ms |
  | 曲 D | 1104 → 1069 ms | 2976 → 3335 ms |
  | 曲 E | 547 → 493 ms | 885 → 823 ms |
  | 曲 B | 1684 → 1685 ms | 3601 → 3850 ms |

- アプリの大きさ: `CARVE_RUST_WAVETABLE` をオフにしたビルドは変わらない (設定のスイッチも出ない)。Mac の DMG はオンにした (段階 1 の 6)。オンにすると、Rust の部分はコード約 1.24 MB、データ約 0.13 MB。C++ 側の橋渡しとシンボルを足して、2〜3 MB 増えると見ている。

### ライブの MIDI と録音 (2026-12-12、段階 1 の 1・2)

- MIDI キーボード、パソコンのキーボード、画面のキーボード、ピアノロールで鳴らす音 (ガイドの音)、ドラムのパッドの試し打ちが、carve-core の再生中も鳴る。
  - carve-core に `carve_engine_live_note` を足した (`Controller::live`、`Session::live`)。生成器の id で決まるトラックの楽器に、次のブロックの頭で鍵盤を押す・離す。止まっていても鳴る。
  - 押した鍵盤は、曲の音符ではなくプレイヤーが持つ。停止、シーク、ループの折り返しでは離さず、離す操作で終わる。編集で曲を渡し直しても、楽器を引き継ぐトラックではそのまま鳴り続ける。
  - 押した・離したのと同じブロックで新しい版の曲が届いた場合、それまでに楽器へ送るはずだったもの (鍵盤、離す音) は、楽器を引き継いだ新しいトラックに移す。前の版に残すと、離した鍵盤が鳴ったままになる (テストで確かめた)。
  - ガイドの音は tracktion の `playGuideNote` と同じにした。新しい音の前に鳴っている音を止め、100 ms 後に離す。
  - `MidiInputController` は、もう一つのエンジン (`OtherEngine`) を渡されると、鍵盤をそちらに送り、録音はそちらの再生位置で行う。これで carve-core の再生中も MIDI の録音ができる。
- 不具合を直した: 止まっているあいだも、オーディオクリップが再生位置の 1 ブロックぶんを毎ブロック繰り返して鳴らしていた (オーディオクリップの上で止めると、ブーという音が出続ける)。止まっている間は鳴らさない。曲 C で見つかった。書き出しは常に再生中なので変わらない。
- `--check-core-playback` に足した検査:
  - 止まっていれば何も鳴らない。
  - 止まっているときに押した鍵盤は、そのブロックから鳴り、離すと終わる。
  - 再生中に押した鍵盤は、そのブロックから曲に重なる。
  - サンプル曲と手元の曲 B、C、D、E、H で通った。ただし「離すと終わる」は、最初の生成器の音が長く伸びるときしか見分けられない (ドラムの音はどのみち消える)。
- 試していないこと: 実際の MIDI 機器とアプリでの録音は、ハーネスでは動かしていない。

### メーター (2026-12-12、段階 1 の 3)

- carve-core の再生中も、Mixer のトラック・グループ・Master のメーターと、トランスポートバーの Master のメーターが動く。
  - carve-core は、ブロックごとにトラック (フェーダーの後、遅延の前)、バス (フェーダーと遅延の後)、Master (出ていく音) のピークを左右別に貯める (`Peaks`)。オーディオスレッドは原子的に最大値を書くだけで、ロックも確保もしない。UI は `carve_engine_take_peaks` で読み、読むと 0 に戻る。ミュートしたトラックは配置に無いので、読むと「無い」(1) が返る。
  - Master は Mixer とトランスポートバーの 2 か所で読むので、`CorePlayback::takePeaks` が読み手ごとにピークを貯める。どちらのメーターもすべてのピークを見る。
  - 表示は tracktion のときと同じ `LevelMeterView` で、落ち方も同じ。
- `--check-core-playback` に足した検査: Master のメーターが拾った最大値が、デバイスに渡した音の最大値とビット単位で一致する。2 つ目の読み手も同じ値を見る。鳴っている生成器のメーターが動く。
- 設定画面の説明文から制限の話を消し、「音がおかしいときは、オフにしてください」にした。
- 検査の揺れ: 曲 B (Pianoteq 入り) の「差し替えても変わらない」は、許す差を「もう一度鳴らしたときの差」1 回ぶんで決めているので、たまに落ちる (-132.5 dB に対して -135.0 dB)。回し直すと通る。外部プラグインの揺れで、carve-core の差ではない。

### 再生位置の遅延補正と渡し直しの重さ (2026-12-12、段階 1 の 4)

- 再生位置の表示は「いま聞こえている音が曲のどこか」になった。描いた位置からエフェクトの遅延ぶん後ろで、tracktion の `PlayHeadPositionNode` と同じ考え方にしている。
  - 再生を始めたときと位置を飛ばしたときは、その音が届くまで (遅延ぶん) 飛んだ先で止まって見える。ループで戻ったときは止めず、戻った位置から続けて見える。
  - carve-core の `Player` が、出した音の数と「その時点で曲のどこを描いていたか」の印を 64 個まで持つ。印は、始めたとき・飛ばしたとき・ループで戻ったときに付ける。`Status::audible` がそこから聞こえている位置を出し、`carve_engine_position` はこの値を返す。
  - 止めると、曲の位置は聞こえていたところに戻る。次の再生はそこから始まる (tracktion の transport と同じ)。
- 検査: `tests/hosted.rs` に遅延 1000 サンプルのエフェクトで始め・飛ばし・ループ・止めを確かめるテストを足した。`--check-core-playback` には「表示位置が、描いた位置から遅延ぶん遅れる」を足した。手元の曲 (遅延 96〜192 サンプル) で、ずれは 0 サンプル。

- 渡し直しの重さ: `--check-core-playback` の「フェーダーを動かす」検査で、UI スレッドが `CorePlayback::load` を待つ時間を出すようにした。いちばん大きい曲 H でも、編集後の渡し直しは最大 3.0 ms。最初の読み込みは 31〜370 ms (曲 B は Pianoteq を作るので 370 ms)。
  - プラグイン (4OSC やコンプなど) は、carve-core には「どのプラグインか」しか渡さず、tracktion のインスタンスをそのまま鳴らしている。ノブを回しても渡し直しは起きない。渡し直しが起きるのは、音符・フェーダー・並びなど曲の形が変わる編集だけ。
  - 今のところ直すところは無い。段階 2 でプラグインを carve-core 側に書き直したら、ノブの変更が渡し直し (`apply_update`) になるので、そこで測り直す。
- 曲 G は、`--check-core-playback` の 4 項目 (tracktion と同じ・差し替えても同じ・フェーダー・停止中の無音) で落ちる。原因は Modelled Drums。音符が無くても -61.6 dB のノイズを出し、ラウンドロビンが時計で決まるので毎回の音も違う。carve-core の差ではない (各生成器のメーターで突き止めた)。Modelled Drums は外すと決めたので、直さない。

### Mix Check と再生の取り合い (2026-12-12 に直した)

- carve-core のプラグインのホスト (`CoreRender.cpp` の `Host`) は、プロセスに 1 つしかない。再生中に Mix Check が解析を用意すると、ホストの「再生用」の印が「書き出し用」に替わり、次に曲を渡し直すまでそのままになっていた。
  - その間、鳴っているプラグインは書き出しの文脈 (`isRendering`、停止中も再生中扱い) で呼ばれていた。
  - 渡し直しで捨てるインスタンスは、書き出しの後始末 (`baseClassDeinitialise`) をしていた。その時点で、プラグインは新しいインスタンスが鳴らし続けている。
- 直し方: 「再生用か」をインスタンスごとに作ったときに覚えさせ、ホストの印は読まないようにした。
- `--check-core-playback` に「再生中に解析を用意して走らせても、1 サンプルも変わらない」を足した。直す前は、サンプル曲の 4 曲目で -49 dB ずれて落ちる。

### 書き出し・バウンスと再生の取り合い (2026-12-12 に直した)

- 書き出しとトラックのバウンスは、まだ tracktion の `te::Renderer` で、メインの Edit のプラグインを鳴らしている。carve-core の再生も同じプラグインを呼ぶ。止まっていても、鍵盤の音のためにブロックごとに楽器を呼んでいる。そのため、スイッチがオンの間に書き出すと、2 つのスレッドが同じプラグインを同時に呼んでいた。
- 直し方: 書き出しとバウンスで描いている間は、carve-core をデバイスから外して止める (`CorePlayback::setSuspended`)。曲の渡し直しも、プラグインを準備するので待たせる。終わったら戻して、曲を 1 回渡し直す。
- `--check-core-playback` に「外している間は無音で位置も動かず、戻すとまた鳴る」を足した。
- 段階 1 の 5 (書き出しそのものを carve-core で描く) は、下の「書き出しとバウンスを carve-core で」で済んだ。

### 書き出しとバウンスを carve-core で (2026-12-12、段階 1 の 5)

- carve-core で再生しているときは、書き出しの画面 (ミックス、ステム) とトラックのバウンスも carve-core で描く。
  - `sync::CoreExport` が、tracktion の `te::Renderer::Parameters` をそのまま受け取る。`applyPreroll` で前に延ばした範囲を、tracktion と同じ float の WAV (BWAV の開始位置つき) に書く。そのあとの切り詰め、正規化、形式の変換は `finishPreroll` で、tracktion のときと同じ道を通る。
  - `app::RenderJob` が、tracktion の `RenderTask` と `CoreExport` のどちらかを持つ。書き出しの画面と `TrackBouncer` はこれを使う。carve-core に渡せないもの (`toCoreSong` の `skipped`) がある曲は、ログに理由を書いて tracktion で描く。
  - `tracksToDo` は、曲を削って表す。含まれるトラック、含まれるグループに流れ込むトラック (tracktion のグラフもグループが元のトラックを引き込む)、含まれるバスだけを残す。外したリターンへのセンドは消す。マスターのプラグインを使わないときは、マスターのエフェクトを外し、マスターのフェーダーを 0 dB にする。
  - tracktion の描き方に合わせたこと: 範囲の手前の「前置きのブロック」(半分は止めたまま、半分は曲を進めて鳴らす)、ブロックの区切り (`blockSizeForAudio` のグリッド)、出力の遅延を前から捨てる長さ。
  - 再生と同じプラグインを使うので、書き出しの前後で扱いを決めた。
    - 書き出しのインスタンスは、自分の分も `baseClassInitialise` で数える。数がずれないので、書き出しが終わってもプラグインは初期化されたまま残る。前は、再生が初期化したプラグインを書き出しが `deinitialise` していた。
    - 書き出しのレートとブロックの大きさで初期化する。前は、再生のレートのまま残り、再生と違うレートで書き出すと音程がずれていた。
    - 再生が持っているプラグインは、書き出しの前に `deinitialise` と `initialise` で新品と同じ状態にする。書き出しのあとは、再生のレートとブロックの大きさに戻してから、同じようにする。こうすると、再生の続きの状態が書き出しに入らず、書き出しの残り (声、リバーブの尾) も再生に出ない。
    - `reset()` だけでは足りない。再生が持ったまま `reset()` だけで始め直すと、9 種類が新品と違う音になる: Acoustic Drums、Piano、Bass Model、Bus Compressor、Overtop、Delay、Pitch Shifter、tracktion の Chorus と Phaser。段階 2 でプラグインの型を作るときに、`reset()` で始め直せるようにする。
  - バウンスは、始めるときの曲を読む。前はバウンサーを作ったときの曲を持っていたので、別の曲を開いたあとのバウンスが前の曲を描いていた。
  - パターンの試聴中のバウンス (Edit だけにある曲) は、carve-core が曲を読まないので tracktion のまま。
- carve-core に足したもの:
  - **再生の開始やシークで、鳴っている途中の音符を打ち直す** (`player.rs` の `strike_held`)。tracktion の MIDI クリップは、再生の開始とシークのたびに、その位置で鳴っているはずの音符を 0.1 ms 後に打ち直す (`MidiNodeHelpers::createMessagesForTime`)。その前に、そこまでのピッチベンド、コントローラー (番号順)、プログラムを送り直す。carve-core はこれまで打ち直さなかったので、曲の途中からの書き出しで長い音 (パッド、ベース) が欠けていた。再生でも同じで、途中から再生すると鳴り始めが tracktion と違っていた。
    - 音符の組み方は JUCE の `updateMatchedPairs` に合わせた。鍵盤とチャンネルで組み、同じ鍵盤の次のノートオンでも前の音符は終わる。同時に 2 回打った鍵盤は、1 回だけ打ち直す。打ち直す順は、打った順。
    - 送り直すコントローラーの値は、`schedule` で、チャンネルと種類ごとの時刻順の列に分けておく。音声スレッドでは、列ごとに二分探索するだけで済む。
    - 停止すると、再生位置は聞こえている位置 (出力の遅延の分だけ手前) に戻る。このとき、イベントを読む位置も戻す。戻さないと、再生を続けたときに打ち直した音符の離す音がもう過ぎていて、鳴ったままになる (テストで確かめた)。
    - ループの折り返しでは打ち直さない。tracktion も、折り返しがブロックの頭に来たときしか打ち直さない。
    - (N)RPN とバンクセレクトは、ほかのコントローラーと同じに最後の値だけ送る。JUCE はこれらを特別に扱うが、Carve の曲にはまだ出てこない。
  - **曲にないトラックを聞くサイドチェーンは、無音を聞く** (`Side::source` が `None`)。前は、サイドチェーンなしのエフェクトとして動いていた (コンプレッサーなら自分の音でかかる)。ステムで音源のトラックを外すと起きる。tracktion のグラフは、描かないトラックを無音として渡す。
- `--check-core-playback` に「再生を止めて書き出した (44.1 kHz と 48 kHz) ファイルは、誰も鳴らしていない Edit からのものと同じで、そのあと続けて鳴らした音はどちらのレートでも同じ」を足した。直す前のコードでは、4 曲とも落ちる。
- `carve-render --check-core-export [song.carve]` で確かめる。書き出しの画面と同じ設定 (48 kHz、512 サンプル) で tracktion と carve-core に描かせ、ファイルをサンプル単位で比べる。比べるものは、ミックス、曲の途中の範囲のミックス、グループに入っていない生成器ごとのステム (リターン込み、マスターなし)。`CARVE_CORE_EXPORT_DUMP=<フォルダ>` で両方の WAV を残せる。
  - tracktion の描き出しは、同じ Edit で 2 回描くと揃わない (4OSC などの乱数の位相が前の描き出しから続く)。そのため、検査は描くたびに Edit を作り直す。
- 結果 (48 kHz、512 サンプル):
  - サンプル曲 4 曲と手元の曲 A、B、D、E、H は、全項目がビット単位で一致した。外部プラグイン (Pianoteq) のある曲 B も一致した。
  - 曲 C: 曲の途中からのミックスだけ違う。ベースの 2 つの音符の終わりが、tracktion より 1 サンプル遅い。tracktion はイベントの時刻をブロックの頭からの秒で計算する。そのため丸め方が、範囲の始まる位置で変わる。曲の頭からの書き出しは一致する。carve-core は曲の頭からの絶対位置で丸めるので、どこから書き出しても同じ位置になる。
  - 曲 F: -99 dB、途中からは -114 dB の差。マスタリングの Ozone (外部プラグイン) のせい。
  - 曲 G: Modelled Drums (時刻から乱数を作る) の分だけ違う。直さない。
  - 速さ: carve-core の書き出しは tracktion より 0.4〜0.6 秒ほど速い。tracktion はグラフを作る分が重い (サンプル曲で 0.5〜1.0 秒に対し 1.0〜1.7 秒)。
- まだのもの:
  - carve-core は、クリップの終わりに足したペダルを離すメッセージ (CC 64、66) も、打ち直しの前に送り直す。tracktion のクリップには、これらのメッセージは無い。比べた曲では、音は変わらなかった。
  - コントローラーは、トラック全体から最後の値を送り直す。tracktion は、いま鳴っているクリップの中だけを見る。

## M3 (tracktion を外す) までの段取り (2026-12-12。2026-12-13 に終わった)

### いま tracktion に頼っているところ

| 層 | tracktion の参照 |
|---|---|
| `plugins` | 58 ファイル、319 か所 |
| `sync` | 22 ファイル、412 か所 |
| `app` | 66 ファイル、319 か所 |
| `model`、`voice`、`visual`、`export` | なし |

- **楽器とエフェクト**: carve-core に渡す楽器とエフェクトは、全部 `"type": "hosted"`。Carve の楽器も外部の VST/AU も、tracktion の `te::Plugin` として作ったものを FFI で呼んでいる。carve-core にある Rust の Wavetable、Drum Synth、Gabber Kick は、アプリからはまだ使っていない。
  - `plugins` が使っている tracktion の API は狭い。`te::Plugin` の殻 (`PluginCreationInfo`、`PluginInitialisationInfo`、`PluginRenderContext`)、`AutomatableParameter`、`copyPropertiesToCachedValues`、`te::IDs` くらいで、DSP の中身の多くはもともと `kernels` と `voice` にある。
  - tracktion の組み込みをそのまま使っているもの: 4OSC、Sampler、Compressor (Metered Compressor の土台)、Low / High Pass、Reverb、Chorus、Phaser、EQ。
- **曲の読み取り**: carve-core は `model::Song` を直接読まず、EditSync が作った Edit からトラック、プラグインの並び、遅延、クリップを読む。
- **アプリ**: `te::Engine` と `te::DeviceManager` (デバイス、MIDI 入力)、書き出しとバウンス (`te::Renderer`)、メーター、外部プラグインのスキャン、音声ファイルの波形表示など。 (デバイスと MIDI 入力は、段階 3 の 12 で Carve のものにした)

### 段取り

どの段階でも tracktion の経路は残し、最後にまとめて外す。段階ごとに、音がビット単位で変わらないことを `--check-core-playback`、`scripts/compare-core-render.py`、`--audition-presets` の WAV の `cmp` で確かめる。

**段階 1: M2 を仕上げ、carve-core だけで普段の作業ができるようにする**

1. ~~ライブの MIDI: MIDI キーボード、ピアノロールで鳴らす音、ガイドの音を carve-core の楽器に送る。~~ 済んだ (上の「ライブの MIDI と録音」)。
2. ~~録音 (まず MIDI)。~~ 済んだ。オーディオの録音は Carve にもともと無い。
3. ~~メーター: マスターとトラックごとのメーターを carve-core から取る。~~ 済んだ (上の「メーター」)。
4. ~~再生位置の遅延補正と、大きな曲で編集したときの渡し直しの重さ。~~ 済んだ (上の「再生位置の遅延補正と渡し直しの重さ」)。
5. ~~書き出しの画面とトラックのバウンスを carve-core に切り替える (M1 の書き出しが土台)。~~ 済んだ (上の「書き出しとバウンスを carve-core で」)。
6. 配布版 (Mac、Windows、Linux、iPad) で `CARVE_RUST_WAVETABLE` をオンにする。設定のスイッチは既定でオフのまま出す (2026-12-12 に決めた)。Mac から始める。
    - Mac の DMG (`scripts/release.sh`、`.github/workflows/macos.yml`): オンにした。release.sh は、できたアプリに carve-core が入っているか (`_carve_engine_free` があるか) を確かめ、無ければ止まる。リンクする Rust のクレートのライセンスは `THIRD_PARTY_NOTICES.txt` に足した。
    - Mac App Store 版 (`scripts/appstore.sh`): オンにした (2026-12-13)。`x86_64-apple-darwin` と `aarch64-apple-darwin` の 2 つを cargo でビルドし、lipo で 1 つにする (CMake がもともとそうする)。ビルドした直後に、両方のスライスに `_carve_engine_free` があるかを確かめる。手元で `--check-only` が通った。
    - iPad (`scripts/appstore-ios.sh`): オンにした (2026-12-13)。`aarch64-apple-ios` でビルドし、同じく `_carve_engine_free` を確かめる。手元で `--check-only` (開発用の署名) が通った。実機には入れていない。
    - Windows (`.github/workflows/windows.yml`) と Linux (`.github/workflows/build-linux.yml`、`scripts/package-linux.sh`): オンにした (2026-12-13)。CI で carve-core の `--core --demo` と `--check-rust-ports` を回す。Linux は package-linux.sh が `carve_engine_free` を確かめる。Windows は exe にシンボルが無いので、`--check-rust-ports` が「carve-core が無い」と言わないことで確かめる。
    - `THIRD_PARTY_NOTICES.txt` の Rust の節は、どの配布版にも入る書き方にし、Rust の標準ライブラリも足した。リンクするクレートは、どのターゲットでも同じ (`cargo tree --no-default-features`)。
    - **C++ の予備の実装**: (1) オプションはなくなった。carve-core はいつもリンクする (2026-12-13、`CARVE_RUST_WAVETABLE` を消した)。(2) `#ifdef CARVE_RUST_WAVETABLE` の分岐と、carve-core のないビルドのための C++ の道 (`Ported<K> = K`、アプリの C++ の Wavetable とテーブル、検査の「carve-core が要る」の代わり) も消した。(3) 移した C++ のカーネルそのものは、`--check-rust-ports` が比べる元としてまだ残している。消すなら、比べる元を `carve-core/reference/` に移すか、検査を Rust 同士の回帰に替える。

**段階 2: プラグインを tracktion から切り離す**

7. ~~Carve 自前のプラグインの型を作る (準備、音と MIDI の処理、遅延、状態、オートメーションできるパラメーター)。これを `te::Plugin` として見せる薄い殻も作り、移行中は両方のエンジンで動くようにする。曲のファイルに残るプラグインの状態 (`PLUGIN` の ValueTree) の形は変えない。~~ 型と殻はできた。Bitcrusher を移した (下の「Carve 自前のプラグインの型」)。
8. 自前の 26 個を 1 つずつ移す (Modelled Drums は外すと決めた (2026-12-12) ので移さない。実際は 25 個。Bitcrusher は移したので、残りは 24 個)。移すたびに `--audition-presets` の WAV が前と同じかを `cmp` で比べる。
9. tracktion の組み込み 8 種を置き換える。エフェクト 6 種 (Compressor、Low / High Pass、Reverb、Chorus、Phaser、4-Band EQ) は置き換えた (下の「段階 2 の 9: tracktion の組み込みエフェクト」)。
10. ~~外部の VST/AU を JUCE の `AudioPluginFormatManager` で直接読み込む。tracktion が持っている、スキャン済みのプラグインの一覧は引き継ぐ。~~ 済んだ (下の「段階 2 の 10: 外部プラグイン」)。

段階 2 の 7〜8 は、段階 1 と並べて進めてもよい。

**段階 3: sync と app から tracktion を外す**

11. ~~carve-core に渡す曲を、Edit を経由せず `model::Song` から直接作る。~~ 済んだ (上の「段階 3 の 11: 曲を model から」)。Carve のプラグインは、carve-core が kernel を直接持つようにした (下の「段階 3: Carve のプラグインを carve-core が直接持つ」)。外部プラグインと、まだ kernel にしていない 3 種は Edit のものを使う。
12. アプリの `te::Engine` と `te::DeviceManager` を `juce::AudioDeviceManager` に替える。MIDI 入力、音声ファイルの波形表示、Sound Library、Slate、ピアノロールにある参照も置き換える。
    - デバイスと MIDI 入力は替えた (下の「段階 3 の 12: オーディオデバイス」)。tracktion はアプリの `AudioDeviceManager` から hosted デバイスとして音を受け取る。
    - 設定ファイル、音声ファイルの形式、デバイスのレートとブロックの大きさも、`te::Engine` から外した (下の「段階 3 の 12 の残り: 設定と音声ファイルの形式」)。`te::Engine` に残るのは、Edit とプラグインに結びついたもの (段階 3 の 13 で外す)。
13. ~~`te::Edit`、EditSync、`patches/tracktion-*`、tracktion のビルドを外す。~~ 済んだ (下の「段階 3 の 13d-2」)。**M3 はこれで終わり。**

**段階 4 (M3 のあと): 内蔵エフェクトの先読みプレビュー** (2026-12-13 に足した)

14. ~~Compressor、Limiter、EQ の画面で、聞かなくても効き方が見えるようにする。エンジンが曲を低品質で先読みレンダリングし、その結果を画面に出す。~~ 済んだ (下の「段階 4 の 14」)。
    - 先読みレンダリングを頼めるのは、内蔵プラグインだけにする。外部の VST/AU には頼ませない。
    - エフェクトの画面には、そのエフェクトに入る音と出る音を、曲の時間に沿って出す。Compressor と Limiter ならゲインリダクションの時系列、EQ ならスペクトルの前後。パラメーターを動かしたら、すぐに描き直す。
    - 別のトラックを重ねて出せるようにする。たとえば、ベースの EQ にキックのスペクトルを重ねて低域の棲み分けを見る、サイドチェインの元と並べてコンプの掛かり方を見る、など。
    - 土台になるもの: Carve のプラグインを carve-core が Edit なしで持つこと (段階 3)、Mix Check の解析 (帯域、低域の時系列)、書き出し用の別インスタンス。
    - 「低品質」の中身 (サンプルレートを下げる、オーバーサンプリングを切る、モノラル、範囲を画面に見えている区間に絞る、など) と、再生とのスレッドの取り合いは、作るときに決める。

### Carve 自前のプラグインの型 (2026-12-12、段階 2 の 7)

**型** (`src/kernels/plugin/PluginKernel.h`、`kernels` 層。tracktion を include しない)

- プラグインは 1 つのクラス `K` (概念 `PluginKernel`)。持つものは次の 4 つだけ。
  - `static constexpr PluginInfo info`: 型名 (`PLUGIN` の `type`)、名前、短い名前、楽器か、MIDI を受けるか、出力チャンネル数。
  - `static const std::array<ParameterInfo, N> parameters`: パラメーター ID、`PLUGIN` のプロパティ名、名前、範囲、既定値、値と文字列の変換。
  - `prepare (ProcessSpec)`: レートと最大ブロック長。
  - `process (const ProcessBlock&) noexcept`: チャンネルのポインター (ブロックの先頭にずらし済み)、MIDI (秒、ブロックの頭から)、all-notes-off、パラメーターの今の値 (表の順の float)、曲の上の時刻、再生中か。
- 遅延と余韻は、任意で `latencySamples()` と `tailSeconds()` を持つ。`prepare` のあとに 1 回読む。
- **`reset()` は持たない**。`kernels::Instance<K>` が、`prepare` のたびと `reset` のたびに `K` を新しく作って `prepare` し直す。コンストラクターと `prepare` が作った状態が、そのまま「新しいインスタンス」になる。これまで 9 種類が `reset()` だけでは戻りきらなかったのは、プラグインごとに `reset()` を書き、どれかの状態を戻し忘れていたから。この型では戻し忘れようがない。
  - 作り直しは、音のスレッドの外で新しい `K` を作り、ポインターの入れ替えだけを SpinLock の中で行う。再生中に呼ばれても、音のスレッドは入れ替えの一瞬しか待たない。作りかけの `K` を見ることもない。`reset()` を呼ぶのは、tracktion の initialise の中と MIDI パニック (`te::midiPanic`)、それに解析のホスト (`sync/CoreRender.cpp`) だけ。どれも音のスレッドではない。そのため、作り直しで確保が起きてもかまわない。

**殻** (`src/plugins/KernelPlugin.h`、`plugins` 層)

- `KernelPlugin<K>` は `te::Plugin` を継ぐ。パラメーターごとに `CachedValue<float>` (表のプロパティ名、既定値) と `AutomatableParameter` を作る。順番は、今までのプラグインのコンストラクターと同じ。
- ブロックごとに、パラメーターの `getCurrentValue()` を読んで `K` に渡す。`applyToBuffer` の先頭は `CARVE_REALTIME_SCOPE;`。
- `restorePluginStateFromValueTree` は `te::copyPropertiesToCachedValues` と同じ動きにした。木に無いプロパティは既定値に戻す。
- 状態の XML は前と同じ形のまま。プロパティ名も既定値も同じで、既定値は書き込まない。
- プラグインのヘッダーは `using BitcrusherPlugin = KernelPlugin<kernels::bitcrusher::Bitcrusher>;` の 1 行になる。`EffectTypes.cpp` の表は前のまま。
- carve-core が tracktion なしでホストするときは、同じ `K` を `Instance<K>` で持てばよい。殻は要らない。

**確かめたこと** (移す前の origin/main のビルドと、移した後のビルドを比べた)

- `--check-reinitialise` の描画を float のまま書き出して `cmp` した。対象は 31 種類のプラグインそれぞれについて 7 通り: 既定値、全パラメーターを正規化値 0 / 0.2 / 0.55 / 0.9 / 1 に固定したもの、全パラメーターをブロックごとに動かしたもの (オートメーション)。結果は 217 本のうち、Bitcrusher の 7 本を含めて 211 本がビット単位で一致した。違った 6 本は Modelled Drums で、乱数を時刻から作るため、同じビルドで 2 回描いても違う。この書き出しは確かめるためだけの一時的な変更で、コミットしていない。
- `--audition-presets` の 126 本の WAV のうち 120 本が一致した。違った 6 本は Modelled Drums で、理由は上と同じ。
- `--check-reinitialise` に 4 つ目の描き方を足した。1 回鳴らしたあと、initialise したまま `reset()` だけしたものが、新しいインスタンスと同じ音になるかを見る。Bitcrusher は通る。通らない 9 種類 (Acoustic Drums、Piano、Bass Model、Bus Compressor、Overtop、Delay、Pitch Shifter、tracktion の Chorus と Phaser) は known として一覧に載せた。移したものから一覧を外す。

**残りの 24 個を移す手順**

1. DSP と状態を `src/kernels/<名前>/` の `K` に移す。`te::` の型 (`dbToGain` など) は、同じ計算の自前のもので置き換える (`kernels::dbToGain` は tracktion と同じ式)。
2. パラメーターの表を、今のコンストラクターの `referTo` と `addParam` から書き写す。ID、プロパティ名、範囲、既定値は変えない。
3. 今の `reset()` と `initialise()` で状態を戻している部分は消す。メンバーの初期値と `prepare` に寄せる。
4. ヘッダーを `using XxxPlugin = KernelPlugin<...>;` にし、`CMakeLists.txt` の `CARVE_KERNEL_SOURCES` に足す。
5. 移す前のビルドと後のビルドで `--audition-presets` (楽器) と、`--check-reinitialise` の描画 (エフェクト) を `cmp` する。`reset()` の known の一覧から外す。

型が今は持っていないもの。必要になったプラグインを移すときに足す:

- 選択肢や文字列の状態 (Wavetable のテーブル、SoundFont や UTAU のファイル、Acoustic Drums のキット、Piano のモデル)。float のパラメーターではない状態を、メッセージスレッドで ValueTree から作って音のスレッドへ渡す口が要る。Wavetable の `TableExchange` が手本になる。
- サイドチェーン (Ducker、Metered Compressor)、MIDI の出力、画面に出す値 (Gain Reduction、Master Analyzer、Note Monitor のメーター)。
- 挿したときだけの初期値 (`EffectTypes.cpp` の `startAtInsertedOutput` は、型の `outputDb` メンバーを直接触っている)。殻の `getParameter (index)` を使う形に直す。
- バックグラウンドでの読み込み (`BackgroundLoad.h`)。

移す順番の案: 状態が float だけの小さなエフェクト (Distortion、Saturation、Stereo Imager、Limiter) から始める。次に `reset()` だけでは戻らないもの (Delay、Bus Compressor、Overtop、Pitch Shifter)。これらは移すだけで直る。そのあと楽器 (Gabber Kick、Drum Synth、Bass Model、Piano、Electric Bass)、ファイルを状態に持つものの順にする。tracktion の Chorus と Phaser は、段階 2 の 9 で書き直すときにこの型で書く。

### 段階 2 の 8: 自前のエフェクト (2026-12-12)

自前のエフェクト 9 種類を、Carve 自前のプラグインの型に移した: Distortion、Saturation、Stereo Imager、Limiter、Delay、Bus Compressor、Overtop、Pitch Shifter、Ducker。DSP は `src/kernels/<名前>/` にあり、`src/plugins/<名前>Plugin.h` はそれを tracktion に見せる殻 (`KernelPlugin` の子クラスか別名) だけになった。Compressor (`carveCompressor`) は、段階 2 の 9 でこの型で書き直した (下の「段階 2 の 9: tracktion の組み込みエフェクト」)。

**型に足したもの** (どれも移すときに要ったものだけ):

- `K::Shared`: プラグインが生きているあいだ残るもの。reset で kernel を作り直しても、これは作り直さない。画面に出す値 (Limiter と Bus Compressor の減衰量、Bus Compressor の履歴、Overtop の帯域ごとのレベル、Ducker のゲイン) と、メッセージスレッドから音のスレッドへ渡すもの (Ducker のキックのノート表) を置く。スレッドをまたぐ安全は Shared 自身が持つ (atomic、try-lock での受け渡し)。Shared を持つ kernel は `K (Shared&)` で作る。
- `PluginInfo::readsTempo` と `ProcessBlock::bpm`: ブロックの頭の曲のテンポ (Delay の拍に合わせた遅延)。
- `K::midiTranspose (parameters)`: 通り抜ける MIDI のノート番号をずらす (Pitch Shifter が tracktion のものと同じくしていたこと)。
- 遅延は、小数のサンプル数で返せるようにした (`double`)。Saturation のオーバーサンプラーの遅延は 1 サンプルと少しで、それを前と同じくエンジンに伝えるため。
- 殻は子クラスを作れるようにした (`final` を外した)。画面や同期が名前で触るもの (`compThreshold`、`outputDb`、`setTriggers` など) は、子クラスが `getParameterPtr (i)` や `getShared()` から足す。
- 型の外のこと: キットの出力段 (`InstrumentFx.h`) と Ducker の計算 (`DuckerDsp.h`) を `src/kernels/fx/` と `src/kernels/ducker/` に移した。`src/plugins/` の同名のヘッダーは、それを `plugins::fx` と `plugins::ducker` として見せるだけ。

**確かめたこと**

- 音: `carve-render --check-reinitialise` に `CARVE_REINITIALISE_DUMP=<フォルダー>` を足した。31 種類のプラグインそれぞれを 7 通り (既定値、全パラメーターを正規化値 0 / 0.2 / 0.55 / 0.9 / 1、ブロックごとに動かす) で描き、生の float で書き出す。移す前 (origin/plugin-type) と後のビルドで `cmp` すると、217 本のうち 209 本が一致した。違ったのは、Modelled Drums の 6 本 (乱数を時刻から作るので、同じビルドでも違う) と、次の 2 本。
  - Overtop と Stereo Imager の「動かす」: 前は initialise の時点のつまみの位置から始め (Overtop のクロスオーバーの平滑化、Stereo Imager の幅の滑らかな移り)、今は最初のブロックの位置から始める。initialise と最初のブロックのあいだでつまみが動いたときだけ違う。Stereo Imager は最初のブロックだけ、Overtop は入力が途切れるまで (最大 -2.4 dBFS の差)。
- `--check-reinitialise`: 移した 9 種類は「initialise したまま reset() だけ」でも新しいインスタンスと同じ音になった。known の一覧から Bus Compressor、Overtop、Delay、Pitch Shifter を外した。
- `--check-signal-path`、`--check-core-playback`、`--check-core-export`、`--check-note-offs`、`--check-ducker`、`./run.sh --check` は通った。

### 段階 2 の 8: 自前の楽器 (2026-12-12)

自前の楽器 7 つを、上の型に移した。Piano、Bass Model、Drum Synth、Gabber Kick、Electric Bass、Modelled Voice (VocalModel)、Acoustic Drums。Modelled Drums は外す予定なので移していない。Wavetable、SoundFont、UTAU、Break、Reference Player はあとで移す (SoundFont と Break は下の「段階 2 の 8: SoundFont と Break」で移した)。

自前の楽器 7 つを、上の型に移した。Piano、Bass Model、Drum Synth、Gabber Kick、Electric Bass、Modelled Voice (VocalModel)、Acoustic Drums。Modelled Drums は外す予定なので移していない。Wavetable は次の節で移した。SoundFont、UTAU、Break、Reference Player はあとで移す。

**型に足したもの** (`K::Shared`、殻の子クラス、`getParameterPtr` は上のエフェクトの節と同じものを使う)

- **`K::Shared`** の使い道: 楽器の kernel も `K (Shared&)` で作り、参照を持つ。入れるものは 2 種類ある。
  - 画面に出す値。音のスレッドが書き、エディターが読む atomic で、たとえば叩いた回数、鳴っている声の数、ゲインリダクションなど。
  - メッセージスレッドから渡すもの。float のパラメーターではない状態のことで、たとえば Acoustic Drums のパッドごとのつまみ、Electric Bass のスイッチ、歌声の Plan の表など。
- **`ProcessSpec::parameters`**: `prepare` の間だけ有効な、パラメーターの今の値。`prepare` でパラメーターから何かを作る楽器が使う (Bass Model の弦のモデル、Modelled Voice の声)。`Instance` は値を覚えている。そのため `reset` で作り直しても、同じ値で `prepare` できる。
- **`MidiView`**: `ProcessBlock::midi` を、ホストのメッセージのコピーから、ホストのメッセージへのポインターに変えた。8 バイトを超える SysEx はコピーすると確保が起きる (歌声のトリガーは 11 バイト)。`const juce::MidiMessage&` として回せる。
- **`ProcessBlock::rendering`**: 書き出し中か。Acoustic Drums は、書き出しのときに高品質で合成する。
- **`kernels::Exchange<T>`** (`src/kernels/plugin/Exchange.h`): メッセージスレッドで作った値を、ロックなしで音のスレッドへ渡す。Wavetable の `TableExchange` を一般化したもので、Gabber Kick のレンダー済みのキックに使う。差し替えられた古い値は、音のスレッドが手放すまで (`use_count` が 1 になるまで) 残す。
- 殻の `currentValues()` (protected): パラメーターの今の値。子クラスがエディター向けの設定 (`getAmpSettings` など) を kernel と同じ関数で作るのに使う。楽器は殻を継いで、パラメーターに名前を付ける (`const AutomatableParameter::Ptr hardness = getParameterPtr (K::hardness)`)。こうすればエディターはそのまま動く。パラメーターではない状態 (CachedValue と ValueTree の Listener) は子クラスが持ち、`Shared` に書く。

**カーネルの置き場所**

楽器のカーネルは `src/plugins/<名前>Kernel.h/.cpp` に置いた。`kernels` 層ではなく `plugins` 層になる。ただし tracktion は include しない。理由は、楽器の DSP が `plugins` 層と `voice` 層のファイル (`PianoModel`、`BassModel`、`BassDecoder`、`CtdDecoder`、`voice/VocalModel`) に依存しているから。`kernels` 層の `carve-kernels` ターゲットからは、これらを include できない。carve-core が tracktion なしでホストするときも、`Instance<K>` で持てる。DSP を `kernels` 層へ下ろすのは別の段階でやる。

**音の変化**

- `--audition-presets` の 126 本の WAV を、移す前のビルドと比べた。120 本がビット単位で一致した。違った 6 本は Modelled Drums で、同じビルドで 2 回描いても違う。移した 7 つの楽器のプリセットは、どれも同じ音のまま。
- 変わったのは、作り直しのときの動きだけ。Modelled Voice は、前は initialise をまたいで声を鳴らし続けた (レートが変わったときだけ作り直した)。今は initialise のたびに新しい声になる。tracktion がグラフを組み直すとき (`initialiseWithoutStopping`) は initialise を呼ばないので、再生中の編集では声は切れない。
- `--check-reinitialise` は、7 つとも 4 通りすべて same (reset だけのものを含む)。Acoustic Drums、Piano、Bass Model を known の一覧から外した。エフェクトの節で外したものと合わせて、Chorus と Phaser も段階 2 の 9 で書き直したので、一覧に残るのは Modelled Drums だけになった。

### 段階 2 の 8: UTAU (2026-12-12)

UTAU の歌い手 (`UtauPlugin`) も、上の型に載せた。

- **分け方**
  - 音のスレッドの側を `UtauKernel` (`src/plugins/UtauKernel.h/.cpp`) にした。持つものは、ボイス、トリガーの SysEx の読み取り、鳴っている音へのつなぎ方の位相合わせ、強弱 (CC 11) の滑らかな追いかけ。
  - メッセージスレッドの側は `UtauPlugin` に残した。持つものは、ボイスバンクの読み込み、音符ごとの準備、ワーカーへの合成の依頼、使わなくなった音の片付け。
  - `UtauPlugin` は `KernelPlugin<UtauKernel>` を継ぐ。`reset()` でボイスごと kernel を作り直す。前の `reset()` は何もせず、all-notes-off で止まるのを待っていた。
- **`K::Shared` に入れたもの**
  - 音符ごとの合成済みの音の表 (id → `Snippet*` の atomic の配列)。合成はワーカーが書き、`ready` を立てる。プラグインが片付けるのは、`playing` が 0 のまましばらく経ったものだけ。kernel が作り直されるときは、デストラクターが鳴っていた音の `playing` を戻す。
  - 生の鍵盤で鳴らす録音 (`kernels::Exchange<voice::RawSample>`)。ボイスは `shared_ptr` で持ち、Exchange は差し替えた古いものを、誰も持たなくなるまで残す。
  - Inst タブの Gain (atomic)。
- **RTSan**
  - 前は、生の鍵盤の録音を `CriticalSection` の try-lock で受け取っていて、`--check-reinitialise` で 5 種類の違反が出ていた。
  - Exchange に変えて 0 になった。
  - UTAU を歌う手元の曲 (曲 D) を RTSan のビルドで描いても、UTAU の違反は 0。残る違反は SoundFont と Break だけ。
- **音**
  - UTAU を歌う手元の曲 2 曲を前のビルドと描き比べ、ビット単位で一致した。
  - `--check-utau-resynthesis` は、手元のボイスバンク 2 つで、予想外の数は 0。
- **プラグインの型名**: `carveUtau` のまま。曲の移し替えは要らない。

### 段階 2 の 8: Wavetable (2026-12-12)

Wavetable を型に移した。カーネルは `src/kernels/wavetable/WavetableKernel.h/.cpp`、殻は `plugins/WavetablePlugin`。C++ のエンジン (`wt::Engine`) と、`CARVE_RUST_WAVETABLE` のときの carve-core のエンジン (`wt::rust::Engine`) の両方が、同じカーネルで鳴る。どちらを使うかはカーネルの中の型の別名 (`SynthEngine`、`SynthTable`) で決まる。

- **パラメーター** は `WavetableParams` の定義 (id、範囲、`centre` からの skew、単位ごとの文字列) から表を作る。id とプロパティ名は前と同じなので、曲のファイルの形は変わらない。移し替えは要らない。
- **選択肢** (テーブルの番号、ワープ、フィルターの種類、マトリクスの行き先、ユニゾンの数など) はパラメーターではない。殻が ValueTree から `wt::readChoices` で読み、選択肢のプロパティが変わるたびに `Shared::choices` (`kernels::Exchange<Choices>`) で渡す。前は音のスレッドが毎ブロック CachedValue を読んでいた。
- **テーブル** は `Shared::tables` (`Exchange` が 2 つ) で渡す。前の `TableExchangeOf` の代わり。Rust のときは、エディターが描くための `wt::Table` の view を殻が持つ (メッセージスレッドだけ)。
- **声の数と再生位置** はエディターに出す値なので、カーネルが毎ブロックの終わりに `Shared` の atomic へ写す。
- 作り直し (initialise、reset) のたびに、エンジンも新しく作る。前は 1 つのエンジンを `prepare` と `reset` で使い回していた。
- **音**: `--audition-presets Wavetable` の 52 本が、移す前と `cmp` でビット単位で一致した。C++ のビルドでも Rust のビルドでも同じ。`--check-reinitialise` の 7 通りの描き方 (パラメーターを動かすものを含む) も、両方のビルドで一致した。
- `wt::TableExchange` と `TableExchangeOf` は、スタンドアロンのホスト (`src/devhost`) が使うので残した。

### 段階 2 の 9: tracktion の組み込みエフェクト (2026-12-12)

tracktion の組み込みエフェクト 6 種を、Carve の型 (`kernels/plugin/PluginKernel.h`) で一から書き直した。tracktion のコードは写していない。

| モデルの型 (曲に残る名前) | エンジンが作るもの | 中身 |
|---|---|---|
| `compressor` | `carveCompressor` | フィードフォワード、左右連動、4 dB のソフトニー。検出は 2 乗平均 (Attack で上がり Release で下がる)。サイドチェーンの音が来ていれば、検出はそちらを聞く |
| `lowpass` | `carveFilter` | 12 dB/oct の Butterworth。状態変数フィルター (台形積分) で、カットオフを 1 サンプルごとに滑らかに動かす |
| `reverb` | `carveReverb` | 拡散のオールパス 4 段 + 8 本の FDN (Householder 行列)。Room Size は残響時間 (0.25〜10 秒)、Damping は各線の 1 次ローパス、Freeze は減衰なし・入力なし |
| `chorus` | `carveChorus` | 12 ms を中心に正弦波で揺らす遅延。左右の揺れの位相差が Width、読み出しは 3 次補間 |
| `phaser` | `carvePhaser` | 1 次オールパス 6 段 + フィードバック。200 Hz から Depth オクターブ分を正弦波で掃く |
| `4bandEq` | `carveEq` | ローシェルフ、ピーク 2 つ、ハイシェルフ (Audio EQ Cookbook の式)。0 dB の帯は通さない |

- **モデルは変えていない。** 曲に残る型の名前は tracktion のまま (`reverb` など)。`EffectTypes.cpp` の表で `engineType` を自前の型にした。Compressor (`MeteredCompressorPlugin`) と同じやり方。
- **古い曲はそのまま開ける。** プロパティ名は tracktion のものを使った (`roomSize`、`depthMs`、`loFreq` など)。既定値も同じ。EQ と Reverb は、オートメーションが指すパラメーター ID (`Low-pass freq`、`room size` など) と値の範囲も同じ。Reverb の Wet と Dry の表示の倍率 (3 倍、2 倍) も同じ。
  - 例外は Low / High Pass の `mode` だけ。tracktion は `"lowpass"` / `"highpass"` という文字列で持っていた。表の行に `migrateState` を足し、読み込むときに `highPass` (0 か 1) へ直す (`plugins/BuiltinEffects.cpp`)。`--check-signal-path` に「tracktion の high pass の曲が high pass のまま鳴る」を足した。
  - tracktion の EQ の `phaseInvert` は捨てた。画面から触る方法がもともと無かった。
- **Compressor** は、プラグインのクラス名 (`MeteredCompressorPlugin`) と型名 (`carveCompressor`) をそのまま使い、中身を `KernelPlugin` の子クラスにした。Gain Reduction のメーターは `K::Shared` (段階 2 の 8 で入ったもの) から読む。サイドチェーンは、入力の 3 チャンネル目 (`getChannelNames` で足す) と、MixerSync が立てる `sidechainTrigger` プロパティで受ける。プロパティ名、パラメーター ID、範囲、既定値は tracktion のものと同じ。`--check-signal-path` に「12 dB 大きいトラックをサイドチェーンにすると、静かなトラックが下がる」を足した (-11.2 dB。サイドチェーンを切ると 0 dB で落ちることも確かめた)。
- **Chorus と Phaser にパラメーターが付いた。** tracktion のものはオートメーションできるパラメーターが無く、エフェクトの画面に何も出なかった。範囲はこちらで決めた。
- **EQ のグラフ** (`app/EffectGraphs.cpp`) は `Equaliser::responseDb` で描く。音を出すフィルターと同じ設計の式から計算する。
- **音の違い** (同じ曲を前と後のビルドで描いて比べた。曲の音量は 5 曲とも RMS で 0.1 dB 以内)
  - EQ だけの曲 (曲 E、曲 F): 差は -156 dBFS 以下で、ほぼ同じ。
  - Compressor を差し替えたときの差 (ほかの 5 種は差し替えた後どうしで比べた): 曲 C (Compressor 4 つ、うち 2 つはサイドチェーン) は全体の RMS が 0.6 dB 下がり、差の RMS は -29 dBFS。曲 D は -66 dBFS、曲 E (サイドチェーン 1 つ) は -44 dBFS。
  - Reverb と EQ の曲 (曲 D): 差の RMS は -34 dBFS。Reverb を 2 つ使う曲 (曲 G): -30 dBFS (Modelled Drums の揺れも含む)。Chorus の曲 (曲 H): -29 dBFS。
  - 既定の設定で、ノイズとトーンを通したときのピーク: Reverb -3.3 → -1.4 dB、Chorus -2.1 → -3.1 dB、Phaser +5.5 → -1.1 dB (tracktion の Phaser は大きく持ち上げていた)、Filter と EQ は同じ。
- 5 種とも `--check-reinitialise` の 4 つの描き方 (reset だけ、を含む) で新品と同じ。tracktion の Chorus と Phaser は reset だけでは戻らなかった。これで known の一覧から外れた。
- 残したもの
  - ~~`patches/tracktion-reset-starts-over.patch` の Reverb の部分。~~ 4OSC の部分とまとめて消した (下の「残りの小物と後片付け」)。
  - プリセットのフォルダーはプラグインの型の名前なので、tracktion の Reverb などで保存したユーザーのプリセットは、新しいエフェクトの一覧に出ない。

### 段階 2 の 9: 4OSC と Sampler (2026-12-12)

tracktion の 4OSC と SamplerPlugin を、自前の型で書いたものに置き換えた。どちらも tracktion のコードは持ってきていない。教科書どおりの部品で書いた。

**Slate** (`src/kernels/slate/`、型名 `carveSlate`)

- オシレーター 4 つ (サイン、矩形 (パルス幅)、ノコギリ、三角、ノイズ。矩形とノコギリは polyBLEP)。ユニゾンは 8 声まで。
- フィルターは Zavalishin の TPT 状態変数フィルター。24 dB は 2 段にする。ロー、ハイ、バンド、ノッチ。専用のエンベロープ、キー追従、ベロシティがある。
- アンプのエンベロープは「Analog」で一次の曲線、オフで直線。
- LFO は 1 つ。行き先はピッチ、フィルター、パルス幅。テンポに同期できる (`readsTempo` で `ProcessBlock::bpm` を受ける)。
- 声の扱いはモノ、レガート (グライドあり)、ポリ (32 声まで)。サステインペダル、ピッチベンド (±2 半音) を受ける。
- パラメーターは 4OSC のプロパティ名、範囲、既定値をそのまま使う。4OSC のパッチは、`PLUGIN` の `type` を変えるだけでほぼそのまま読める。
- 4OSC から無くしたもの: LFO 2、モジュレーションのエンベロープとマトリクス、内蔵のディストーション、コーラス、ディレイ、リバーブ。どれも Slate のパネルには出していなかった。
- 音量は、ファクトリープリセット 12 個の RMS が 4OSC と ±3.6 dB に収まるように合わせた。ユニゾンは声の数で割る (4OSC と同じく、増やすと広がるが大きくはならない)。→ 2026-12-14 に、音量を決める部分を 4OSC と同じ決まりに揃え直した (下の「Slate の音量を 0.34 に揃えた」)。
- 係数とピッチと LFO は 16 サンプルごとに動かす。その区切りはブロックの頭ではなく、通しのサンプル数で数える。ホストがブロックを違う切り方にしても (carve-core と tracktion)、同じ音になる。
- ノートオフは、そのキーで一番古い押さえているノートを 1 つだけ止める。同じ瞬間のノートオフとノートオンの順がホストで違っても、同じ音になる。サンプラーも同じにした。

**Sampler** (`src/kernels/sampler/`、型名 `carveSampler`、Sampler と Drum Kit のジェネレーター)

- ノートごとに、キーの範囲に入る音を、ルートからの音程で再生する。補間は 4 点のエルミート。
- ベロシティ 0 で -20 dB、バランスのパン、同じノートをもう一度打つと前の音を止める。ここは tracktion の SamplerPlugin と同じにした。ノートの終わりは 3 ms でフェードする (前はそのまま切っていた)。
- 音は曲のモデルから来る。プラグインの状態には入らない。`plugins::setSamplerSounds` がメッセージスレッドでファイルを読み、音のスレッドへロックなしで渡す。
  - 置き場所は段階 2 の 8 で足した `K::Shared`。kernel は `Sampler (Shared&)` で作られ、reset で作り直しても音の組は残る。
  - 渡すのは `SoundSet` を差すアトミックなポインター 1 つ。置き換えた古い組は、音のスレッドが retired に置き、次の `publish` でメッセージスレッドが解放する。音のスレッドは何も解放しない。新しい組に無い音を鳴らしている声は、古い組が解放される前に止める。
  - 同じファイルは 1 回だけ読む。1 つのブレイクから切った複数のパッドも、同じデータを共有する。ディスクで変わったファイルは読み直す。
- 読み込みは同期になった。`flushSamplerLoads` で待つことはもう無い。

**移し替え** (`src/model/LegacyInstruments.cpp`)

- 曲を読むとき (`Song::fromXml`) に、`type="4osc"` の `PLUGIN` を Slate のものにする。LFO 1 の行き先は、4OSC の `MODMATRIX` から読んで `lfoDestination1` にする。
- プリセットも同じ関数を通す。Slate のユーザープリセットのフォルダーは 4OSC と同じ `4osc` のままなので、4OSC で保存したプリセットもそのまま出てくる。

**確かめたこと**

- `--check-reinitialise`: Slate と Sampler は 3 通り (initialise し直し、2 つ目のインスタンス、reset のみ) とも新しいインスタンスと同じ。
- `--check-core-playback`、`--check-core-export` (サンプル曲): すべて通る。
- 曲 C と D (4OSC とドラムキットを使う) の `--check-core-export`:
  - D はすべて通る。
  - C は Bass の 62 サンプルだけが違う (-32 dB)。1 つのノートオフで、リリースの始まりが tracktion のほうが 1 サンプル早い。両方のホストの MIDI のログ (`CARVE_LOG_MIDI`) では同じサンプルに出ている。tracktion のブロックの頭が整数サンプルにないとき、ブロックの中での丸め (`roundToInt`、自前の楽器はみな同じ) で前にずれるのだと思う。確かめてはいない。4OSC は 32 サンプルごとにイベントを切り捨てでまとめていたので、表に出なかった。
- 曲 C と D を前のビルドと比べると、全体の RMS は +0.7 dB と +1.9 dB。
- `--audition-presets Slate`: 12 個すべて音が変わった (書き直したので当然)。RMS の差は -3.6 (Soft Pluck)〜+3.3 dB (Organ)。CPU は 4OSC の 16.6% から 12〜13% に下がった。

### 段階 2 の 8: SoundFont と Break (2026-12-12)

SF2 Player (`carveSoundFont`) と Break Slicer (`carveBreak`) を、Carve 自前のプラグインの型に移した。型名もプラグインの状態の形も変わらないので、古い曲はそのまま読める (移し替えは要らない)。

- **Break Slicer**: DSP を `src/kernels/breakslicer/` に下ろした (`kernels` 層。juce_core と juce_audio_basics しか使わない)。`BreakPlugin` は `KernelPlugin<BreakSlicer>` の子クラスで、`setSource` と、エディター向けの読み出し (`getAudio`、`getPlaybackRate`、`getPlayingSlice` など) だけを持つ。
  - ループと切れ目 (`Program`) は、メッセージスレッドで作って `K::Shared` の `kernels::Exchange<Program>` で渡す。前は `CriticalSection` を音のスレッドで try-lock して差し替えていた。
  - kernel は受け取った `Program` を `shared_ptr` で持つ。前と違うループが来たら、鳴っている声を止める (前と同じ)。
  - 鳴っているスライスと位置 (エディターのプレイヘッド) は、`Shared` の atomic に書く。
- **SF2 Player**: kernel は `src/plugins/SoundFontKernel.{h,cpp}` に置いた。TinySoundFont の実装と、ファイルごとのフォントのキャッシュも、ここに移した。
  - `SoundFontPlugin::setSource` は、フォントと preset を決め、その preset を選んだ `tsf_copy` を前もって作って (声の確保とチャンネルの作成はここで済ませる)、`Source` として `Exchange` で渡す。
  - kernel は `prepare` で、そのとき渡されている `Source` から自分用の `tsf_copy` を作る。reset のたびに声とチャンネルが新しくなる。
  - 音のスレッドで新しい `Source` を受けたとき: 同じフォントなら、自分のチャンネルの preset を変えるだけにする (鳴っている音は続く)。違うフォントなら、`Source` が持ってきたコピーに乗り換える。どちらも確保は起きない。`Source` には通し番号を付けて、古いものへは戻らない。
  - 前は `CriticalSection` を音のスレッドで try-lock していた (取れないブロックは無音)。

**確かめたこと**

- `--check-reinitialise` で、SoundFont と Break にも鳴らす素材を渡すようにした。前は何も渡しておらず、無音同士を比べていた。SoundFont には TinySoundFont の例のフォント (`florestan-subset.sf2`、ビルドのときに取ってくるもの) を、Break には生成したループを 16 に切ったものを渡す。どちらも 4 通りすべて same (reset だけのものを含む)。
- 音: `CARVE_REINITIALISE_DUMP` の書き出しを、移す前とビット単位で比べた。SoundFont と Break は一致した。違ったのは Modelled Drums だけで、これは同じビルドでも毎回違う。`--audition-presets` は、どちらの楽器も通らない (素材が要る) ので比べていない。
- 動きの違い: SoundFont は、reset のあとチャンネルの状態 (ピッチベンド、CC で変えた音量など) が初期値に戻る。前は reset をまたいで残っていた。
- RTSan (`--check-reinitialise`、`halt_on_error=0`): 前は SoundFont で 5 件、Break で 5 件あった (`pthread_mutex_unlock`、try-lock した `CriticalSection`)。どちらも 0 件になった。残る 5 件は UTAU の `startLiveNote` のもの。`--demo` は前後とも 0 件。

### 段階 2 の 8: 残りの小物と後片付け (2026-12-12)

アプリが自分で置く小物 3 つを Carve の型に移し、置き換え済みの組み込みのためのパッチと、Modelled Drums を消した。

**小物 3 つ** (`src/plugins/*Kernel`)

- Note Monitor (`carveNoteMonitor`、キットの前でパッドを光らせる)、Master Analyzer (`carveMasterAnalyzer`)、Reference Player (`carveReferencePlayer`)。型名は前のまま。
- 画面が読む値は、それぞれの `K::Shared` に置いた。kernel が reset で作り直されても値は残る。アプリが使う関数 (`getActivity`、`getReadings`、`copyRecentSamples`、`copyHistory`、`setClips`、`getReferenceSpectrum` など) は、`KernelPlugin` を継いだ殻に残した。アプリ側は変えていない。
- Reference Player は、読み込んだクリップを `kernels::Exchange<Program>` で渡す。前は自分で持っていた「公開して、使い終わるまで取っておく」仕組みを、Exchange に任せた。ファイルを読むスレッドは殻に残した。
- 音は変わらない。3 つとも素通しで (Reference Player は B のときだけ差し替える)、書き出しでは何もしない。`tests/UtilityKernelTests.cpp` で、kernel 単体の動きを確かめる。

**tracktion のパッチ**

- `tracktion-deterministic-osc-phase.patch` (4OSC の位相の乱数) と `tracktion-reset-starts-over.patch` (4OSC と Reverb の reset) を消した。どちらも 4OSC と Reverb のファイルにしか触れておらず、両方とも自前に置き換え済み。パッチのハッシュが依存のキャッシュのキーに入っているので、次の configure で tracktion を取り直す。

**Modelled Drums**

- 2026-12-12 に外すと決めたので、プラグイン、キット、エディター、プリセット 6 個、素材 (`assets/instruments/modelled-drums`、約 2.7 MB)、テストを消した。それにしか使っていなかった `base/RealtimeWake.h` も消した。
- 古い曲は開ける。読むとき (`model/LegacyInstruments.cpp`、`Song::fromXml` から) に、`type="drum-model"` のジェネレーターを Acoustic Drums にする。
  - ノートはどちらも GM の並びなので、そのまま。ただし 52 番は、Modelled Drums ではクラッシュのチョーク、Acoustic Drums ではハーフオープンのハイハット。52 は 49 (クラッシュ) に移す。
  - キットの設定 (`INSTRUMENT`) は引き継げるものがないので捨てる。Acoustic Drums の既定値で鳴る。音は当然変わる。
- `--check-reinitialise` の known の一覧は、これで空になり、仕組みごと消した。30 種類すべてが 4 通りとも新品と同じ。

**確かめたこと**

- `--check`、変えた .cpp の clang-tidy、PCH なし・Rust なしでの構文チェック: 通る。
- `--check-reinitialise`: 30 種類のうち違うものは 0。`--check-signal-path` は 0 件、`--check-note-offs` は 6 通りのうち 0 件。`--check-core-playback` と `--check-core-export` はすべて通る。
- RTSan つきの `--demo`: 違反は 0 件。`scripts/fuzz.sh --replay`: 通る。
- `--audition-presets` を origin/main のビルドと比べた。前の 126 本から Modelled Drums の 6 本が消え、残る 120 本はすべてバイト単位で一致した。

### 段階 2 の 10: 外部プラグイン (2026-12-12)

外部の VST3 / AU を、tracktion の `ExternalPlugin` と `PluginManager` を通さず、JUCE で直接読み込むようにした。

**作ったもの**

- `src/plugins/PluginHost`: `juce::AudioPluginFormatManager` と `juce::KnownPluginList` を Carve が自分で持つ。プロセスに 1 つで、`juce::SharedResourcePointer` で共有する。エンジンの `EngineBehaviour` が 1 つ持っているので、アプリではエンジンと同じだけ生きる。
- `src/plugins/HostedPlugin`: 読み込んだ `juce::AudioPluginInstance` を `te::Plugin` として見せる殻。型名は `carveHosted`。tracktion の再生も carve-core (`sync/CoreRender.cpp`) も、この殻の `applyToBuffer` を呼ぶので、両方のエンジンで鳴る。
  - `KernelPlugin` (kernel) にはしなかった。kernel は Carve 自前の DSP で、reset で作り直し、状態は float の並び。外部プラグインは、状態が中身の分からないバイト列で、作り直すと数秒かかることがあり、reset で始め直すもの。殻がするのは、ホストとしての仕事だけ: MIDI の受け渡し、チャンネル数の合わせ、再生位置 (`AudioPlayHead`)、遅延、パラメーターを `AutomatableParameter` として見せること。
  - パラメーターの ID は `ExternalPlugin` と同じ決め方にした (パラメーター自身の ID、なければ番号。オートメーションできるものだけ)。曲のオートメーションのレーンはそのまま当たる。
  - `ExternalPlugin` に合わせたこと: バスを全部有効にする (`enableAllBuses`)、MIDI の all-notes-off を鳴っているノートのノートオフとペダルのオフに直す、鳴っているノートへの 2 度目のノートオンは送らない、MPE 対応のプラグインにはゾーンの設定を送り直す、遅延が変わったら再生のグラフを作り直す。
  - 書き出しの前に、プラグインをリセットして無音を流し、無音が返るまで回す (`startOver`)。tracktion の書き出し (`Renderer` の `flushAllPlugins`) が `ExternalPlugin` だけにしていたことを、殻が自分でする。`initialise` の中ではなく、最初のブロックの直前にする。Pianoteq は `prepareToPlay` の直後に流すと、少し後に流したときと出力が変わる (片方のチャンネルが -9 dB ほど違った)。carve-core の書き出しも `CoreRender` の prime から同じ `startOver` を呼ぶ。続けて 2 回は流さない (Pianoteq はリセットしても、読み込んでから流した量で出力が変わるので)。
- 曲のファイルは変えていない。`model::Generator` と `model::Effect` に、前と同じく `PluginDescription` と状態 (base64) を持つ。`ExternalPlugin` の状態も `getStateInformation` のバイト列そのものなので、古い曲の状態はそのまま新しいホストに戻る。`PLUGIN` の要素にも、`flushPluginStateToValueTree` で状態の写しを書く (Edit を写したときのため)。

**スキャンの一覧の引き継ぎ**

- 一覧は、設定のフォルダ (`te::PropertyStorage::getAppPrefsFolder()`) の `KnownPlugins.xml` に置く。変わるたびに保存する。
- このファイルが無い最初の起動では、tracktion が同じフォルダの `Settings.xml` に置いていた一覧 (`knownPluginList64`) を読んで、`KnownPlugins.xml` に書く。ブラックリストも引き継ぐ。もとの設定は消さないので、古いビルドに戻しても一覧はある。そのあとは tracktion の一覧は読まない。`tests/PluginHostTests.cpp` で確かめる。
- スキャンは前と同じく別のプロセスでする。アプリ自身を `carve-plugin-scanner` の引数で起動し直し (`juce::ChildProcessCoordinator`)、1 ファイルずつ調べさせる。子が落ちたら新しい子でもう一度試し、また落ちたらブラックリストに入れる。2 分で返事が無ければ固まったとみる。子は `JUCEApplication::initialise` の最初で `plugins::runScannerIfChild` を呼んで、自分が子だと知る。`carve-render --scan` は前と同じくそのプロセスの中でスキャンする。
- App Store 版 (`CARVE_PLUGIN_HOSTING=0`) にも `PluginHost` はあるが、形式が 1 つも入らない。メニューは前と同じく `#if` で外している。

**音**

- 曲 B (Pianoteq) と曲 F (Ozone) を、origin/main のビルドと `--check-core-export` で書き出して比べた (`CARVE_CORE_EXPORT_DUMP`)。
  - 曲 B: 全体、途中から、ステム 5 本とも、tracktion でも carve-core でも、前の書き出しとの差は -125〜-131 dBFS (ピーク)。main のビルドを 2 回回したときの差 (-125〜-131 dBFS) と同じ大きさで、Pianoteq の揺れの範囲。検査も全部通る。
  - 曲 F: 全体と途中からは、両方のエンジンで前とビット単位で同じ。ステムもすべて同じ。tracktion と carve-core の差 (-90.8 dBFS、-103.1 dBFS) で落ちる 2 項目は main でも同じように落ちる (Ozone のせい。上の M2 の節)。
- `--check-core-playback` も、曲 B と曲 F で main と同じ結果 (main で落ちていた項目が同じように落ちるだけ)。
- サンプル曲の `--check-core-export` と `--check-core-playback` はすべて通る。`--check-signal-path` は 0 件、`--check-note-offs` は 6 通りのうち 0 件。

**アプリで確かめたこと** (Cua Driver)

- 手元の一覧 (tracktion がスキャンした 48 個) は、最初の起動で `KnownPlugins.xml` に移り、Plugins の画面にそのまま出た。
- Plugins の画面で VST3 を「Scan for new or updated」すると、アプリが子のプロセスを起動してスキャンし、新しく見つかった 2 個が一覧に足され、ファイルに保存された。スキャンが終わると子は終わる。
- 曲 B を開いて Pianoteq の Generator ウインドウを開くと、Pianoteq のエディターが出て、曲に保存したプリセットが戻っていた。

**残したこと**

- tracktion の `PluginManager` は、エンジンの中にまだある (自前の型の登録に使う)。外部プラグインには使わない。段階 3 で外す。
- `ExternalPlugin` がしていたことのうち、次はしていない: dry / wet のパラメーター、プラグインのプログラム番号を `PLUGIN` に書くこと、VST2 の `VSTXML`、プラグインを非同期で読み込むこと (AUv3 だけが要る)、MPE のチャンネルの割り振り直し (Carve はノートを 1 チャンネルで送る)。

### 段階 3 の 11: 曲を model から (2026-12-12)

carve-core に渡す曲 (JSON) を、Edit を歩かずに `model::Song` から直接作るようにした (`src/sync/CoreSong.h`)。Edit から読むのは、プラグインのインスタンスだけになった。

**作り**

- `coreSongOf (song, rate, listening, instances, engine, skipped)` が曲を作る。トラック、グループ、リターン、センド、マスター、マスタリング、エフェクトの並び、サイドチェイン、テンポ、クリップとノート、音量とパンのオートメーション、ミュートとソロを、すべて model から読む。
  - クリップの中身は、EditSync と同じコンパイラーで作る。`ClipSync.cpp` の `rebuildClips` から、placement ごとの中身を作る部分を `detail::compileClips` (`ClipContent.h`) に切り出した。EditSync も carve-core も、これを呼ぶ。
  - tracktion の MIDI クリップが再生で出す MIDI (MidiList の `createDefaultPlaybackMidiSequence`) は、`CoreSong.cpp` の `playbackSequenceOf` で同じ手順をなぞって作る。同じ拍の音符の並びは tracktion の `std::sort` (安定でないソート) が決めるので、同じ順に入れて同じソートを通す。
  - テンポは `tempoSequenceOf (song)` (`src/sync/SongTempo.h`) で作る。EditSync が Edit に作るのと同じ `tracktion::tempo::Sequence` で、Edit なしで作れる (tracktion_core の値の型)。クリップの中身を作るとき、EditSync もこちらを使うようにした。拍から秒への変換が Edit のものとビット単位で同じことを、`tests/SyncProperties.cpp` のプロパティテストで確かめる (拍子の変化も入れて 2000 通り)。
- 聞き方 (Pattern モードで鳴らすパターン、マスタリングを聞くか) は曲に書いていないので、`Listening` で渡す。アプリは `EditSync` の今の設定を渡す。書き出しと解析は、Edit のマスタリングの設定を読む。
- プラグインは `CoreInstances` (generator の楽器、持ち主と id によるエフェクト) で探す。今は Edit の中のプラグイン (`CoreRender.cpp` の `EditInstances`)。インスタンスが無いもの (このマシンで読めない外部プラグインなど) は、tracktion のグラフと同じく、エフェクトなら素通し、楽器なら無音として作る。曲の JSON には model のとおりに残る。
- 外部プラグインとの境目は、`CoreRender.cpp` の `Instance` が持つ `te::Plugin` 1 つだけ。段階 2 の 10 で外部プラグインのホストが替わっても、差し替えるのはここ。
- `keepOnly` (ステム) は、tracktion のトラックではなく id (generator の id、`group:<id>`、`return:<id>`) で絞る。

**まだ Edit に頼っているところ**

- プラグインのインスタンス (上の `EditInstances`)。Carve の楽器とエフェクトは全部 `kernels::Instance<K>` の上にあるが、オートメーションの読み取り (`applyToBufferWithAutomation`、tracktion の `AutomatableParameter`)、モジュレーター、プラグインの状態の読み込みは、まだ `te::Plugin` の殻の中にある。carve-core が kernel を直接持つには、これらを model から渡す仕組みが要る。
- 歌の 2 種 (UTAU と Modelled Vocal) のトリガー: トリガーは、インスタンスが準備した音符の番号を指す。曲を作るたびに、そのインスタンスで準備をもう一度通す (`beginPreparing` 〜 `endPreparing`)。EditSync の直後なら、どの音符も準備済みなので同じ番号が返り、合成はやり直さない。
- プラグインの遅延 (`latencyBefore`、オートメーションを読む位置をずらす量) とサイドチェインの配線 (`getWire`) は、Edit のプラグインの並びから読む。
- 書き出しの `te::Renderer::Parameters` (`tracksToDo` を id に直すところ) と、Edit に置いたマスタリングの設定。
- オーディオクリップのファイルの読み取り (ループ情報と WAV への変換) は `te::Engine` を使う (段階 3 の 12)。

**確かめたこと**

- 移す間、前の (Edit から作る) 作り方と新しい作り方を両方作り、JSON の文字列を比べた (`CARVE_CORE_SONG_PARITY`)。サンプルの曲と曲 A〜G で、`--check-core-export` と `--check-core-playback` が作るすべての曲 (再生中の編集のあとの作り直しを含む) が、1 文字も違わなかった。確かめたあと、前の作り方は消した。
  - 違いは 1 つだけ見つかって直した。オーディオクリップの並び。tracktion のトラックは、クリップの位置が変わると、あとからメッセージループで開始時刻の順に並べ直す (`ClipOwner` の `sortClips`)。並べ直す前と後で carve-core に渡る順が変わっていた。今は開始時刻の順 (同じ時刻なら足した順) に固定した。重ならないクリップでは音は変わらない (曲 C で確かめた)。
- origin/main のビルドと、`carve-render --core` の JSON (`CARVE_DUMP_SONG`) と WAV を比べた。サンプルの 4 曲、デモ、曲 A〜G で、JSON は (サンプルとデモの毎回変わる id を除いて) 同じ。曲 C だけ上の並びが違う。WAV は、曲 B 以外すべてバイト単位で同じ。曲 B は外部プラグインが入っていて、origin/main どうしでも毎回違う。
- `--check-core-export` と `--check-core-playback` の結果は、origin/main と同じ (落ちるものは前から落ちていたもので、dBFS の値も同じ)。曲 B の再生の「同じ曲を渡し直しても変わらない」は、外部プラグインのゆらぎ (-130 dB ほど) で、どちらのビルドでも通ったり落ちたりする。曲 H は、このマシンで iCloud のファイルが読めず、確かめていない。
- `--check`、`--sync-test`、変えた .cpp の clang-tidy、PCH なし・Rust あり/なしの構文チェック、RTSan つきの `--demo`: 通る。

### 段階 3: Carve のプラグインを carve-core が直接持つ (2026-12-13)

carve-core の再生と書き出しで、Carve のプラグインを `te::Plugin` を通さずに鳴らすようにした。`CoreRender.cpp` の `Instance` が、model のエフェクトや楽器ごとに `kernels::Instance<K>` を作り、`processBlock` を自分で呼ぶ。tracktion の再生経路 (KernelPlugin の殻) はそのまま残る (段階 3 の 13 まで)。

**作り**

- `src/plugins/CorePlugin.h` の `CorePlugin`: kernel を 1 つ持ち、準備・処理・遅延・パラメーターの一覧を見せる型。`makeCorePlugin (state, shell, ownShared)` が、`PLUGIN` の ValueTree の型名から作る。型ごとの違いは `CorePlugin.cpp` の表 (`CoreTraits<K>`) に書く。
- パラメーターの値: ツリーのプロパティ (無ければ既定値) を、変わるたびに読んで atomic に持つ。tracktion の `CachedValue` と同じで、範囲で切らない。
- オートメーション: model のレーン (`AUTOCURVE`、楽器とエフェクトのパラメーター) から `plugins::AutomationStream` を作る。tracktion の `AutomationIterator` (補間あり: 10 ms ごと、最小の差は範囲の 1/256、ベジェ、`setPositionInterpolated`) を 1 行ずつ写した。点が 1 つ以下のレーンは、tracktion と同じく追わずに、カーブの値で止める。値は範囲で切る。読む位置は、tracktion と同じく、オートメーションがあるときは 128 サンプル (×rate/44100) ごとのブロックの頭。`tests/SyncProperties.cpp` の「A plugin's automation reads as tracktion's, to the bit」で、Edit のパラメーターが読む値とビット単位で同じことを確かめる (テンポの変化、範囲の外の値、カーブの曲がり、前後への飛びを入れて 2000 通り)。
- モジュレーター: もとから carve-core には渡していない (`skipped` に入る)。変えていない。
- 数値でない状態: kernel の `Shared` に入れる。殻が今入れているものを、ツリーから読む関数として切り出し、殻と carve-core の両方から呼ぶ。
  - Electric Bass のスイッチ (`ElectricBassPlugin::readSwitches (tree, shared)`)、Acoustic Drums のパッド (`AcousticDrumsPlugin::readValues`)、Wavetable の選択とテーブル (`wt::readChoices`、`wt::loadTable`)、Compressor のサイドチェインのスイッチ。
  - Sampler の音: `samplerSoundsOf (generator)` で model から作り、`setSamplerSounds (shared, specs)` で入れる。EditSync も同じ関数を使う。
- 遅延の補正: `Latencies` が model の並び (楽器 → generator のエフェクト → グループ → リターン → マスター → マスタリング) と、各インスタンスの遅延から、Edit と同じ量を求める。サイドチェインの配線は、ツリーの `SIDECHAINCONNECTIONS` から読む。
- 再生では、同じツリーの kernel を作り直しの間で使い回す (`Host::kept`)。音量を動かしただけの作り直しで、楽器を作り直さない。
- 歌の 2 種の準備: `detail::compileClipsPreparing` (`ClipContent.h`) が、前の準備から何も変わっていなければ (generator の音符と設定 (ミキサーは除く)、置き場所、テンポ、試聴の設定、歌い手のツマミ、UTAU の音源)、歌い手に聞かずに前のトリガーを返す。EditSync と carve-core の両方がこれを通るので、音量を動かしたあとの作り直しで、Modelled Vocal が全部の音符を計画し直すことはなくなった。

| 型 | 書き出しと解析 | 再生 |
|---|---|---|
| Bitcrusher、Delay、Filter、Chorus、Phaser、Reverb、Equaliser、Distortion、Overtop、Limiter、PitchShifter、Saturation、StereoImager、BusCompressor、Compressor、Slate、Sampler、Wavetable、DrumSynth、BassModel、Piano、ElectricBass、AcousticDrums | 自前の kernel と Shared | 自前の kernel。Shared は殻のものを借りる (エディターの表示: メーター、鍵盤、弦の動きなど) |
| UTAU、Modelled Vocal、Break、Ducker | 自前の kernel。Shared は殻のもの | 同じ (準備した音符、Break の音声、Ducker のトリガーは殻が入れる) |
| GabberKick、SoundFont、ReferencePlayer | 自前の kernel と Shared (段階 3 の 13 の前に、で移した) | 自前の kernel。Shared は借りる |
| 外部プラグイン | Edit の `te::Plugin` | 同じ |

**まだ Edit に頼っているところ** (このときのもの。GabberKick、SoundFont、ReferencePlayer、殻の Shared、ミュートの遅延は「段階 3 の 13 の前に」で片付けた)

- ツマミの値: セッション中のツマミの値は、殻の `state` ツリーにある (model の `getInternalState` は保存と比較のときにしか取り込まない)。carve-core は `te::Plugin` ではなく、このツリーを読む。殻を探すのに `EditInstances` を使う。
- 再生中に借りる殻の Shared: エディターの表示、歌の準備した音符、Break の音声、Ducker のトリガー。
- GabberKick、SoundFont、ReferencePlayer は Edit の `te::Plugin` のまま。この 3 つは、Shared に入れるもの (描いたキック、サウンドフォントの音源、参照曲) を殻がサンプルレートに合わせて作り、それが殻の `initialise` に結びついている。carve-core のレートで作る口を殻の外に出せば、ほかと同じに移せる。外部プラグインは `HostedPlugin` のまま。
- ミュートしたトラックは carve-core にインスタンスが無いので、遅延の補正で 0 として数える。Edit はミュートしたトラックの遅延も数える。遅延のあるプラグインをミュートしたトラックにだけ挿したとき、ほかのトラックの補正がずれる (確かめた曲には無かった)。

**確かめたこと**

- origin/main のビルドと `carve-render --core` の WAV を比べた。サンプルの 4 曲、デモ、曲 A〜G で、曲 B 以外すべてバイト単位で同じ。曲 B は外部プラグインが入っていて、origin/main どうしでも毎回違う。
- `--check-core-export` と `--check-core-playback`: サンプルの曲と曲 A〜G で、終了コードはすべて origin/main と同じ。各行の dBFS の値も、曲 B (外部プラグインのゆらぎ) と、前から落ちている「止めて書き出したあとに続けて鳴らす」の行 (再生の時間に左右される) のほかは同じ。
- 歌の準備の使い回し: 曲 F・G で、音量を動かしたあとの曲の作り直しは、使い回しがあってもなくても 1 ms 未満で、時間の差は測れなかった。なくなったのは、作り直しのたびに Modelled Vocal が全部の音符の計画を作り直して古いものを捨てる手間。
- `tests/SyncProperties.cpp` のオートメーションのテスト (2000 通り)、`--check`、`--sync-test`。

### 段階 3 の 12: オーディオデバイス (2026-12-13)

アプリが、オーディオデバイスと MIDI 入力を自分で開くようにした (`src/app/AudioDevices.h`、`src/app/MidiInputs.h`)。tracktion の `DeviceManager` は、もうデバイスを開かない。

**作り**

- `AudioDevices` が `juce::AudioDeviceManager` を 1 つ持つ。出力だけを開き、入力は開かない (`EngineSetup.h` にある JUCE 8.0.6 と CoreAudio の件)。設定画面のデバイスの選択も、これを指す。
- デバイスで鳴らすものは、全部このデバイスのコールバックになる。JUCE が足し合わせる。
  - carve-core の再生 (`sync::CorePlayback`)。
  - ブラウザーの試聴。
  - tracktion の再生グラフ。tracktion の `HostedAudioDeviceInterface` (プラグイン版の tracktion が使う口) に、デバイスのブロックをそのまま渡す。tracktion は「Hosted Device」という仮のデバイスで動く。デバイスのレートとブロックの大きさが変わると、`prepareToPlay` で tracktion に伝わる。tracktion の `getSampleRate` と `getBlockSize` も、それに従う (書き出し、バウンス、`HostedPlugin` が読んでいる)。
- エンジンは、デバイスを自分で開かないように作る (`createEngine` の `deviceFromHost`、`EngineBehaviour::autoInitialiseDeviceManager`)。コンソールのレンダラーとテストは、これまでどおり tracktion の hosted デバイスで動かす。
- carve-core のスイッチがオフでもオンでも、デバイスは同じ 1 つ。段階 3 の 13 で tracktion を外すときは、`AudioDevices.cpp` の `TracktionBridge` を消せばよい。
- MIDI 入力は `MidiInputs` が開く。つないである MIDI 入力ごとに `juce::MidiKeyboardState` を持ち、`AudioDeviceManager` の MIDI のコールバックで、届いたメッセージをそこに入れる。`MidiInputController` は、そのキーボードの状態を聞く (これまでは tracktion の `MidiInputDevice::keyboardState`)。つないだり外したりは、`juce::MidiDeviceListConnection` で知る。
  - 入力は、ユーザーがオフにしない限りオン。だから、覚えるのはオフにした入力の名前 (`midiInputsOff`)。これまでの「一度見た入力」の一覧 (`midiInputsSeen`) と同じ動きになる。名前で覚えるのは、起動のたびに識別子を変えるドライバーがあるため。
  - tracktion は MIDI 入力を開かない (`useMidiDevices = false`)。ライブの音は、これまでどおり `injectLiveMidiMessage` (tracktion) か `playLive` (carve-core) で送るので、tracktion の MIDI 入力は要らない。

**設定と引き継ぎ**

- デバイスの設定は、Carve 自前のファイル `Carve.settings` に置く。場所は tracktion の `Settings.xml` と同じフォルダー (Mac では `~/Library/Carve DAW`)。
  - `audioDevice`: `AudioDeviceManager::createStateXml` の形。ユーザーがデバイスを選ぶたびに書く。
  - `midiInputsOff`: オフにした MIDI 入力の名前 (改行区切り)。
  - `corePlayback`: carve-core のスイッチ。鳴らすエンジンを決めるので、ここに移した。
- 自前のファイルにした理由: コンソールのレンダラーは tracktion を hosted デバイスで動かし、そのとき「Hosted Device」を `Settings.xml` の `audio_device_setup` に書く。アプリも同じファイルを読んでいたので、`--check-core-playback` などを走らせると、アプリのデバイスの設定が上書きされていた (このマシンの `Settings.xml` も、そうなっていた)。
- 最初の起動で、tracktion の `Settings.xml` から引き継ぐ (`AudioDevices::takeOverFromTracktion`)。一度だけ (`takenOverFromTracktion`)。もとの設定は消さない。
  - デバイス: `audio_device_setup`。ただし「Hosted Device」なら引き継がず、システムの既定のデバイスで始める。入力のデバイス名は消す。
  - MIDI: `midiin_<名前>` の `enabled="0"` を、`midiInputsOff` に入れる。
  - carve-core のスイッチ: `corePlayback`。
- 言語、最近の曲、フォルダーなど、ほかの設定も、このファイルに移した (下の「段階 3 の 12 の残り」)。

**変わること**

- tracktion の再生位置の表示から、デバイスの出力遅延 (数ミリ秒) の補正が消える。hosted デバイスは遅延を 0 と答えるため。carve-core の再生は、もともとデバイスに直接つながっているので変わらない。
- 3 チャンネル以上の出力を開いた古い設定では、3 チャンネル目から先は無音にする (tracktion は 2 チャンネルだけ書く)。

**確かめたこと**

- `tests/AudioDevicesTests.cpp` (`--sync-test`): 引き継ぎ (デバイス、入力のデバイス名を消すこと、オフの MIDI 入力、スイッチ、一度だけ)。「Hosted Device」を引き継がないこと。`tests/LiveInputNoteOffs.cpp` は、MIDI 入力なし (`nullptr`) の `MidiInputController` で通る。
- 動いているアプリで (Cua Driver):
  - 最初の起動で `Carve.settings` ができ、`Settings.xml` の「Hosted Device」は引き継がなかった。
  - 設定画面にデバイスの一覧が出る。出力を別のデバイスに替えて戻すと、`Carve.settings` の `audioDevice` が書き変わる。carve-core で再生中に替えても、再生は止まらない。
  - デモ曲が、tracktion (スイッチがオフ) でも carve-core (オン) でも鳴る (マスターのメーターが振れ、再生位置が進む)。
  - 仮想の MIDI 入力 (CoreMIDI の仮想ソース) を作ると、設定画面の一覧に出る。弾いた音が届き (キャプチャのボタンが使えるようになる)、オフにすると `midiInputsOff` に名前が入り、オンに戻すと消える。
- `--check` (carve-tests 367 件、Quint)、`--sync-test` (25 件)、`--check-core-playback` (56 項目すべて通る)、`--check-note-offs` (6 通りのうち残った音 0)、`--check-signal-path` (61 項目、落ちたもの 0)、変えた .cpp の clang-tidy、PCH なし・Rust なしの構文チェック、App Store 版の構成で変えたファイルのビルド: 通る。

### 段階 3 の 12 の残り: 設定と音声ファイルの形式 (2026-12-13)

アプリが `te::Engine` から取っていたもののうち、Edit とプラグインに結びつかないものを、Carve 自前のものに替えた。

**設定ファイル (`src/app/AppSettings.h`)**

- アプリの設定は、全部 `Carve.settings` に置く (段階 3 の 12 でデバイスを置いたファイル)。`AppSettings` がこのファイルを 1 つだけ開き、`AudioDevices` もそれを使う。前は `AudioDevices` が自分で開いていた。
- 移した設定: 言語、最近の曲、最近のサンプル・SoundFont・音源・ブレイク、それぞれ最後に開いたフォルダー、曲を保存するフォルダー、Generator ウインドウの分割と畳み方、Flipbook の背景とパネルの位置、更新の確認。
  - 前は tracktion の `Settings.xml` に、エンジンの `PropertyStorage` を通して書いていた (app の 10 ファイル、31 か所)。
- ウインドウの位置、ブラウザー、ピアノロール、プリセットのフォルダーなど、ほかの設定ファイルの置き場所は `AppSettings::getFolder()`。前と同じフォルダー (Mac では `~/Library/Carve DAW`) で、前は `PropertyStorage::getAppPrefsFolder` から取っていた。
- 最初の起動で、tracktion の `Settings.xml` から上の設定を一度だけ写す (`AppSettings::takeOverFromTracktion`、印は `takenOverAppSettingsFromTracktion`)。
  - 写すのは、アプリが書いていたキーだけ (`AppSettings.cpp` の一覧)。tracktion 自身のもの (プラグインの一覧、MIDI のエイリアスなど) は写さない。
  - デバイスの引き継ぎ (`takenOverFromTracktion`) とは別の印にした。段階 3 の 12 のビルドを一度起動したファイルにも、残りを写すため。
  - `Settings.xml` は読むだけで、書き戻さない。古いビルドに戻しても、そちらの設定は残る。
- 言語は、最初のウインドウより前に `AppSettings` から読む。前は `Main.cpp` が `Settings.xml` を直接開いていた。
- `AppSettings` は `Main.cpp` が持ち、ほかのものはすべてそれより先に消える。テストやコンソールのレンダラーのように `AppSettings` を作らない場面では、`AppSettings::get()` が最初に呼ばれたときに開き、値が変わるたびにすぐ保存する。
- UI playground は、設定のフォルダーを一時フォルダー (`carve-playground-prefs`) に向ける (`AppSettings::useFolder`)。前はフェイクの `te::Engine` がこれを返していた。ブラウザーのストーリーは、描く前にそこの `browser.settings` を消す。ユーザーのファイルには触らない。

**音声ファイルの形式 (`src/model/AudioFormats.h`)**

- 読める形式は、JUCE の基本の形式 (WAV、AIFF、FLAC、Ogg Vorbis、Mac では Core Audio、Windows では Media Foundation)。tracktion の `AudioFileFormatManager` から、tracktion 独自の raw float 形式を除いたもの。Carve はその形式を書いたことがない。
- `juce::SharedResourcePointer` で持つ。アプリは `Main.cpp` で 1 つ持ち続ける。
- 使っているところ:
  - サンプルとブレイクのファイル選択、パッドに落とせるか (`canOpen`)。
  - ブラウザーの一覧と試聴。
  - carve-core に渡すオーディオクリップを WAV にする処理 (`CoreSong.cpp`)。
  - 書き出しとバウンスの WAV と Ogg。
  - 先に長めにレンダリングしておく処理 (`RenderPreroll`)。`applyPreroll` と `finishPreroll` は、もう `te::Engine` を受け取らない。
- ディザーをかけるかどうかの判断は、形式のポインターではなく名前で比べる。ポインターで比べると、`AudioFormats` が 2 つあったときに WAV を WAV と見なさなかった。

**デバイスのレートとブロックの大きさ**

- 書き出し、バウンス、Mix Check、エフェクトのグラフは、`AudioDevices::currentSampleRate()` と `currentBlockSize()` から読む。前は tracktion の `DeviceManager` (hosted デバイス) から読んでいた。値は同じで、デバイスが開いていないときは 44.1 kHz と 512 (hosted デバイスの既定値と同じ)。
  - Mix Check は、デバイスのレートが 0 のときだけ 48 kHz にしていた。hosted デバイスは 0 を返さないので、実際には使われていなかった。
- `te::Engine` を受け取る必要がなくなったもの: `SampleBrowser`、`SamplePreviewPlayer`、`PianoRollContent`、`GeneratorWindow`、`GeneratorController`、`SettingsWindow`、`SettingsComponent`、`AnalyzerWindow`、`EffectSlotList`、ミキサーのストリップ、`PluginPresets`。
- UI playground のフェイクの tracktion から、`Engine` (と `PropertyStorage`、`AudioFileFormatManager`、`DeviceManager`) を消した。使うものがなくなった。
- 書き出しの BWAV の開始位置は、JUCE の `WavAudioFormat::createBWAVMetadata` で直接書く (`CoreRender.cpp`)。`te::AudioFileUtils` と同じ中身。

**段階 3 の 13 に残したもの (`te::Engine` を使うところ)**

- Edit を作るところ: `MainComponent`、Mix Check の解析用 Edit、`RenderMain`、テスト。
- `te::Renderer::Parameters` を使う書き出しとバウンス (`RenderJob`、`ExportComponent`、`TrackBouncer`)。
- `AudioDevices` の `TracktionBridge` (tracktion の hosted デバイス)。
- プラグインの登録 (`createEngine` の `createBuiltInType`) と、`PluginHost::restore` が tracktion の一覧を読む引き継ぎ。
- `HostedPlugin` が tracktion から読むレートとブロックの大きさ (プラグインの層。エフェクトの Rust 移植と同時に触らないよう、今回は外した)。
- オーディオクリップのループ情報 (`CoreSong.cpp` の `te::AudioFile::getInfo().loopInfo`)。tracktion がそのファイルを伸ばすかどうかを、tracktion と同じに決めるためのもの。tracktion の再生がなくなれば要らなくなる。
- `EditSync` の `forceFileUpdate` (Edit の中のクリップ)。
- `RenderMain` の書き出しの形式 (コンソールのレンダラー、Edit を使う)。

**確かめたこと**

- `tests/AudioDevicesTests.cpp` (`--sync-test`): 設定の引き継ぎ (アプリのキーは写し、tracktion のキーは写さない。`Carve.settings` にすでにある値は上書きしない。一度だけで、消した値が戻らない)。
- 動いているアプリで: このマシンの `Carve.settings` (段階 3 の 12 のビルドで作ったもの) に、起動すると最近の曲、フォルダー、最近の音源などが写り、印が付いた。`Settings.xml` は変わらない。Cua Driver はデーモンが起動せず (権限の確認に答えない) 使えなかったので、画面の操作はしていない。
- 音が変わらないこと: main のビルドとこのビルドの `carve-render --demo` (tracktion と `--core`) の WAV は、`data` と `fmt` のチャンクが一致する (BWAV の日時だけが違う)。
- UI playground: 全 271 枚のスナップショットが main と同じ (Sound Library の 2 枚は `--snapshot-all` のときだけ非同期の文言の時刻で揺れ、1 枚ずつ撮ると同じ)。
- `--check` (carve-tests 367 件、Quint)、`--sync-test` (27 件)、`--check-core-playback` (56 項目)、`--check-core-export` (21 項目)、`--check-signal-path` (61 項目、落ちたもの 0)、`--check-note-offs` (6 通りのうち残った音 0)、`scripts/fuzz.sh --replay` (31 入力)、変えた .cpp 27 本の clang-tidy、PCH なしの構文チェック (Rust あり・なし)、App Store 版の構成で変えたファイルの構文チェック: 通る。

### 段階 3 の 13 の前に: Carve のプラグインを殻から離す (2026-12-13)

段階 3 の「まだ Edit に頼っているところ」のうち、プラグイン側のものを片付けた。carve-core の再生と書き出しは、Carve のプラグインについて `te::Plugin` を一切触らない。

**作り**

- `src/plugins/LiveShared.h`: アプリのプラグイン (`KernelPlugin`) の Shared を、そのプラグインの `PLUGIN` ツリーで引ける登録簿。`KernelPlugin` は Shared を `shared_ptr` で別に持ち、作るときにツリーと一緒に登録する (kernel はそれを借りる)。最後の持ち主が手放すと消える。
- `makeCorePlugin (state, ownShared)`: 引数から `te::Plugin*` を外した。再生 (`ownShared` が false) と、Shared を自前で作れない型 (UTAU、Modelled Vocal、Break、Ducker) は、`LiveShared` からツリーで引いた Shared を借りる。`KernelCorePlugin` は殻ではなく Shared の `shared_ptr` を握る。
- GabberKick、SoundFont、ReferencePlayer も CorePlugin の型にした。レートに合わせて Shared に作るものは、`CoreTraits<K>::atRate` (`prepare` の前、メッセージスレッド) で作る。
  - GabberKick: ツリーのパッチ (`GabberKickPlugin::readPatch`) を、準備したレートで描く (`renderKick`)。借りた Shared では、もうそのレートのキックがあれば何もしない。アプリのプラグインは tracktion が最後に `initialise` したレートで描くので、carve-core の再生だけで使うとレートが合わず、再標本化で鳴る (鳴りはするが質は落ちる)。
  - SoundFont: フォントはツリーではなく generator のもの。`setSoundFontSource (core, file, bank, program)` を、Sampler の音と同じく `CoreRender` の `create` で書き出しと解析のときに呼ぶ。準備したレートで `makeSource` する。
  - ReferencePlayer: 自前の Shared では何も鳴らさず通すだけ (ミックスの書き出しはそれでよい)。ただし model のマスターのチェーンには入っていないので、carve-core の曲には今も出てこない (下の「残り」)。
- `CoreInstances` が返すのは `CorePluginRef { state, hosted }`。Carve のプラグインは `PLUGIN` ツリーだけで、`te::Plugin` は外部プラグイン (`hosted`) にしか渡さない。歌い手の準備のための `singer (generatorId)` を別にした。
- ミュートしたトラックの遅延: Edit と同じく数える。carve-core (`player.rs` の `prepare_against`) は、サイドチェインに聞かれていないミュートのトラックのエフェクトのチェーンも作り (動かさない)、その遅延を、グループ、リターン、マスターへの合流の待ち合わせに入れる。インスタンスがあるので、C++ の `Latencies` (オートメーションと時刻のずれ) もそれを数える。楽器の遅延は数えない (Carve の楽器には遅延がない)。
  - `--check-core-export` に「a limiter on a muted track」を足した。ミュートのトラックにだけ Limiter (96 サンプル) があり、同じグループの Ducker が時刻でトリガーを読む曲。直す前は tracktion と -18.3 dBFS ずれ、直したあとは -999 dBFS。出力全体の遅れはどのトラックにも同じで書き出しが削るので、時刻を読むもの (Ducker、オートメーション) がないと差は出ない。
  - 同じく「a SoundFont player」を足した (TinySoundFont の例のフォント)。

**段階 3 の 13 に残したもの (carve-core とアプリを te::Edit、EditSync、tracktion につなぐところ)**

プラグインの値と Shared:

- ツマミの値の置き場: セッション中のツマミの値は、まだ Edit の中の `PLUGIN` ツリーにある。`EditInstances` が Edit からそのツリーを探して `CoreInstances` に渡す。model の `PLUGIN` (`Generator::getInternalState`、`Effect` の状態) は保存と比較のときにしか取り込まれない (`EditSync` の `captureInternalState`)。model を唯一の置き場にするには、エディターが `te::AutomatableParameter` を通さずに model のツリーを書くこと、`isSameDocument` と undo の扱い (今はツマミの動きは undo に積まない)、Wavetable のテーブルのように状態を入れ直すと重いものの扱いを、同時に決める必要がある。今回は手を付けていない。 → 13a で片付けた (下の「段階 3 の 13a」)。
- `LiveShared` に登録するのは `KernelPlugin` (tracktion の殻) だけ。殻をなくすときは、エディターと sync が読み書きする Shared を、model の id で持つ持ち主 (sync の層) に移す。
- 歌い手の準備: `CoreInstances::singer` が `UtauPlugin` と `VocalModelPlugin` (殻) を返し、`compileClipsPreparing` が殻に音符を準備させる。準備を殻の外に出す必要がある。
- Break の音声と Ducker のトリガーは、EditSync (`syncDuckers` は Edit のクリップから) が殻の Shared に入れる。
- ReferencePlayer: アプリが Edit のマスターの殻に `setClips` と `setListening` で入れる。model の曲に無いので、carve-core の再生では参照曲を聞けない。
- GabberKick のキックを描くスレッドは殻にある (エディターでツマミを回したときの描き直し)。

外部プラグイン (`HostedPlugin`) が tracktion から使うもの:

- `te::Plugin` としての作成と状態 (`PluginHost::restore`、`createEngine` の登録、Edit の中のプラグインのリスト)。
- `baseClassInitialise` / `initialise` / `deinitialise` / `reset`、`applyToBuffer` (`te::PluginRenderContext`)、`getLatencySeconds`。
- `te::PluginInitialisationInfo` のレートとブロックの大きさ (段階 3 の 12 で外したもの)。
- 状態の保存 (`flushPluginStateToValueTree`) と、エディターのウィンドウ (`te::Plugin` のウィンドウの状態)。
- 書き出しで再生中のものを借りたときの初期化のやり直し (`prepareHosted`)。

ほかに Edit を使うところ (段階 3 の 12 の一覧のまま):

- Edit を作るところ (`MainComponent`、Mix Check、`RenderMain`、テスト)。`CoreRender` の `Host::edit` と `EditInstances`。
- `te::Renderer::Parameters` を使う書き出しとバウンス (`RenderJob`、`ExportComponent`、`TrackBouncer`)。
- `TracktionBridge`、プラグインの登録、`CoreSong` のループ情報 (`te::AudioFile`)、`EditSync` の `forceFileUpdate`、`RenderMain` の書き出しの形式。

**確かめたこと**

- origin/main (d8cd4ea) のビルドと `carve-render --core` の WAV の `data` チャンクを比べた。サンプルの 4 曲、デモ、曲 A〜G で、曲 B (外部プラグインのゆらぎ) 以外すべて同じ。曲 F には Kick Designer が入っている。
- `--check-core-export` (足した 2 曲を含めて全部通る)、`--check-core-playback`、`--check-reinitialise` (30 型で 0)、`--check-signal-path` (落ちたもの 0)、`--check-note-offs` (6 通りで 0)、`--check-rust-ports` (0)。曲 F の `--check-core-playback` で落ちる 2 行は、main のビルドでも同じ値で落ちる (前からのもの)。
- `--check` (carve-tests 367 件、Quint)、`--sync-test` (27 件)、RTSan の `--demo` (tracktion と `--core` で、どちらもエラー 0)、変えた .cpp の clang-tidy、PCH なしの構文チェック (Rust あり・なし)。

**EQ の移植の確かめ (E1 の残り)**

自分で作った曲で、E1 の前 (cd79586) と後 (d8cd4ea) を比べた。デモの曲の Chords と Bass に 4-Band EQ を挿し、7 つのパラメーター (Low-shelf gain、Mid freq 1、Mid gain 1、Mid Q 1、Mid freq 2、Mid gain 2、High-shelf gain) にオートメーションを付けた (44.1 kHz、9 秒)。オートメーションのレーンは tracktion の id (`Mid freq 1` など) で書く。プロパティ名 (`midFreq1`) で書くと効かない。

| 曲 | 差の RMS | 差のピーク | 差の大きいところ |
|---|---|---|---|
| 固定の設定 | -93.2 dBFS | -79.0 dBFS (0.755 s) | 音の大きい 0.7 s、2.8 s あたり |
| 滑らかに動かす (1/4 拍ごとの点、正弦の形) | -91.6 dBFS | -76.3 dBFS (3.413 s、元の音は -0.3 dBFS) | 6.7 s、3.6 s あたり。音の大きいところに散らばる |
| 端から端へ飛ばす (1/16 拍ごと、20 Hz〜20 kHz、±20 dB、Q 0.1〜4、曲がったカーブ) | -79.5 dBFS | -58.5 dBFS (6.537 s) | 1.4 s、5.8 s、6.5 s あたり。-60 dBFS を超えて違うのは 0.01% のサンプル |

tracktion の経路と `--core` でほぼ同じ数字。動かしても差は浮動小数の丸めの範囲で、E1 が見た -15.9 dBFS の差は、この曲では出なかった。E1 の数字は、同じ曲でない (別の比べ方や、モジュレーターなど) ためと考えられる。

### 段階 3 の 13a: ツマミの値を model に置く (2026-12-13)

上の「残したもの」の最初の項目 (ツマミの値の置き場) を片付けた。Carve のプラグインのツマミは、model の `PLUGIN` ツリーを書く。undo に積まれ、「*」にもすぐ出る。

**作り**

- `src/plugins/Parameter.h`
  - `plugins::Parameter`: プラグインの 1 つのパラメーター。値は木のプロパティにある。範囲、既定値、表示の文字列 (カーネルの `ParameterInfo` から) と、ジェスチャーを持つ。メソッドの名前は `te::AutomatableParameter` と同じにしたので、エディターの書き換えは型の付け替えで済んだ。
  - sync が結び付けるまでは、プラグイン自身の木を undo なしで書く。結び付けたあとは、model の木を曲の `UndoManager` で書く。ドラッグ 1 回 (begin から end まで) が undo 1 回になる。
  - 表示する値は、tracktion のオートメーションが動かしている今の値 (`setLiveValue`) を読む。書くのは保存される値。
  - `plugins::ModelBound`: `KernelPlugin` が実装する。`dynamic_cast` で引けるので、編集する側は殻の型を知らなくてよい。
- `KernelPlugin`: `getParameter` / `getParameterPtr` は `plugins::Parameter` を返す (`shared_ptr`。窓がプラグインより長く持っても安全)。`te::AutomatableParameter` は殻の中だけに残る (オートメーションと `applyToBuffer`)。
- `src/sync/PluginBinding.h`
  - `bindPluginStates`: 全体の同期のたびに、Edit の Carve のプラグインを model の木 (楽器は generator の `INSTRUMENT`、エフェクトは `EFFECT` の `PLUGIN`) に結び付ける。
    - 曲に木がないプラグイン (既定値で作ったばかりのもの) は、その木を末尾に undo なしで書く。保存の前の取り込みと同じ書き方で、AGENTS.md の「末尾への追加ならよい」に当たる。
    - 移行で名前の変わった古いエフェクトの木は、1 回だけ殻の木で置き換える。
  - `applyModelPluginState`: model の木が変わったら (ツマミ、プリセット、undo)、結ばれた殻の木に写す。プロパティは 1 つずつ写す。子は違うものだけ入れ替える (Wavetable のテーブルのような重い読み直しは、変わったときだけ起こる)。そのあと tracktion のパラメーターに読み直させる。
    - 写さないもの: 殻だけのもの (id、エンジンの型、バイパス、窓の位置、チェーンの id、サイドチェインの配線、オートメーションのカーブ)。
- `EditSync`: `PLUGIN` の中の変更は、全体の同期ではなく上の写しで処理する。結ばれた殻がまだなければ、今までどおり全体の同期。`setUndoManager` で MainComponent の `UndoManager` を受け取る。
- 書き先を model に変えたもの: ノブ (`EngineKnobParameter`、`ParameterKnob`)、`ParameterSliderRow`、LayoutPage (`EngineLayoutParameters`)、エフェクトの窓 (一覧もレイアウトも)、Slate のメニューとスイッチ、Electric Bass、Bass / Piano / Vocal のノブ、EQ のハンドル、Ducker の図、コンプレッサーの図、Wavetable のノブ。
  - 工場出荷のプリセット (`replaceSettings`) とユーザーのプリセットの読み込みは、model の木を 1 回の undo で書く。Modelled Voice のキャラクターも 1 回の undo。
- Playground: フェイクの `AutomatableParameter` を消した。ストーリーには、自分の木だけを持つ本物の `plugins::Parameter` (`playground/StandInParameter.h`) を渡す。
- `spec/document.qnt`
  - ツマミの操作は、model の木への undo できる編集 (`SetKnob`) になった。同期は、木のない楽器に木を書き (`seed`)、殻は model に従う。
  - 不変条件に `liveFollowsSong` を足した。`knobsKept` は、ツマミの操作を undo したときにその値に戻ることを許すようにした。
  - トレースを作り直した。C++ の再生 (`QuintTraceReplay.cpp`) は、ツマミを model に書き、EditSync と同じ写しで殻に届ける。

**まだ殻と tracktion に残るもの**

- ツマミ以外の設定: Wavetable の osc のスイッチやテーブル、Electric Bass の奏法、Acoustic Drums のパッドごとの値と Comp のスイッチ、Kick Designer のパッチ (`setPatch`)、Modelled Voice の `liveLyric`。
  - これらは今も殻の木に `CachedValue` で書く。保存と比較のときの取り込み (`captureLivePluginState`) で model に入る。undo には積まれない (前と同じ)。
  - 取り込みは、この残りのために、移るまでの間だけ残している。ツマミについては、殻と model が同じなので何も書かない。
- 上の「残したもの」の 2 番目以降 (Shared の持ち主を model の id で持つこと、歌い手の準備、Break と Ducker の入力、ReferencePlayer のクリップ、GabberKick を描くスレッド) は手を付けていない。`LiveShared` も、まだ殻の木で引く。
- tracktion のオートメーションは殻のパラメーターを動かす (model→殻の写しは一方向)。オートメーションの対象の一覧 (`MainComponent`) と Lab は、今も `getAutomatableParameters` を読む。

**確かめたこと**

- origin/main (0543aaf) のビルドと `carve-render --core` の WAV の `data` チャンクを比べた。サンプルの 4 曲、デモ、手元の 20 曲 (曲 A〜G を含む) で、外部プラグインの入った 1 曲 (曲 B) 以外すべて同じ。その曲は、origin/main どうしでも毎回違う。
- Playground の全ストーリー (581 枚、英語と日本語) が、origin/main と `cmp` で一致した。
- `--check-core-export` (27 項目)、`--check-core-playback` (56 項目)、`--check-signal-path` (61 項目)、`--check-note-offs` (6 通りで 0)、`--check-reinitialise` (30 型で 0)、`--check-rust-ports` (0)。
- `--check` (carve-tests 367 件、Quint 5 本、変えた 15 ファイルの clang-tidy)、`--sync-test` (28 件。足したテスト: 「A knob is an edit of the song, and undoes as one」)、Quint のトレースの再生 (16 本、400 状態)、PCH なしの構文チェック (変えた 37 ファイル、Rust あり・なし)、RTSan の `--demo` (tracktion と `--core` で、どちらもエラー 0)。
- 動いているアプリの確認 (Cua Driver) はできなかった。画面がロックされていて、入力を受け付けなかった。

### 段階 3 の 13b: 外部プラグインを tracktion なしで (2026-12-13)

外部プラグイン (VST3 / AU) を、carve-core が `te::Plugin` を通さずに鳴らすようにした。

- `plugins::HostedInstance` (`src/plugins/HostedInstance.{h,cpp}`) が `juce::AudioPluginInstance` を直接持つ。tracktion の include はない。中身は、これまで `HostedPlugin` にあったホストの仕事のうち、tracktion に関わらないものすべて:
  - 準備 (レートかブロックの大きさが変わったときだけ `prepareToPlay`。VST3 の MIDI 入力が閉じたままになるのを避ける)
  - 書き出しの前の `startOver` (reset のあと、無音になるまで最長 20 秒、無音を流す。無音の判定は tracktion の `isAudioDataAlmostSilent` と同じしきい値 1/8000)
  - MIDI (押さえている音の記録、全音停止を note-off で送る、MPE のゾーンの送り直し、パニック)、チャンネルの合わせ方 (モノラル → 両側、ステレオ → 平均)、MIDI の出力
  - 状態 (base64)、レイテンシー、テール、チャンネル数
  - パラメーターの一覧。id は tracktion の `ExternalPlugin` と同じ (パラメーターの id か番号、オートメーションできるものだけ、同じ名前には番号)。保存されたオートメーションのレーンがそのまま見つかる。
  - 再生位置 (`PlayHead`)。テンポと拍子は、鳴らしている側が関数で渡す。
- 初期化は数える。tracktion の `baseClassInitialise` と同じ数え方で、使う側 (tracktion のグラフ、carve-core の再生、書き出し) が `addUser` / `removeUser` する。最初の 1 つで初期化し、最後の 1 つが外れたら終わる。レートかブロックの大きさが変わったら初期化し直し、呼んだ側が reset する。再生中のものを書き出しが借りたときの「初期化し直し」は `initialiseAgain`。再生のレートとブロックの大きさは、tracktion の id で持っていた表 (`theHostFormats`) をやめて、インスタンス自身 (`playbackFormat`) が持つ。
- `HostedPlugin` は、同じ `HostedInstance` を `std::shared_ptr` で持つ薄い `te::Plugin` になった。残っているのは、パラメーターを `te::AutomatableParameter` として見せること、tracktion の初期化をインスタンスの使い手 1 つとして数えること、`PLUGIN` 要素への状態の書き出し。アプリ (エディターのウィンドウ、プリセット、EditSync) が使う口 (`getAudioPluginInstance`、`getDescription`、`saveState`、`restoreState`、`startOver`) は名前を変えていない。
- `CorePluginRef::hosted` は `te::Plugin*` から `std::shared_ptr<plugins::HostedInstance>` になった。`CoreRender` の外部プラグインの経路 (準備、`prime`、ブロックの処理、サイドチェーンの配線、チャンネル数、レイテンシー、片付け) は `HostedInstance` だけを使う。オートメーションは Carve のプラグインと同じく model のレーンから読み (0〜1)、サブブロックの頭でパラメーターに入れる。オンかオフかは `PLUGIN` ツリーの `enabled` から読む。
- spec の `"type": "hosted"` と carve-core の FFI は変えていない。

**外部プラグインがまだ tracktion に頼っているところ**

- インスタンスを作るのは、いまも Edit の `HostedPlugin` (`EditSync` が `HostedPlugin::create` で作り、`EditInstances` がそこから `getHosted()` を取る)。model の plugin id で持つ持ち主 (sync の層) に移せば、Edit なしで作れる。
- プラグインの一覧と読み込み (`PluginHost`) は Carve のものだが、`PluginHost::restore` は tracktion の `PropertyStorage` から読む。
- エディターのウィンドウ (`PluginEditorWindow`) とプリセットバーは、`HostedPlugin` (`te::Plugin`) を受け取る。中で使うのは `getAudioPluginInstance` と状態だけなので、`HostedInstance` を受け取るように変えられる。
- テンポと拍子: carve-core は曲の `te::tempo::Sequence` を、tracktion のグラフは `edit.tempoSequence` を渡す。
- tracktion のグラフで鳴らすとき (carve-core のスイッチがオフ) のオートメーションは、`te::AutomatableParameter` のまま。
- モジュレーター (LFO など) の割り当ては、carve-core では外部プラグインにも Carve のプラグインにも効かない (前から。`AutomationSync` が tracktion のパラメーターにだけ付ける)。

**確かめたこと**

- origin/main (0543aaf) のビルドと比べた。曲 F (Ozone) の `carve-render --core` の WAV はバイト単位で同じ。曲 B (Pianoteq) は、いつものゆらぎの範囲で違う。
- `--check-core-export`: 曲 F は main と同じ 2 行が同じ dBFS で落ちる (前から)。曲 B は全部通る (差は -124〜-126 dBFS で main と同じ程度)。
- `--check-core-playback`: 曲 F は main と同じ 2 行。曲 B は「止めて書き出したあとに続けて鳴らす」(前から) のほか、「同じ曲を渡し直す」「再生中のミックス解析」が -126〜-132 dBFS の差で通ったり落ちたりする。main のビルドでも同じ行が同じ程度で揺れる (Pianoteq のゆらぎ)。
- `--check-reinitialise` (`carveHosted`: 初期化し直し、2 つ目のインスタンス、reset だけ、すべて同じ)、`--check-signal-path` (0)、`--check-note-offs` (6 通りで 0)。
- `--check` (carve-tests 367 件、clang-tidy、Quint)、`--sync-test` (28 件。読み込めない外部プラグインのインスタンスのテストを足した)。変えた .cpp の clang-tidy。
- PCH なしの構文チェックを、Rust あり・なし・App Store (`CARVE_PLUGIN_HOSTING=0`、VST3 / AU のホストなし) の 3 通りで、変えたファイルと `HostedPlugin` を使うアプリのファイルに回した。
- 動いているアプリでの確かめ (曲 B を開いて Pianoteq のエディター、carve-core で再生、保存して開き直す) は、cua-driver のデーモンは動いたが、画面がロックされていてアクセシビリティが使えず、できていない。

### 段階 3 の 13a/13b の残り: model の plugin id で持つ (2026-12-13)

carve-core の再生と書き出しは、どのプラグイン (Carve のものも外部のものも) についても、Edit からプラグインを探さなくなった。

- **持ち主**: `plugins::LiveShared` (`src/plugins/LiveShared.h`) を、model の plugin id (`inst:<generator id>`、`fx:<effect id>`) をキーにした持ち主に書き直した。カーネルの `Shared` (ノートの準備、Break の音、Ducker のトリガー、GabberKick の描き直し) と、外部プラグインの `HostedInstance` を、キーごとに 1 つ持つ。寿命は sync が決める (`EditSync` が束ねたキーを覚え、消えたものと自分が消えるときに `forget`)。tracktion の殻は、sync が作るときに `LiveShared::ScopedCreation` でキーを渡され、同じ `Shared` / `HostedInstance` を使う。殻を作り直しても (再初期化、型の入れ替え) インスタンスは作り直さない。
- **carve-core が読むもの**: `sync::ModelInstances` (`src/sync/ModelInstances.{h,cpp}`) が、曲の `PLUGIN` ツリー (ジェネレーターの内部状態、エフェクトの状態) と持ち主のインスタンスから `CorePluginRef` を作る。サイドチェーンの配線は `SIDECHAINCONNECTIONS` から、なければ tracktion の `guessSidechainRouting` と同じ推測 (`guessSidechainWires`)。コンプレッサーがトリガーを聞くかも曲から決める。Ducker のトリガーは、キックのクリップを model から組み立てて (`syncDuckers`) 書く。EditSync が束ねていない曲 (コンソールの書き出し、解析) では、先に `storeMissingPluginStates` が、殻が読んだはずの状態を曲に書く。
- **ツマミでない設定も曲だけに置く**: Wavetable のスイッチとテーブル、Electric Bass / Bass Model のスイッチ、Acoustic Drums のパッドと Comp、Kick Designer のパッチ、ライブ入力の歌詞は、曲の UndoManager を通した書き換えになった (`ModelBound::writeSetting`、スライダーのドラッグは `beginSettingGesture` / `endSettingGesture` で 1 回の undo)。Wavetable のテーブルは変わったときだけ読み直す。保存のときに殻から状態を集める `captureLivePluginState` はなくなり、外部プラグインのチャンクだけを持ち主から書き戻す (`storeHostedPluginStates`)。`spec/document.qnt` の `capture` (legacy でないほう) は恒等写像になった。トレースは作り直しても変わらない。
- **ホイールとキーの刻み**: 同じツマミへの書き換えは、ほかの操作が挟まらず 700 ms 以内なら 1 つの undo にまとめる (`beginEditStep`)。
- **オートメーションの行き先の一覧** (MainComponent) は、Carve のパラメーターの表と `HostedInstance` のパラメーターから作る (`automatableParametersOf`)。
- `PluginHost::restore` は、設定のフォルダーの `KnownPlugins.xml`、なければ前の `Settings.xml` の `knownPluginList64` を読む。tracktion の `PropertyStorage` は通らない。

**まだ tracktion に頼っているところ**

- tracktion のグラフでの再生 (carve-core のスイッチがオフ)。殻 (`KernelPlugin`、`HostedPlugin` など) はこの経路のためだけにある。13c で消す。
- Edit を作ること。EditSync はいまも曲を Edit に写し、殻を作る (持ち主へのキーの登録もそこで起きる)。
- 歌い手: `ModelInstances::singer` は Edit の `UtauPlugin` / `VocalModelPlugin` から歌い手を取る。歌い手を殻から出せば要らなくなる。
- carve-core の入口 (書き出し、解析、再生、MixCheck、Lab、`carve-render`) は、歌い手・マスタリングのオンオフ・書き出すトラックのために、いまも `te::Edit` を受け取る。
- Break の音は、殻が持ち主の `Shared` に書く (同じ `Shared` なので carve-core にも届く)。リファレンスの再生 (`ReferencePlayer`) は carve-core ではまだ鳴らない。
- エディターのウィンドウ (`PluginEditorWindow`) とプリセットバーは、まだ `HostedPlugin` を受け取る。Lab のオートメーションの一覧は `getAutomatableParameters` のまま。
- `te::Renderer` (スイッチがオフのときの書き出し)、`TracktionBridge`、`PluginManager` への型の登録、`te::Engine` を作ること。

**確かめたこと**

- origin/main (eec93eb) のビルドと比べて、サンプル曲 4 つと曲 A・C・D・E・F・G の `carve-render --core` の WAV はバイト単位で同じ。
- UI playground の `--snapshot-all` 291 枚が main と同じ。
- `--check-core-playback`、`--check-core-export`、`--check-reinitialise`、`--check-signal-path`、`--check-note-offs`、`--check-rust-ports` すべて 0。
- carve-tests (368 件)、carve-sync-tests (29 件。保存で状態を集めるテストを、束ねた曲への書き換えのテストに書き直した)、型の分岐・層・翻訳ほかの検査、変えたファイルの clang-tidy、`scripts/check-specs.sh`、`scripts/fuzz.sh --replay`。
- PCH なしの構文チェックを Rust あり・なし・App Store の 3 通りで、変えた .cpp に回した。

### 段階 3 の 13c: carve-core だけで鳴らす (2026-12-13)

再生、書き出し、バウンス、Mix Check、`carve-render` は carve-core だけで動く。tracktion のグラフで鳴らす道と、それを選ぶスイッチはなくなった。

- **参照を先に取った**: tracktion がまだ書き出せたビルド (4ed7386) で、`--check-core-export` と `--check-core-playback` の組み込みのシナリオ (サンプル曲 4 つの曲全体・途中からの範囲・ステム、ミュートしたトラックのリミッター、SoundFont、サンプル曲の再生) を tracktion で鳴らし、`tests/references/core-references.json` (57 KB) に残した。チャンネルごとに、4800 サンプル (48 kHz で 0.1 秒) ごとの RMS を 0.01 dB 単位で、長さとピークと一緒に持つ。WAV そのものは持たない。
- **検査の土台を替えた**: 2 つの検査は carve-core だけで鳴らし、残した参照と比べる (どの窓の音量も 0.1 dB 以内、長さが同じ)。加えて carve-core の中での約束を確かめる: 再生は書き出しと同じ音 (レイテンシ分ずらしてサンプル単位。プラグインが書き出しの先回しで先に走り、LFO の位相がずれる曲は 0.1 秒ごとの音量で 0.5 dB 以内)、再生中に渡し直しても解析を走らせても 1 サンプルも変わらない、一時停止中の書き出しは誰も鳴らしていない曲からの書き出しと同じ、など (もとからあったもの)。`scripts/compare-core-render.py` (2 つのエンジンを比べる) は役目がなくなったので消し、CI の carve-core bridge では `--check-core-export` を回す。
- **失ったもの**: tracktion とのサンプル単位の一致 (-130 dB) は、もう確かめられない。参照は音量の包絡なので、0.1 dB に満たない差、窓の中での位相やずれ、音楽より 60 dB 以上小さい変化は見えない。参照は作り直せない。意図して音を変えたシナリオは `CARVE_WRITE_CORE_REFERENCES=core` で carve-core の音から書き直し、以後は「変わっていないこと」の検査になる。ユーザーの曲を渡したときは比べる参照がない。
- **スイッチ**: `corePlayback` の設定と設定画面の「試験中の機能」はなくなった。保存されている値は読まない (消しもしない)。`CARVE_CORE_PLAYBACK` 環境変数も読まない。デバイスが開けず carve-core が始まらないときは、何も鳴らない (トランスポートは位置とループを覚えておくだけ)。
- **書き出し・バウンス**: `app::RenderJob` は carve-core だけで書く。tracktion に戻す道がなくなったので、carve-core がまだ鳴らせないトラック (読めない音声ファイル、伸縮・ループ・フェード・逆再生した音声クリップ、それをサイドチェーンで聞くもの) は、書き出しから外して、結果の表示に「書き出さなかったもの」として出す (前は tracktion で書き出していた)。Pattern モードのパターンのバウンスも carve-core で書く (`CoreExport::prepare` に audition を渡す)。`te::Renderer::Parameters` は依頼を運ぶ入れ物として残っている。
- **鍵盤とプレビュー**: `MidiInputController` と `previewNote` は carve-core にだけ送る。tracktion のライブ MIDI の道 (`injectLiveMidiMessage`、`playGuideNote`) は使わない。`tests/LiveInputNoteOffs.cpp` は、トラックを聞くかわりに `OtherEngine` として鍵盤を受け取って確かめる。
- **`carve-render`**: 既定が carve-core になった (`--core` は受け付けて何もしない)。WAV は 32 bit float で、`--core` のときと同じファイル。`.ogg` / `.m4a` / `.mp3` と `--game-loop` は、書き出しウインドウと同じ `CoreExport` と先回し (RenderPreroll) で書く。`.tracktionedit` の入力と `CARVE_LOG_MIDI` (tracktion 側の MIDI の記録) はなくなった。
- **`--check-note-offs`**: tracktion の再生に MIDI を覗くプラグインを挿していたもの (`tests/NoteOffPlayback.cpp`) を消し、carve-core の再生で同じ 6 つのシナリオを耳で確かめるものにした (`tests/CorePlaybackCheck.cpp`)。次の配置の手前の窓で無音なら止まっている。ノートを伸ばしたシナリオで、その窓が鳴りっぱなしを聞き取れることも確かめる。
- **ビルド**: `CARVE_RUST_WAVETABLE` は常に ON (OFF にすると configure が止まる)。CI の macOS のジョブ (test、no-pch、nightly) にも Rust を入れた。

- **リファレンスとアナライザー**: tracktion のグラフがなくなると、マスターの最後に挿していたリファレンスの再生 (A/B) とアナライザーも鳴らなくなる。そこで carve-core の再生のときだけ (`sync::Listening::monitors`)、マスターのチェーンの最後にこの 2 つを足す。`MainComponent` は 2 つの殻を `LiveShared` のキー (`fx:app-reference-player`、`fx:app-master-analyzer`) の下で作る。そのため、ファイルを読む殻・ウインドウ・carve-core が同じ `Shared` を使う。`ModelInstances::effect` はこの 2 つの id に既定の状態を返す。`MasterAnalyzerKernel` は carve-core の型に加えた。リファレンスの読み込みは、デバイスのレートで行う (`ReferencePlayerPlugin::setPlaybackRate`)。書き出しには入らない。`--check-core-playback` で、A ではミックスがそのまま通ってアナライザーが測ること、B ではミックスの代わりにリファレンス (220 Hz の正弦波) が 0 dB で鳴ることを確かめる。
- **playground**: TransportBar のストーリーは、Edit の偽のトランスポートを動かすのをやめ、止まったままのエンジン (`OtherTransport`) を渡す。

**確かめたこと**

- 13c より前の `--core` と比べて、サンプル曲 4 つ、デモ、曲 A・C・D・E・F・G の WAV はバイト単位で同じ (曲 B は除く)。
- `--check-core-export`、`--check-core-playback`、`--check-note-offs`、`--check-signal-path` (61 件)、`--check-reinitialise`、`--check-rust-ports` すべて 0。`--check-dry-replay` (曲 C) も 0。
- `./run.sh --check` (carve-tests 368 件、Quint ほか)、carve-sync-tests (29 件)、変えた 20 ファイルの clang-tidy、PCH なしの構文チェック (通常と App Store)、`scripts/fuzz.sh --replay`。Rust なしのビルドはもうない。
- UI playground の `--snapshot-all` (en・ja)。変わったのは設定の 3 枚 (スイッチの段がなくなった) と、なくなった 1 枚 (スイッチのストーリー) だけ。
- アプリを起動すると carve-core で鳴らす (ログの "carve-core plays the song")。cua-driver の CLI は呼び出しごとに要素の読み取りが消えるので、画面の操作 (再生、undo、保存、書き出し、Mix Check、曲 B の Pianoteq、歌のトラック) はできていない。

**サイドチェインの 6 dB の差 (13c2 で解決)**

- `--check-signal-path` の「コンプレッサーを 12 dB 大きいトラックでキーする」で、tracktion は静かなトラックを 11 dB、carve-core は 17 dB 下げていた。
- 原因は carve-core の音量。キーにするトラックは +12 dB を指定している。tracktion の音量のパラメーターはフェーダー位置 0〜1 の範囲に収めるので、上限の +6 dB になる。carve-core の `mixer.rs` の `fader_position` は上限を設けず、+12 dB をそのまま掛けていた。
- 確かめ方: 13c より前のビルドで、同じ曲を tracktion と carve-core の両方で描画した。
  - キーのトラックを 0 dB にすると、どちらも -6.0 dB 下がり、同じ値になる。
  - +12 dB にすると、tracktion は -12.0 dB、carve-core は -18.0 dB 下がった。キーのトラック自身の出力も、carve-core のほうが 6 dB 大きかった。
  - パン (-1、0、1) を変えても差は変わらない。配線とパン則は関係ない。
- 直し方: `fader_position` を 1 (+6 dB) で頭打ちにした。センドの量にも同じ関数を使っている。tracktion のセンドのパラメーターも 0〜1 なので、これで同じになる。
- ミキサーのフェーダーは +6 dB より上を指定しないので、アプリで作った曲の音は変わらない。サンプル曲 4 つ、デモ、曲 A・C〜G の WAV は、直す前とバイト単位で同じだった。
- 検査の範囲は、13c より前の -14〜-4 dB に戻した (いまは -11.2 dB)。

**まだ tracktion に頼っているところ**: 13c2 の節の終わりにまとめ直した。

### 段階 3 の 13c2: 歌い手と carve-core の入口を Edit から離す (2026-12-13)

13c の残りのうち、歌い手と、carve-core の入口を Edit から離した。EditSync をアプリから外すところまでは届いていない (下の「13d の前に残っているもの」)。

- **歌い手を殻から出した**。ノートの準備は `plugins::UtauSinger` と `plugins::VocalModelSinger` (`src/plugins/UtauSinger.{h,cpp}`、`VocalModelSinger.{h,cpp}`) がする。どちらも tracktion を使わない。持ち主は `LiveShared` で、キーは generator の model id (`inst:<id>`)。`forKey` が、そのキーの `Shared` に書き込む歌い手を作るか、あるものを返す。
  - `UtauPlugin` と `VocalModelPlugin` は薄い殻になった。sync が作るとき (`ScopedCreation` のキーがあるとき) は持ち主の歌い手を使い、そうでなければ自分専用の歌い手を持つ。エディターのための関数は歌い手に渡すだけ。
  - `ModelInstances::singer` は、持ち主の歌い手を返す。そのとき曲から設定を伝える: UTAU は音源と声 (`setVoicebank`、`setVoiceStyle`)、Modelled Voice はツマミの木と言語 (`setState`、`setEnglish`)。Modelled Voice の歌い手は、ツマミ (folds、Strength、Speed) とライブの歌詞を、渡された PLUGIN ツリーから読む。
  - 準備の結果を使い回すかどうか (`compileClipsPreparing`) は、殻の `state` を見なくなった。代わりに generator の INSTRUMENT を入力に含める。歌い手の見分けは `weak_ptr` で付ける。
  - 再生中かどうか (音源のフォルダーを見直さない条件) は、Edit のトランスポートでなく `UtauSinger::setTransportPlaying` で伝える (`CorePlayback::play` / `stop`)。13c からは Edit のトランスポートが動かないので、この条件はずっと偽になっていた。
  - 歌い手の合成を待つ `waitForVoiceRenders` と、残りを数える `countPendingVoiceNotes` は、曲 (`model::Song`) を受け取る (`src/sync/SongPlugins.{h,cpp}`)。書き出し、解析、`renderWithCore` は、曲を組み立てたあと (歌い手がノートを準備したあと) に自分で待つ。
- **carve-core の入口が `te::Edit` を受け取らなくなった**。
  - `CorePlayback::start (devices, error)`、`CoreAnalysis::prepare (song, rate, error, mastering)`、`renderWithCore (song, rate, length, error, mastering)`。マスタリングを鳴らすかは引数で渡す。
  - 書き出しは `CoreExportRequest` (ファイル、範囲、レート、ブロック、書き出すトラックを曲の名前で、マスターのプラグイン、マスタリング) を受け取る。まだ `te::Renderer::Parameters` を作る呼び出し側 (Export ウィンドウ、トラックのバウンス、チェック) のために、`coreExportRequestOf (params)` が変換する。プリロールは `applyPreroll (file, time, block, rate)`。
  - Edit の `storeMissingPluginStates` を呼ばなくなった。曲が状態を持たないプラグインは、`ModelInstances` がその型の初期値で作る (`newInstrumentState`)。新しいシンセ (Slate) の初期の音 (矩形波、開いたローパス) も、ここで決める。`InstrumentSync` の殻もこれから作るので、両者は同じになる。
  - ゲームループの範囲 (`getGameLoop (song, rate)`) と曲の長さ (`songLengthSeconds`) は、曲のテンポマップ (`tempoSequenceOf`) から求める。
  - `carve-render` の書き出しは、Edit なしで `CoreExportRequest` を組み立てる。ただし、まだ曲を Edit に写している。外部プラグインのインスタンス、Break の音、Ducker のトリガー、GabberKick の描き直しを、殻が持ち主に書くからだ。写さないと、曲 A と曲 F の WAV が変わった (Edit なしで試して確かめた)。
- **`sync::Audition`** は `src/sync/Audition.h` に移した (`auditionLengthBeats` も)。曲だけを見る関数 (`storeHostedPluginStates`、`forEachEffect`、`dropStaleInstrumentStates`) は `src/sync/SongPlugins.{h,cpp}` に移した。

**確かめたこと**

- サンプル曲 4 つ、デモ、曲 A・C〜G の `carve-render` の WAV は、直す前の main とバイト単位で同じ。曲 B は外部プラグイン (Pianoteq) が毎回揺れるので比べていない。Ogg とゲームループの書き出しも同じ。解析の JSON は、かかった時間の欄だけが違う。
- `--check-core-playback`、`--check-core-export`、`--check-reinitialise`、`--check-signal-path`、`--check-note-offs`、`--check-rust-ports`、`--check-dry-replay` (曲 E) がすべて通る。`--check-utau-resynthesis` は手元の音源で 14 件の想定外が出るが、直す前の main でも同じ 14 件。
- `carve-tests`、`carve-sync-tests`、`./run.sh --check`。

**13d の前に残っているもの** (13d で消すものと、まだそれを止めているもの)

消すもの:

- `te::Edit`、`EditSync` と、Edit に写す sync 一式 (`syncSongToEdit`、`ClipSync`、`InstrumentSync`、`EffectSync`、`MixerSync` の Edit 側、`AutomationSync`、`EffectChains`、`PluginBinding` の Edit 側、`storeMissingPluginStates`)。
- 殻: `KernelPlugin` と、それを継いだ Carve のプラグイン全部 (`UtauPlugin`、`VocalModelPlugin` ほか)、`HostedPlugin`、`TracktionBridge`、`PluginManager` への型の登録、`te::Engine`。
- ~~`coreExportRequestOf`、`applyPreroll (te::Renderer::Parameters&)`、`te::Renderer::Parameters` を作る呼び出し側~~ (13d B3 で消した)。

まだ止めているもの (13d より前か、13d の中でやる):

1. **殻が持ち主に書くもの**。外部プラグインの `HostedInstance` (`HostedPlugin` が作る)、Break の音 (`BreakPlugin::setSource`)、Ducker のトリガー (`syncDuckers` が Edit を受け取る。使うのはキックの名前だけ)、GabberKick の描き直し、サンプラーと SF2 の音 (再生のときだけ)。Edit を使わずに、曲から持ち主へ書く sync (歌い手の `forKey` と同じ形) が要る。これがないと、`carve-render` もアプリも Edit を作るのをやめられない。
2. **エディター**。Carve の楽器とエフェクトのエディターは、どれも `InstrumentEditorBase<殻の型>` の上にある (殻のパラメーター、`getShared`、`writeSetting`)。`PluginEditorWindow` とプリセットバーも `HostedPlugin` を受け取る。殻を消すには、エディターを「PLUGIN ツリー + 持ち主の `Shared` + `plugins::Parameter`」の上に載せ替える必要がある。数が多い (30 前後) ので、13d の最大の作業になる。
3. **Lab のオートメーションの一覧** (`getAutomatableParameters`)。`automatableParametersOf` に替える。
4. ~~**メーター**~~。13d (B3) で済んだ。
5. **アプリの残り**。トランスポート、Export ウィンドウ、バウンスは 13d (B3) で済んだ。ミキサーはエフェクトのウィンドウのためだけに Edit を受け取る (2 と一緒に消す)。
6. **音声クリップのループ情報**。`coreSongOf` は、伸縮するクリップを見分けるのに `te::AudioFile` (`te::Engine`) を使う (`toCoreSong` は `te::Engine::getEngines()` から取る)。JUCE のリーダーのメタデータで読み直す必要がある。
7. **検査**。`carve-sync-tests` (EditSync の性質と、Quint のトレースを EditSync で再生する `[quint]`)。undo と「未保存」(`isSameDocument`) の検査を、model と carve-core だけで再生するものに移す。`--check-dry-replay`、`--check-reinitialise`、`--audition-presets`、`CorePlaybackCheck` / `CoreExportCheck` も Edit を作る。

### 段階 3 の 13d の前に (B1): 持ち主を曲から埋める (2026-12-13)

13c2 の「まだ止めているもの」の 1、3、6 を片付けた。`carve-render` は Edit を作らない。アプリの再生と書き出しは、Edit でなく曲と `LiveSync` を読む。

- **`sync::LiveSync`** (`src/sync/LiveSync.{h,cpp}`)。carve-core が曲の木の外から読むものを、曲だけから `LiveShared` に埋める。キーは model id。殻はもう要らない。
  - 外部プラグインの `HostedInstance`。そのキーに同じプラグインのものがなければ作り、曲が持つ状態を戻す。あればそのまま使う (曲より新しい状態も残る)。型が変わったら消す。
  - Break の音と切り目 (`plugins::setBreakSource`。`BreakPlugin::setSource` も同じものを呼ぶ)。
  - Ducker のトリガー (`syncDuckerTriggers`)。Pattern モードの audition に合わせる。窓に出すキックの名前だけが Edit 側に残った (`syncDuckerNames`)。
  - サンプラーの音。
  - レートが分かっているとき (0 より大きいとき) だけ: SF2 のフォントと、GabberKick の描いたキック。パッチかレートが変わったときだけ作り直す。SF2 の serial は、殻と sync のどちらが出したものからでも続ける (カーネルは新しい serial しか受け取らない)。
  - 関数 `fillLiveShared (song, audition, rate)` と、曲を聞いて変わるたびに (メッセージループの 1 回にまとめて) 埋め直すクラス `LiveSync` がある。`LiveSync` は `setAudition`、`setSampleRate`、`flush` を持つ。
- **`carve-render`** は `fillLiveShared` だけをして描く。`renderSongToWav` から Edit がなくなった。
- **アプリ**。`MainComponent` は `EditSync` の隣に `LiveSync` を持つ。`EditSync` より先に作るので、まだ残る殻は `LiveSync` のインスタンスを使う。
  - carve-core の再生は、`LiveSync` を追いつかせてから読み込む。audition は `LiveSync` から、マスタリングは `masteringMode` から取る。Edit の resync を待たなくなった。
  - 書き出しの始めにも `LiveSync` を追いつかせる。
  - 保存と Mix Check のスナップショットは、`LiveSync` のインスタンスから外部プラグインの状態を取る。
  - Mix Check は自分の Edit を作らず、スナップショットで `fillLiveShared` を呼ぶ。
- **Lab** は Edit を作らない。
  - エフェクトのツマミは `effectParametersOf` から取る。`automatableParametersOf` と同じ表を読み、マスターとマスタリングのチェーンにも使える。
  - ツマミを回すと、曲のエフェクトの木に書く (`setEffectParameter`)。外部プラグインなら、そのインスタンスに書く。
  - ピアノロールのノートは、sync が carve-core のために組み立てるクリップから取る。
- **音声クリップのループ情報**は JUCE のリーダーで読む (`sync::saysItIsALoopOrANote`)。tracktion の `LoopInfo::init` と同じ読み方をする。
  - 読むもの: tracktion 自身の LOOPINFO、ACID、AIFF、Core Audio のテンポとキー。
  - テンポの情報がないとき、tracktion はファイル名やキューからテンポを推し量り、小節がちょうどになれば 4/4 のループとみなしていた (`deduceTempo`)。これも同じにした。
  - `coreSongOf` と `toCoreSong` は `te::Engine` を受け取らない。
  - `carve-sync-tests "[loopinfo]"` で tracktion の結果と比べる。作ったファイル 15 個で比べ、`CARVE_LOOPINFO_DIR=<フォルダー>` を付ければ手元のファイルとも比べる (サンプルパックの 356 ファイルで一致した)。
- **検査**
  - `--check-dry-replay` は、曲のエフェクトのツマミを `effectParametersOf` で回すようにした。13c2 から、Edit のパラメーターを回しても曲に届かなくなっていた。そのため、音の変わるツマミが見つからず (「no effect parameter tried changed the sound」)、後半の検査が走っていなかった。いまは曲 A・E・F でツマミを回し、後半も通る。
  - `--check-core-playback` は、アプリと同じく `LiveSync` を持って鳴らす。

**確かめたこと**

- サンプル曲 4 つ、デモ、曲 A・C〜G の `carve-render` の WAV は、直す前の main (dd5be0c) とバイト単位で同じ。曲 B は比べていない。
- 曲 A・C〜G の Ogg の書き出しは、デコードした PCM が同じ。Ogg のファイルそのものは、ストリームの serial が毎回変わるので比べられない。
- `--check-core-playback`、`--check-core-export`、`--check-reinitialise` (30 型で違いなし)、`--check-signal-path`、`--check-note-offs`、`--check-rust-ports` がすべて通る。`--check-dry-replay` は曲 A・E・F で通る。`--check-utau-resynthesis` は手元の音源で 14 件の想定外が出るが、main でも同じ 14 件。
- `./run.sh --check` (`carve-tests` 368 件)、`./run.sh --sync-test` (30 件)、`carve-sync-tests "[loopinfo]"`。
- 変えた .cpp 16 本の PCH なしの構文チェックを、通常と App Store (`CARVE_PLUGIN_HOSTING=0`) の 2 通りで回した。どちらも通る。Rust なしでは `RenderMain.cpp` と `MainComponent.cpp` が通らない。ただし通らない箇所は前からあったもので、Rust なしのビルドはもうない (13c2)。
- `scripts/fuzz.sh --replay` (31 入力)。RTSan で `--demo` を描いた (エラー 0)。
- Lab のスナップショット (曲 E、ツマミを回したもの) で、エフェクトのツマミ、ピアノロール、変えたトラックだけの描き直しを目で確かめた。

**まだ止めているもの** (13c2 の一覧のうち)

- 2 (エディター)、4 (メーター)、5 (Transport、Export ウィンドウ、TrackBouncer、ミキサー、プレイリスト) は B2 と B3 の作業。
- アプリはまだ `EditSync` を持つ。`EditSync` の resync が終わると `onEditChanged` が来て、それが carve-core の再読み込みのきっかけになっている。曲を聞くきっかけに替えるのは、`EditSync` を消すときにやる。
- Mix Check の `fillLiveShared` は audition なしで Ducker のトリガーを書く。そのため、Pattern モードで再生中だと、次に曲が変わるまで再生側のトリガーが曲全体のものになる (前に Edit を写していたときも同じだった)。
- 7 (検査) のうち、`[quint]` の EditSync の再生と、`CoreExportCheck`、`--check-reinitialise` は、まだ Edit を作る。

### 段階 3 の 13d (B3): トランスポート、メーター、書き出しを Edit から離す (2026-12-13)

13c2 の「まだ止めているもの」の 4 と 5。アプリのこの部分は、もう `te::Edit` も tracktion の型も受け取らない。

- **テンポマップ**: `sync::TempoMap` (`src/sync/TempoMap.h`)。曲 (`model::Song`) から作り、拍と秒の変換 (`secondsAt`、`beatAt`) とその拍のテンポ (`bpmAt`) を返す。中身は `tempoSequenceOf` (`SongTempo.cpp`) なので、Edit の `tempoSequence` とビット単位で同じ。ヘッダは tracktion を名前で出さない。UI Playground は、曲の最初のテンポで一定の代役 (`src/playground/FakeTempoMap.cpp`) をリンクする。
- **トランスポート**: `Transport` は秒 (`double`) と秒の範囲 (`juce::Range<double>`) を持つ。`TransportBar` と `MidiInputController` はコンストラクターで Edit を受け取らなくなり、拍と秒の変換は `TempoMap` を通す。ループ範囲の比較 (1e-6 秒) とプレイヘッドの折り返しは前と同じ。
- **フェーダーのテーパー**: `src/app/FaderTaper.h` (`dbToFaderPosition`、`faderPositionToDb`)。tracktion の式 (`decibelsToVolumeFaderPosition`) をそのまま書き写したもので、carve-core の `fader_position` と同じ意味。
- **メーター**: `LevelMeterView` は carve-core のピーク (`PeakSource`) だけを読む。`te::LevelMeasurer` の経路と、ミキサーが tracktion のトラックを探して `getLevelMeterPlugin` を読む経路は消した。Playground のストーリーは、carve-core と同じ形のピークを渡す (`peaksOf`)。
- **ミキサーのストリップの CPU 表示を消した**。tracktion がプラグインごとに測った時間 (`getCpuUsage`) と、歌い手などの別スレッドの時間を足していた。13c からは Edit が鳴らないので、0% のままだった。carve-core にはトラックごとの負荷を返す口がまだない。
- **書き出しとバウンス**: Export ウィンドウ、`TrackBouncer`、`RenderJob` は `CoreExportRequest` を組み立てる。`coreExportRequestOf` と `applyPreroll (te::Renderer::Parameters&)` は消した。
  - `CoreExportRequest::time` と `GameLoop::range` は秒の範囲 (`juce::Range<double>`) になった。サンプルへの丸めは前と同じ (`te::toSamples`)。
  - ミックスダウンは、書き出すトラックを指定しない (全部)。`carve-render` と同じ要求になる。
  - ステムとバウンスは、そのトラック (generator の id か `group:<id>`) と、すべてのリターン (`sync::stemTrackIds`)。
  - ステムの一覧 (`planStems`) は、Edit のトラックでなく曲から作る。generator (鳴るもの、並び順) のあとにグループ。グループに入った generator は、グループのステムに含まれる。ミュートとソロの扱いは `applyMixerState` と同じ (グループのソロはメンバーのソロ)。
  - マスタリングを通すかは、ウィンドウのチェック (書き出し) か、そのときのマスタリングモード (バウンス) を要求に書く。前は Edit のフラグを経由していた。
  - リファレンスのトラックは、ミックスに入らない。これは型の表の `heardInMix` (`GeneratorTypes.cpp`) で読む。型の名前で分けない。
- `CoreExportCheck` と `CorePlaybackCheck` も `CoreExportRequest` を組み立てる。ただし、まだ EditSync で曲を Edit に写している (13c2 の 1)。

**確かめたこと**

- サンプル曲 4 つ、デモ、曲 A・C〜G の `carve-render` の WAV (ゲームループの WAV を含む) は、直す前の main (dd5be0c) とバイト単位で同じ。Ogg (ゲームループを含む) は、デコードした PCM が同じ。曲 B は比べていない。
- Export ウィンドウのミックスダウンは、`carve-render` の書き出し (`renderSongFile`) と同じ要求になる (トラックの指定なし、範囲は曲の長さ + 1 秒の尾、ブロック 512 のとき)。実際のアプリでの書き出しは、画面がロックされていて Cua Driver で操作できず、確かめていない。
- `--check-core-export` (ミックス、途中から、ステムを tracktion の参照と比べる)、`--check-core-playback`、`--check-note-offs`、`--check-signal-path`、`--check-reinitialise` が通る。
- UI Playground の 289 枚のスナップショットは、main とバイト単位で同じ。
- `./run.sh --check`、`carve-sync-tests`。PCH なしと `CARVE_APP_STORE=1` で、変えたファイルを構文検査した。

**残っているもの**

- **ミキサーのエフェクトのウィンドウ**。`MixerComponent` と `MixerWindow` は、エフェクトのエディターを開くためだけに Edit を受け取る (`findEffectPlugin` で殻の `te::Plugin` を探す、`te::Plugin::Ptr` で開いている間それを保つ、Ducker のトリガーの選択で `findEffectChainSite`)。13c2 の 2 (エディターを殻から離す) と一緒に消す。
- `EffectGraphs.cpp` (Ducker のグラフが 1 拍の秒数を求めるところ) と `CoreSongBench.cpp` は、まだ Edit のトランスポートを読む。13c から Edit のトランスポートは動かないので、Ducker のグラフはいつも曲の頭のテンポを使う (テンポが変わる曲でだけずれる)。殻の `DuckerPlugin` を読むグラフなので、エディターと一緒に直す。

### 段階 3 の 13d の前に (B2・B2b): エディターを殻から離す (2026-12-13)

13c2 の「まだ止めているもの」の 2 (エディター) と、B3 の残り (ミキサーのエフェクトのウィンドウ、Ducker のグラフのテンポ)。エディターはもう殻 (`te::Plugin`) を受け取らない。

- **ターゲット** (`src/plugins/PluginTarget.h`)。ウィンドウが編集するものは、プラグインの model id (`LiveShared::instrumentKey` / `effectKey`)、曲の中の PLUGIN の木、曲の UndoManager の 3 つ (`PluginRef`)。ツマミは `plugins::Parameter` で木に書き、ツマミでない設定は `ModelBound::writeSetting` で書く (13a、13a2)。メーターや押されている鍵盤など、鳴らして初めて分かるものは、model id で `LiveShared` の Shared から読む。ウィンドウはターゲットを自分で持つので、下から消されることはない。プラグインが曲から消えたら (`isInSong`)、自分を止める。
- **楽器のエディター (B2)**。11 種 (Slate、DrumSynth、Piano、BassModel、ElectricBass、AcousticDrums、VocalModel、GabberKick、SoundFont、Break、Utau) と Wavetable の操作部が、種類ごとのターゲット (`src/plugins/InstrumentTargets.h`) を編集する。ターゲットは殻と同じ名前を持ち、殻の static の補助関数を共有するので、両方が同じものを保存する。`InstrumentEditorBase` は tracktion を include しない。
- **エフェクトのウィンドウ (B2b)**。`EffectParameterWindow` は `EffectWindowSource` (`PluginRef`、グラフの文脈、サイドチェーンの選択肢) から開く。ツマミの一覧はカーネルの表から作る (`EffectTarget`、`src/plugins/EffectTargets.h`)。
  - グラフ (`createEffectGraph`) は PLUGIN の型で引く表になった。EQ、Overtop、Stereo Imager、Bus Compressor、Ducker の 5 つ。型ごとのターゲットを持つ。
  - ゲインリダクションのメーターは、エフェクトの型の表 (`EffectDescriptor::gainReductionOf`) が model id の Shared から読む。殻の `GainReductionSource` は消した。
  - エフェクトが鳴っているか (メーターを 0 に戻すか) は、殻の `isEnabled` でなく、曲の EFFECT の `enabled` と、マスタリングのチェーンならマスタリングモードで決める (ミキサーが `EffectGraphContext::isActive` として渡す)。
  - Ducker のグラフの 1 拍の秒数は、アプリの `Transport` の位置での `sync::TempoMap` のテンポ。前は Edit のトランスポートを読んでいて、13c からは動かないので、いつも曲の頭のテンポだった。トリガーにしているキックの名前も、殻 (`syncDuckerNames` が書いていた) でなく曲から読む。
- **ミキサー**。`MixerComponent` と `MixerWindow` は Edit を受け取らない。エフェクトは曲の中を id で探す (`sync::forEachEffect`)。開いたウィンドウは、開いたときの PLUGIN の木 (外部プラグインなら `HostedInstance`) を覚え、曲がそれと違うものを持ったら閉じる。
- **外部プラグインのエディター**。`PluginEditorWindow` は、sync が model id で持つ `HostedInstance` から開き、開いている間それを持つ。エディターはインスタンスより先に消す。プリセットの帯もそのインスタンスに対して働く。`PresetBar (te::Plugin&)` と `PluginPresets (te::Plugin&)` は消した。
- **ドラムキットのパッド**。carve-core が、ドラムキットの楽器に渡す MIDI を数える (`NoteMonitorKernel`、`CoreRender` の再生のときだけ)。数は model id で `LiveShared::monitorKey` の Shared に置き、パッドはそれを読む。音は変えない。13c から Edit が鳴らないので、パッドは再生しても光らなくなっていた。音の長さ (光る長さ) は、sync が埋めるサンプラーの Shared から読む。UI Playground の `NoteMonitorPlugin` の代役は消した。
- **殻の片付け**。エディターだけが使っていた殻のメソッドを消した: 名前付きのツマミ (`ParameterPtr`)、メーターや状態を読むもの、エディターから設定を書くもの (`setTechnique`、`applyCharacter`、`importTable` など)。殻に残っているのは、tracktion に見せるためのものと、ターゲットや carve-core が共有する static の補助関数だけ。キャラクターのテストは、`VocalModelTarget` で曲の木に対して回す。
- **ベンチ** (`CoreSongBench.cpp`) は、アプリの `Transport` で頭に戻して止める。DrumSynth のプリセットはターゲットに当てる。
- 使われていなかった「サンプルを読み込み中」の進捗 (Edit のサンプラーを数えていて、読み込みが同期なので一度も出なかった) を消した。リファレンスプレイヤーのクリップの開始位置は、Edit のテンポでなく `TempoMap` で求める。

### 段階 3 の 13d-1: アプリとテストが te::Engine を作らない (2026-12-13)

アプリも、テストも、`carve-render` も、もう te::Engine、Edit、EditSync を作らない。13d-2 では、使われなくなったコードとビルドの依存を消すだけになる。

- **アプリ**: `MainComponent` は `LiveSync` (model id で Shared と外部プラグインのインスタンスを持つ) だけを作る。起動時はプラグインの一覧 (`startPluginHost`、`src/AppSetup.h`) を読むだけで、エンジンは作らない。オーディオデバイスは `AudioDevices` が直接 carve-core に渡す。
- **リファレンスプレイヤーとマスターのアナライザー**: tracktion のプラグインでなく、ふつうのクラス (`plugins::ReferencePlayer`、`plugins::MasterAnalyzer`) になった。カーネルの Shared は model id (`referencePlayerEffectId`、`masterAnalyzerEffectId`) で `LiveShared` に置き、carve-core がマスターの最後で鳴らす (`Listening::monitors`)。carve-core は、読み込んだ音声ファイルを、パスと更新時刻が同じときだけ使い回す。
- **未保存の判定**: Edit の `hasChangedSinceSaved` を見るのをやめた。外部プラグインの中のツマミは `LiveSync::onHostedPluginChanged` で知り、そのとき保存時の曲と比べる (`isSameDocument`)。新しく作られた Carve のプラグインの状態は、曲に書いてから比べる (`storeMadeUpPluginStates`)。
- **テスト**: Quint のトレースの再生、`SyncProperties`、`LoopInfoTests` は model と `ModelInstances` だけで回る。`--check-core-playback` と `--check-note-offs` は検査用のオーディオデバイス (`tests/ManualAudioDevice.h`) で、`--check-core-export` は `LiveSync` で、UTAU の検査は `tests/SongPreparer.h` で、プリセットの試聴と Web 用の書き出しは `EffectTarget` で回す。`--check-reinitialise` は carve-core のプラグイン (`CorePlugin`) を比べる。やめた検査とその理由は DEVELOPMENT.md の「te::Engine なしにしたときにやめた検査」。
- Lab のクリップの時刻は `sync::TempoMap` で求める。`CorePlugin.h` は tracktion を include しない (オートメーションの時刻は秒の `double`)。アプリのヘッダ 8 つから tracktion の include を外した。

**確かめたこと**

- サンプル曲 4 つ、デモ、曲 A・C〜G の `carve-render` の WAV は、直す前の main とバイト単位で同じ。Ogg はデコードした PCM が同じ。曲 B は比べていない。
- UI Playground の 578 枚のスナップショット (英語と日本語) は main とバイト単位で同じ。
- `carve-sync-tests` (Quint のトレース 16 本を含む)、`--check-signal-path`、`--check-note-offs`、`--check-core-export`、`--check-core-playback`、`--check-reinitialise` (26 種、4 種は確かめていない)、`--check-rust-ports` が通る。

### 段階 3 の 13d-2: tracktion を消す (2026-12-13)。M3 の終わり

13d-1 で使われなくなったものを消し、tracktion_engine をビルドから外した。carve-daw はもう tracktion のコードを 1 行も含まない。

- **消したもの**: EditSync と、それが動かしていたもの (ClipSync、InstrumentSync、EffectSync、MixerSync、AutomationSync、EffectChains、PluginBinding)、`EngineSetup.h`、殻 (`KernelPlugin` とその `te::Plugin` 派生、`HostedPlugin`、各 `*Plugin.h` の `te::Plugin` の部分)、`patches/tracktion-*` の 5 本、Playground のフェイク tracktion と `FakeTempoMap.cpp`、`spec/editsync.qnt`。src・tests・CMake・scripts・CI で 約 7,100 行を消し、1,300 行を足した。
- **型の名前だけ残したもの**: `*Plugin.h` は `PluginType<カーネル>` (`xmlTypeName` と、エディターや carve-core が読む静的な道具) になった。プラグインの状態の木のプロパティ名は `plugins/PluginIds.h` (tracktion が保存していた名前のまま。古い曲がそのまま開く)。
- **テンポ**: `sync::TempoSequence` が tracktion の `tempo::Sequence` と同じ計算を同じ順でする (テンポの曲線は階段、後ろにテンポが続くテンポは float を通した値、掛け算は足し算と別の文で)。乱数で作った 3000 曲 × 200 か所で、tracktion とすべての問い合わせがビット単位で一致するのを確かめてから tracktion を外した。
- **JUCE**: tracktion が持っていた JUCE と同じ 8.0.17-security を直接取ってくる (`CARVE_DEPS_DIR` の `juce-<tag>-<hash>`、パッチは `patches/juce-*` の 3 本のまま)。中身は tracktion の中にあったものとファイル単位で同じ。リンクするモジュールも同じ (使っていなかった juce_osc だけ外した)。PCH は `src/JucePch.h`。
- **表示**: About ウィンドウ、Finder の情報、App Store の検査、Web サイトの足から「Powered by Tracktion Engine」とロゴを外した。THIRD_PARTY_NOTICES、NOTICE.md、LICENSING.md から tracktion の節を外した。

**確かめたこと**

- サンプル曲 4 つ、デモ、曲 A・C〜G の `carve-render` の WAV は、直す前の main (885118c) とバイト単位で同じ。Ogg はデコードした PCM が同じ。曲 B は比べていない。`--check-reinitialise` の 182 本の描画と `--audition-presets` の 120 本の WAV も同じ。
- UI Playground の 578 枚のうち 568 枚は main と同じ。違う 10 枚は About (ロゴを外した) と、クリップのパネルの絵 (例に使っていたロゴの PNG を消したのでアイコンに替えた)。
- `carve-tests`、`carve-sync-tests`、`--check-signal-path`、`--check-note-offs`、`--check-core-export`、`--check-core-playback`、`--check-reinitialise`、`--check-rust-ports`、`--check-dry-replay` が通る。`--check-utau-resynthesis` は 14 (前からと同じ)。

### 段階 4 の 14: 内蔵エフェクトの先読みプレビュー (2026-12-13)

Compressor、Limiter、EQ の画面に、聞かなくても効き方が見える絵を出す。

**流れ**

1. **何を描き出すか (Rust、`src/preview.rs`)**: アプリは、いつものとおり carve-core の曲 (JSON) を作り、見たいエフェクトの model id と、重ねるトラックの id を添えて渡す。carve-core はそこから「そのエフェクトに入る音」だけが出る曲を作り直す。
   - トラックのエフェクトなら: そのトラックのエフェクトを、見たいエフェクトの手前で切る。フェーダーは 0 dB、パンは中央、オートメーションと送りとグループは外す。重ねるトラックと、どちらかのサイドチェインが聞くトラックだけを残し、ほかは消す (楽器を作らないので速い)。リターンもマスターのエフェクトも外す。
   - グループのエフェクトなら: そのグループのエフェクトを手前で切り、フェーダーを 0 dB に。グループに入っていないトラックは、重ねるものとサイドチェインの元のほかは消す。ミックスから、重ねるトラックの分を引いたものが入力。
   - マスターのエフェクトなら: マスターのエフェクトを手前で切り、マスターの音量を 0 dB に。ミックスが入力。
   - リターンのエフェクトなら: そのリターンへ送っているトラックを残し、送りはそのリターンへのものだけにし、グループから外す (マスターへ直接出る)。リターンのエフェクトを手前で切り、フェーダーを 0 dB に。ミックスから、残したトラックそれぞれの音 (ステム) を引いたものが、リターンから返ってくる音、つまり入力。
2. **低品質の中身**: アプリは曲を 32 kHz で作る (EQ の絵が 16 kHz まで描ける最低の線)。結果はモノラルにして持つ。描き出すのは曲の全体ではなく、再生位置のまわりだけ (`render_window`、C の口では `carve_preview_run` の from と to)。ダイナミクスは、絵に出す半小節の 3 秒前 (検出器を落ち着かせる 2 秒と、楽器を落ち着かせる 1 秒) から、半小節の 3 秒先まで。EQ は再生位置の 6 秒前から 16 秒先までで、そのうち 4 秒先までを見る。描き出しの頭は、楽器とエフェクトを落ち着かせる助走になる。再生位置が描き出した範囲から外れそうになったら (再生が進んだ、位置を動かした)、その位置のまわりを描き直す。
   - 外部の VST/AU は入れない。外部プラグインのインスタンスは再生が使っている 1 つしかなく (LiveShared)、別のスレッド・別のレートで回すと再生を壊すから。外部の楽器のトラックは無音、外部のエフェクトは素通しになる。
3. **スレッド**: UI のスレッドがするのは、モデルから carve-core の曲 (JSON) を作るところまで (`CorePreview::request`、数 ms)。歌い手の合成を待つこと、楽器を作ること (`carve_preview_new`)、描き出し (`carve_preview_run`)、楽器を捨てること (`carve_preview_free`) は、すべて低い優先度の作業スレッド 1 本 (プレビューすべてで共有) でする。楽器はプレビュー自身のホスト (`CoreHost`) が作る。ホストの表はエンジンごとに `carve_preview_new` へ渡すので (再生・書き出し・解析も、それぞれ自分のホストを持つ)、メッセージスレッドが同時に別の曲を読み込んでも混ざらない。再生に使う楽器には触らない (解析と同じく、自分の楽器を作る)。音のスレッドでは何もしない。
   - UI は描き出しを待たない。画面を閉じたときや、曲が変わって新しい描き出しが要るときは、走っている描き出しに止まれと言って (`cancel`。carve-core がブロックの合間に読む) 手放すだけ。作業スレッドは止まり次第それを捨てる。
   - 歌い手のある曲は、合成が終わるのを作業スレッドで待つ。そのあいだ画面には「歌のノートの合成を待っています...」と出る。
4. **いつ描き直すか**: 曲が変わったら 0.8 秒待ってから、曲の木を比べる鍵を作る。鍵は、曲の木から見ているエフェクト自身のツマミを抜いたものと、重ねるトラックと、レートのハッシュ (`sync::effectPreviewKey`)。前と同じなら描き直さない。見ているエフェクトのツマミを回しても、入力は変わらないので描き直さない。
5. **エフェクトをかける (アプリ)**: 入力に、いまのツマミの値でエフェクトをかけるのはアプリ。carve-core の同じ Rust のエフェクト (`kernels::Ported<K>`) を、プレビュー専用のインスタンスで回す。どの型が何を描くかは、エフェクトの型の表 (`EffectDescriptor::preview`) に書く。ツマミを回すと、この部分だけが回り直すので、絵はすぐに変わる。
   - Compressor と Limiter: 入る音と出る音のレベルの時系列と、ゲインリダクションの時系列。
   - EQ: 入る音のスペクトル、重ねるトラックのスペクトル、出る音のスペクトル (EQ の曲線に重ねる)。
6. **重ねるトラック**: 絵の上のメニューで選ぶ。Compressor にサイドチェインの元があれば、それを最初から重ねる。

**作ったもの** (2026-12-13)

- `carve-core/src/preview.rs` (曲の書き換えと描き出し、Rust のテスト 7 本: 残すトラック、サイドチェインの元、重ねるトラック、マスター、全体の描き出しとの一致)、`src/ffi_preview.rs`。
- `sync::CorePreview` と `sync::effectPreviewKey` (`src/sync/CoreRender.*`)。鍵のテストと、デモ曲での描き出しのテストは `tests/EffectPreviewTests.cpp` (`carve-sync-tests "[preview]"`)。
- `plugins::EffectPreviewer` / `KernelPreviewer<K>` と、レベル・ゲインリダクション・スペクトルの計算 (`src/plugins/EffectPreview.*`)。型の表の `preview` と `makePreviewer` に、Compressor・Limiter・EQ の行を書いた。
- アプリ: `EffectPreviewSource` (描き出しの管理)、`EffectPreviewGraphs` (Compressor と Limiter の絵、EQ の下のスペクトル、重ねるトラックのメニュー)。ミキサーから開いたエフェクトの画面に出る。UI Playground の `Effects/Look-ahead preview` に、作り物の曲で 5 つの状態。
- Compressor のサイドチェインの元を重ねると、絵の中のコンプもそれを聞く。

**残り**

- (2026-12-13 に直した) 描き出しは再生位置のまわりだけにし、楽器を作るのも描き出しも作業スレッドに移し、止められるようにした。歌い手を待つのも作業スレッドで、UI は止まらない。リターンのエフェクトもプレビューする。Bus Compressor の行を足した (画面はいつものパネルの下にプレビュー)。EQ の絵に周波数の目盛りと凡例を足し、Compressor と Limiter の凡例は絵の下の行に移した。
- 「Kick Designer と SF2 はプレビューの中で音程がずれる」と書いていたが、確かめるとずれていなかった。どちらも、再生のレートで作った音を自分のレートに合わせて鳴らしている (Kick Designer は再生速度の比、SF2 はプレビューのレートで自分のシンセを作る)。`carve-sync-tests "[preview]"` に、プレビューと 32 kHz の描き出しで音程 (ゼロ交差の数) が同じことを確かめるテストを置いた。
- 「SF2 の音色をプレビューの描き出しの最中に変えると、プレビューの楽器が再生用のシンセを拾う」と書いていたが、確かめると起きなかった。プレビューのホストは再生用ではない (`pointHostAt (..., playback = false)`) ので、楽器は `makeCorePlugin (..., ownShared = true)` で自分の Shared を持ち、`LiveShared` の再生用の Shared には触らない。フォントは、頼んだときに写した曲から、自分のレートで `setSoundFontSource` が自分の Shared に入れる。再生側の `fillLiveShared` が出す source が届くのは再生の楽器だけ。`carve-sync-tests "[preview]"` に、描き出しの最中に音色とレートを替え続けても、プレビューが替えないときと 1 サンプルも違わないことを確かめるテストを置いた。このテストを含む `carve-sync-tests` 全体を TSan のビルドで回し、レースの報告は 0 件だった (TSan のリンクが通らなかった件は、`scripts/sanitizers/sanitize-env.sh` で直した。docs/DEVELOPMENT.md の「Sanitizer」)。
- Ducker はキックのノートで動くので、プレビューの表には足していない (自分の画面のグラフがある)。Overtop は帯域ごとのゲインで、1 本のゲインリダクションの絵には合わないので足していない。
- (2026-12-14) Compressor、Limiter、Bus Compressor の絵を、キック 1 発のトランジェントが見える幅に縮めた。
  - **見せる範囲**: 再生位置を含む半小節 (`plugins::dynamicsWindowAt`)。テンポと拍子は、その位置の曲のテンポマップと拍子から取る (`EffectPreviewFeed` が `plugins::BeatGrid` を兼ね、`EffectPreviewSource` は `sync::TempoMap` と `Song::toBarsAndBeats` で答える)。半小節の区切りは小節の頭と真ん中。3/4 なら 1.5 拍ずつになる。窓は区切りの 32 分音符ぶん前から始める。小節の頭のキックが左端のすぐ内側に来て、その手前の無音も少し見えるので、立ち上がりが読める。窓どうしは隙間なく並ぶ。
  - **再生中**: 再生位置が窓の中を進む間、窓は動かない (動くのは再生位置の線だけ)。次の窓の始まり (次の区切りの 32 分音符前) に着いたら、半小節ぶん飛ぶ。スクロールしないので、ちらつかない。描き直しは、半小節の先に 1 秒ぶんしか描き出していなくなったら、待たずに始める (曲の編集のあとは、今までどおり 0.8 秒待つ)。
  - **細かさ**: 入る音・出る音・重ねるトラックのピークと、ゲインリダクションを 1 ms ごとに求める (32 kHz で 32 サンプル)。ゲインリダクションはエフェクトがブロックごとに 1 つ出す値なので、絵のためにエフェクトを 1 ms のブロックで回す (`previewDynamics` の step。ブロックの中の最大を出すのは、Compressor、Limiter、Bus Compressor のどれも同じ)。描くときは、1 ピクセルの列ごとに、その中の 1 ms の値の最大を取る。幅 470 ピクセルで、1 ピクセルが 2 ms 前後。アタックが立ち上がりに食い込む形が見える。減らす計算はアプリ (C++) でしていて、Rust の描き出しは前から曲のレートのまま全部のサンプルを返していたので、Rust は変えていない。
  - **目盛り**: 拍の線に「小節.拍」(1 から数える)、16 分音符ごとに薄い線。右下に、16 分音符が何 ms か (`1/16 = 117 ms`、日本語は「16分音符 = 117 ms」)。凡例は今までどおり絵の下。ゲインリダクションの数字は、窓の中の最大。
  - **描き出しの時間** (マスターに Compressor を挿し、プレビューの作業スレッドと同じ `CorePreview::run` を測った。手元の重い曲 2 つ): 22 秒ぶん (前の範囲) が 2.1 秒 / 1.75 秒 / 0.79 秒だったところが、約 6.9 秒ぶんで 0.66 秒 / 0.70 秒 / 0.54 秒。もう 1 曲は 0.29〜0.33 秒が 0.08 秒。絵のためにエフェクトを回すのは、1 ms のブロックにしても 3 秒ぶんで 1〜1.4 ms。
  - UI Playground の `Effects/Look-ahead preview` に「Compressor on the kick, the attack letting the click through」(キックだけを 3 ms のアタックのコンプにかける) を足した。テストは `carve-sync-tests "[preview]"` に、窓の位置 (区切り、飛ぶところ、曲の頭、3/4、テンポ) と、ゲインリダクションのアタックが 1 ms の段で見えること。
- (2026-12-14) EQ の絵に、スペクトラムとスペクトログラムの 2 つの表示を付けた。絵の上の帯の右にある切り替えで選ぶ。
  - **前の問題**: スペクトルは再生位置から 4 秒ぶんの平均で、0.25 秒ずつしか動かなかった。4 秒の平均は 0.25 秒動かしてもほとんど変わらないので、再生中も止まって見えた。
  - **スペクトラム**: 再生位置の前後 0.15 秒 (4096 点の FFT が 3 枚) のスペクトルにした。画面の 1 コマ (1/60 秒) ごとに動かし直すので、再生すると音に合わせて動く。止まっているときは再生位置のスペクトル。描き出した入力から計算するので、聞いて測るアナライザーと違って遅れがない。入る音、出る音、重ねるトラックの 3 本は前と同じ。
  - **スペクトログラム**: 再生位置を含む 1 小節 (テンポと拍子から。小節の頭の 32 分音符前から始める。Compressor の半小節と同じ窓の決め方で、`plugins::beatWindowAt` の分け方を 1 にしたもの)。1 小節にしたのは、キック・スネア・ベースの 1 周期が入り、どの音が EQ の帯域に当たるかが全部見えるからと、パネルの高さ (84 ピクセル) で 2 小節だと 1 拍が 20 ピクセルほどに潰れるから。
    - 向きは、周波数が横 (EQ の曲線と同じ 20 Hz〜20 kHz の対数軸、目盛りは 50 Hz〜10 kHz)、時間が縦 (下ほど後)。EQ の曲線のすぐ下に置くので、動かす取っ手の真下にどの音の筋があるかが読める。再生位置は横線。
    - 入る音 (上) と出る音 (下) を縦に並べた。横に並べると周波数の軸が EQ とそろわない。差 (出る − 入る) は、EQ が線形なので時間によらず EQ の曲線そのものになり、上の曲線と同じことしか言わないので出さない。
    - 128 フレームで 1 小節、各フレームは 4096 サンプル (32 kHz で 128 ms) の Hann 窓。2048 サンプルでは打点は鋭くなるが、55 Hz と 82 Hz のベースの音が 1 つの塊になった。EQ は低域で動かすことが多いので、周波数の細かさを取った。色は背景から紫・赤・橙・淡い黄へ 256 段で、-84〜-12 dB。周波数の 1 列が 1 ビンより狭い低域は、隣の 2 ビンの間を補う (ブロックにならない)。
    - 重ねるトラックは、スペクトログラムには出さない (スペクトラムの表示でだけ)。
  - **ツマミを回したとき**: 描き直すのは、取ってある入力に EQ をかけ直すところと、出る音の FFT だけ。曲は描き出し直さない。手元の Mac で測ると、スペクトラムは入力側 0.15 ms、ツマミを回すたびの EQ とスペクトルが 0.06 ms。スペクトログラムは入力側 1.7 ms、ツマミを回すたび 1.8 ms と、出る音の絵 (504 ピクセル × 128 行) を作るのに約 2.8 ms。FFT と窓の表は、作るほうが高かった (1 回 1 ms 前後) ので、スレッドごとに 1 度だけ作って使い回す。
  - **描き出す範囲**: 前は再生位置の 6 秒前から 16 秒先 (22 秒) だった。いまは、再生位置の前後と 1 小節に EQ の助走 0.5 秒と楽器の助走 1 秒を足し、1 小節の 6 秒先まで (128 BPM で約 10 秒)。
  - **表示の選択はアプリの設定** (`Carve.settings` の `eqPreviewMode`)。曲には入らないので、元に戻すの対象にならず、「*」(未保存) の比べ方にも関わらない。次に開く EQ の画面も同じ表示で開く。スペクトログラムの表示は絵が高くなるので、切り替えるとウィンドウがその分だけ伸び縮みする (`EffectGraph` の高さが変わると、ウィンドウの中身とスタックが追いかける)。
  - UI Playground の `Effects/Look-ahead preview` に「EQ spectrum on the off-beat's louder note」(同じ曲で再生位置だけ違う。スペクトルが変わる) と「EQ spectrogram, a high-pass at 200 Hz on the bass」。テストは `carve-sync-tests "[preview]"` に、1 小節の窓と、スペクトログラムでトーンが正しいビンとフレームに出ること、EQ をかけた後が EQ の曲線の分だけ下がること。
- (2026-12-14) Compressor、Limiter、Bus Compressor の絵に「詳細」の表示を足した (carve-lab の DYNAMICS パネルを持ってきたもの)。3 つは同じ `DynamicsPreviewGraph` を使うので、3 つともに付く。切り替えは EQ と同じく絵の上の帯の右 (Graph / Detail)。選んだ表示はアプリの設定 (`Carve.settings` の `dynamicsPreviewMode`) に残り、曲には入らない。carve-lab はそのまま。
  - **見せるもの**: 上に、エフェクトに入る音 (灰) と出る音 (橙) のレベル。下に、その差 (出る − 入る、dB)、つまりエフェクトがしたこと (メイクアップも含む)。どちらにも、比べる相手の設定で出る音を薄い橙で重ねる。重ねるトラックを選んでいれば、そのレベルも水色の線で出す。
  - **比べる相手**: ツマミを動かす前の設定。0.7 秒より間を空けて動かし始めたら、その直前の設定を相手にする (carve-lab はスライダーのドラッグの始まりで取っていたが、エフェクトの画面のツマミは別の部品なので、値の変わり方で決める)。右下の「Pin」を押すと、いまの設定を相手に固定し、離すまで動かさない。いくつか試して、同じ基準と比べたいとき用。
  - **レベルの計算**: carve-lab は 25 ms ごとに 50 ms の平均パワーだったが、ここではプレビューがすでに持っている 1 ms の段を使う。1 ms のピークは波形でぶれるので、1 ms ごとのパワーを前後 10 ms で平均した値にした。入る音と出る音は同じようにぶれるので、差はなめらかになる。そのために `previewDynamics` が、段ごとのピークに加えてパワーも返す。
  - **ズーム**: ホイール (トラックパッドのピンチも) でマウスの位置を中心に拡大・縮小、ドラッグでスクロール。狭いほうは 20 ms、広いほうは描き出した範囲全部 (楽器と検出器の助走を除いて、再生位置のまわり 4 秒ほど)。ズームやスクロールをすると、その範囲に留まる。ダブルクリックで、再生位置を含む半小節 (グラフと同じ窓) に戻る。1 ピクセルが 1 ms より細かいときは、段の真ん中どうしを線でつなぐ (階段にしない)。
  - **曲は描き出し直さない**: 使うのは、グラフと同じプレビューの描き出し。詳細の表示では、エフェクトを描き出した範囲全部 (約 4 秒) に 1 ms のブロックでかける。手元の Mac で 4 秒ぶん 1.9 ms (Compressor)。比べる相手の分も、相手か描き出しが変わったときだけもう 1 度。
  - UI Playground の `Effects/Look-ahead preview` に「Compressor detail, harder than the pinned settings」と「Compressor detail, zoomed in on a kick」。
- (2026-12-19) 画面での名前を **Foresight** にした。上の「詳細」(2026-12-14) と EQ の「スペクトラム」(2026-12-14) はなくし、1 つのエフェクトに絵は 1 つ。切り替え、`eqPreviewMode` と `dynamicsPreviewMode` の設定、凡例も消した (古い設定が残っていても、読まないだけ)。
  - **バッジ** (`ForesightBadge`): 絵の上の帯の右。この先の音が絵に出ている間は点き、描き出しが終わるまでと、音が入っていないとき (描き出しが無音のときも) は灰色の輪郭だけになる。画面とヘルプの文では「先読み」「look-ahead」と書かない (コンプやリミッターの look-ahead と取り違えるため)。
  - **大きさ**: ウィンドウの幅はつまみの 1.45 倍 (`previewWindowWidth`。480 より狭くはしない)。絵の高さは 250 → 330、EQ は 384 → 500。画面に入らないときは絵が縮み、つまみは縮まない。
  - **EQ の帯**: `EqualiserGraph` がスペクトログラムの上に 4 バンドを縦の帯で重ねる。帯の幅は、そのバンドのゲインが半分の dB になる 2 点 (`eqBandEdges`。Q の定義そのもの)。テストは `tests/EffectWindowLayoutTests.cpp` (幅とカーブが合うこと) と `tests/EqualiserGraphTests.cpp` (ドラッグと Undo)。
  - UI Playground は `Effects/Compressor window`、`Bus Compressor window`、`Limiter window`、`EQ window` (ウィンドウの中身を丸ごと)。

**C の口** (`include/carve_engine.h`): `carve_preview_new (song_json, effect_id, overlay_track_id, host, err)`、`carve_preview_run (from, to, cancel, err)` (曲のサンプルで [from, to)、両方 0 で曲の全体。`cancel` が 0 でなくなったらブロックの合間で止まる)、`carve_preview_signal (which, &data, &length, &rate, &start)` (0 が入力、1 が重ねるトラック。`start` は最初のサンプルが曲のどこか)、`carve_preview_free`。どれも、呼んだスレッドで動く。

### Slate を Rust に移す (2026-12-13)

Carve の減算シンセ Slate (`src/kernels/slate/Slate.cpp`) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/slate.rs`)。アプリは Rust の Slate で鳴らす。Web の playground と、インタラクティブヘルプの記事 (`help/slate/`) でも同じコードが鳴る。

- **移し方**: エフェクトと同じ「移したカーネル」の形にした (`effects::PORTS` の 1 行、アプリ側は `kernels::Ported<Slate>`)。パラメーターの表、プリセット、エディターは C++ の表のまま。違うのは、ノートを受け取ること。
  - `CarveFxBlock` (`include/carve_effects.h`) に、そのブロックの MIDI (`CarveFxMidi`: ブロックの頭からの秒と、先頭の 3 バイト) と `all_notes_off` を足した。Rust 側では `effects::Context::midi` / `all_notes_off`。
  - Rust は、そのバイトを `juce::MidiMessage` の判定 (`isNoteOn`、`isSustainPedalOn` など) と同じ順・同じ条件で読む。
  - `RustPort` は、`PluginInfo::takesMidi` の型だけ、ブロックの MIDI を最初に確保した場所 (1024 個) に写して渡す。音のスレッドで確保しない。
- **ビット単位で同じ**: `carve-render --check-rust-ports` に Slate を足した。楽器にはランダムなノート (同じ鍵の打ち直し、ベロシティ 0 のノートオン、ベンド、サステインペダル、オールノートオフ) を、エフェクトと同じ 3 つのレートで流す。加えて、ファクトリープリセット 12 個を 2 つのレートで鳴らす。3,744,000 サンプルすべて一致。楽器が無音で一致しているだけ、ということがないよう、ピークも表示して確かめる。
  - パンの cos と sin は、C++ のコンパイラが 1 回の sincos にまとめるので、Rust も `libm::sin_cos_f32` を使う。
- **出荷版との音の差**: Slate.cpp も `-ffp-contract=off` でビルドするようになった (移したカーネルと同じ扱い)。前の出荷版 (FMA あり) とは、Slate を使う曲で最大 −101 dBFS の差が出る (サンプル曲 4 つ、デモ、曲 A・C〜F。Slate を使わない曲 G はバイト一致)。耳では聞き分けられない。
- **速さ**: Slate のプリセットを鳴らす `--audition-presets Slate` で、C++ と同じくらい (0.35 秒前後)。
- **エディター**: `Slate::editorLayout` (レイアウトの表) を足し、`SlateEditor` は `LayoutPage` に載せ替えた。前の手組みのパネルと同じ並び。プリセットの帯の「?」から `help/slate/` を開く。UI Playground の `Generators/LayoutPage` に Slate の 2 つの状態。
- **Web**: `generators.json` に Slate の表、プリセット、レイアウトが入る。playground では、パッチをアプリの表の順のパラメーターにして (`patch::port_params`)、同じ Rust のカーネルに MIDI で鳴らす (`Voice::Port`)。

### Electric Bass を Rust に移す (2026-12-13)

録音の分析から音を作り直すエレキベース Electric Bass (`src/plugins/ElectricBassKernel.cpp`、`BassDecoder.cpp`、アンプは `src/kernels/fx/InstrumentFx.cpp` の `BassAmp`) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/electric_bass/`: 本体が `mod.rs`、音を作るのが `decoder.rs`、アンプが `amp.rs`)。アプリは Rust の Electric Bass で鳴らす。Web の playground と、ヘルプの記事 (`help/electric-bass/`) でも同じコードが鳴る。

- **移し方**: Slate と同じ「移したカーネル」(`effects::PORTS` の `carveElectricBass`、アプリ側は `ElectricBassPortKernel` = `kernels::Ported<ElectricBassKernel>`)。分析データ (`assets/instruments/electric-bass.bas`、400KB) は Rust のライブラリに `include_bytes!` で入れ、最初に作るときに 1 度だけ読む。
  - ピアノロールの奏法の印 (ハンマリング、スライド、スライドアウト) は SysEx でノートの横に来る。`CarveFxMidi` を 16 バイトと長さ (`size`) に広げて、SysEx も渡すようにした (`MidiMessage::sysex_data`)。Slate は先頭の 3 バイトだけ読むので変わらない。
  - パラメーターでないスイッチ (Left Hand の奏法、Mono、Fretless、Amp のオン・オフ) は `PortBridge` で `Context::inputs` に渡す。エディターの絵が使う「最後に弾いた音」は `meters` で返す。
  - アンプの 2 倍オーバーサンプリングは、Saturation と同じく `juce::dsp::Oversampling` をやめ、同じ係数 (JUCE の FilterDesign の値をビット列で) のハーフバンドを自前で書いた。
- **ビット単位で同じ**: `--check-rust-ports` に足した。ランダムなノートに加え、奏法の印 (ノートの前後、長さのあるもの・ないもの、古い 5 バイトの形、どのノートにも当たらないもの) とスライドアウトを流し、スイッチもランダムに変える。ファクトリープリセット 8 個も鳴らす。2,976,000 サンプルすべて一致。
  - clang は同じ角度の sin と cos を 1 回の sincos にまとめるので、Rust も `libm::sin_cos_f64` を使う (アタックの EQ とアンプのシェルフ・ピーキング)。
  - ボイスはポインターの代わりに番号で指す。並べ替えは、同じキーの順を保つ `sort_by` (C++ の `std::sort` は 4 個以下なら挿入ソートで、順が保たれる)。
- **出荷版との音の差**: ElectricBassKernel.cpp と BassDecoder.cpp も `-ffp-contract=off` でビルドするようになった。Electric Bass を使うサンプル曲 (Back Room) はバイト一致。ほかのサンプル曲、デモ、曲 A・C〜G (どれも Electric Bass を使わない) もバイト一致。プリセットの試聴 (`--audition-presets "Electric Bass"`) では最大 −136.5 dBFS の差 (アンプを使うプリセット。JUCE の dsp が FMA でコンパイルされていたぶん)。
- **エディター**: アプリの `ElectricBassEditor` は、弦・倍音・音量の変化・左手の動きの 4 つの絵と、アンプの 2 つの絵を、どれも取っ手をドラッグして使う。レイアウトの表では描けないので、そのまま残した。表 (`ElectricBassKernel::editorLayout`、`src/plugins/ElectricBassTables.cpp`) には、同じパネルの並びで、全部のパラメーターをつまみとして載せた。Web はこの表を描き、アプリは表の `helpPage` からプリセットの帯の「?」を出す。UI Playground の `Generators/LayoutPage` に「Electric Bass」。
  - 表に載らないもの: スイッチ (奏法、Mono、Fretless、Amp) はパラメーターでないので、表にもパネルにも出ない。Web では、パッチの同じ名前のプロパティから読み (`patch::port_inputs`)、プリセットとヘルプの記事のボタンで変わる。

### Modelled Piano を Rust に移す (2026-12-13)

物理モデルのピアノ Modelled Piano (`src/plugins/PianoModel.cpp` と `PianoKernel.cpp`) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/piano.rs`)。アプリは Rust の Modelled Piano で鳴らす。Web の playground と、ヘルプの記事 (`help/piano/`) でも同じコードが鳴る。

- **移し方**: Slate、Electric Bass と同じ「移したカーネル」(`effects::PORTS` の `carvePiano`、アプリ側は `PianoPortKernel` = `kernels::Ported<PianoKernel>`)。サンプルも大きな表もないので、Web にもそのまま入る (wasm に足したのはコードだけ)。
  - 鍵盤ごとの分散 (オールパスの段数と係数) は、C++ と同じく最初に 1 度だけ計算し、サンプルレートごとに共有する (`dispersion_table`)。`prepare` の中で、オーディオスレッドの外。
  - エディターが読むもの (鳴っている鍵盤の数、ペダル、押さえている鍵盤) は `meters` で返す。押さえている鍵盤 128 本は、16 ビットずつ 8 つの数にする (float でちょうど表せる)。`PianoKernel::publishMeters` が Shared に書く。
  - ボイスはポインターの代わりに番号で指す。
- **ビット単位で同じ**: `--check-rust-ports` に足した。ランダムなノート、ペダル (CC64)、全部止める合図に加え、ファクトリープリセット 6 個も鳴らす。2,592,000 サンプルとメーターがすべて一致。
  - clang は同じ角度の sin と cos を 1 回の sincos にまとめるので、Rust も `libm::sin_cos_f64` を使う (オールパスとローパスの位相、パン、響板のモードのパン)。`pow (2, x)` と `pow (10, x)` は、clang も rustc も同じく `exp2` と `exp10` に置き換えるので、C++ と同じ書き方にしてある。
- **出荷版との音の差**: PianoModel.cpp と PianoKernel.cpp も `-ffp-contract=off` でビルドするようになった。Modelled Piano を使うのは曲 G だけで、最大 −150.5 dBFS の差。プリセットの試聴 (`--audition-presets Piano`) では最大 −168.6 dBFS。ほかの曲は Modelled Piano を使わない。
- **エディター**: アプリの `PianoEditor` のつまみは、表 (`PianoKernel::editorLayout`) から LayoutPage で作るようにした (Hammer、Strings、Body、Room の 4 つの箱で、前と同じ並び)。ペダルはパラメーターなので、Strings の見出しのスイッチにした。その下の鍵盤 (押さえている鍵盤が光り、クリックで鳴る。上にペダルのボタンと鳴っている数) は表では描けないので、手組みのまま残した。UI Playground の `Generators/LayoutPage` に「Modelled Piano」。

### Modelled Bass を Rust に移す (2026-12-13)

物理モデルのエレキベース Modelled Bass (`src/plugins/BassModel.cpp` と `BassModelKernel.cpp`) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/bass_model.rs`)。アプリは Rust の Modelled Bass で鳴らす。Web の playground と、ヘルプの記事 (`help/bass-model/`) でも同じコードが鳴る。

- **移し方**: Slate、Electric Bass、Modelled Piano と同じ「移したカーネル」(`effects::PORTS` の `carveBassModel`、アプリ側は `BassModelPortKernel` = `kernels::Ported<BassModelKernel>`)。サンプルも大きな表もないので、Web にもそのまま入る。
  - 弦とフレットごとの分散 (オールパスの段数と係数) は、C++ と同じく `prepare` で 1 度だけ合わせる。オーディオスレッドの外。
  - 弦は C++ では持ち主 (Bass) を参照で持つが、Rust では設定と分散の表を引数で渡す。
  - エディターが描くもの (弦ごとの止めているフレット、押さえている音、32 点の形) は `meters` で返す。4 本で 136 個あるので、`kernels::RustPort` のメーターの箱は、`K::numMeters` があればその大きさにした (それまでは 16 で固定)。`BassModelKernel::publishMeters` が Shared に書く。
  - C++ の `prepare` は、パラメーターから設定を作ってから弦を作る。Rust の `prepare` にはパラメーターが来ないので、既定の設定で弦を作り、最初のブロックで設定を渡す。減衰の設計を作り直すだけなので、出る音は同じ (下のビット比較で確かめた)。
- **ビット単位で同じ**: `--check-rust-ports` に足した。ランダムなノート (重ねて押さえたまま弾くハンマリング、スライド)、全部止める合図、ランダムな設定に加え、ファクトリープリセット 12 個も鳴らす。3,744,000 サンプルとメーターがすべて一致。
  - clang が sin と cos を 1 回の sincos にまとめる所 (オールパスとローパスの位相、RBJ のフィルター) は、Rust も `libm::sin_cos_f64` を使う。
- **出荷版との音の差**: BassModel.cpp と BassModelKernel.cpp も `-ffp-contract=off` でビルドするようになった。サンプル曲 4 つとデモ、曲 A〜G (曲 B を除く) のうち、Modelled Bass を使うのは曲 G だけで、最大 −150.5 dBFS の差。ほかはバイト単位で同じ。
- **エディター**: アプリの `BassModelEditor` のつまみは、表 (`BassModelKernel::editorLayout`) から LayoutPage で作るようにした (Right Hand、Fretting Hand、Strings、Pickups、Amp の 5 つの箱で、前と同じ並び)。弾き方と Legato のメニュー、Fretless のスイッチも、パラメーターなので表に載る。その下のネックの絵 (弦の動き、止めているフレット、ピックアップ。クリックで鳴る) は表では描けないので、手組みのまま残した。UI Playground の `Generators/LayoutPage` に「Modelled Bass」。

### Acoustic Drums を Rust に移す (2026-12-13)

録音したドラムキットの分析から叩くたびに音を作り直す Acoustic Drums (`src/plugins/AcousticDrumsKernel.cpp` と、デコーダーの `CtdDecoder.h`) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/acoustic_drums/`: 本体が `mod.rs`、音を作るのが `decoder.rs`)。アプリは Rust の Acoustic Drums で鳴らす。Web の playground と、ヘルプの記事 (`help/acoustic-drums/`) でも同じコードが鳴る。

- **移し方**: Slate、Electric Bass などと同じ「移したカーネル」(`effects::PORTS` の `carveAcousticDrums`、アプリ側は `AcousticDrumsPortKernel` = `kernels::Ported<AcousticDrumsKernel>`)。
  - キットの分析データ (`assets/instruments/acoustic-drums.ctd`、1.7MB) は、Electric Bass と同じく Rust のライブラリに `include_bytes!` で入れ、最初に作るときに 1 度だけ読む。Web で読むいちばん軽い方法がこれで、wasm は 1.7MB 大きくなる (約 5.2MB)。別のファイルにして取りに行くより、手順が増えない。
  - ドラムごとのつまみ 196 個とコンプのスイッチはパラメーターではないので、`AcousticDrumsKernel::PortBridge` が Shared から `Context::inputs` に入れて渡す。
  - エディターが読むもの (パッドごとの叩かれた回数、コンプが動いたか、一番下げた量、入力のピーク) は `meters` で返し、`AcousticDrumsKernel::publishMeters` が Shared に書く (コンプの履歴もここで足す)。
  - 再生中は軽い品質 (Mid)、書き出しでは省かない品質 (Full) で鳴らす。その切り替えに使う `ProcessBlock::rendering` を、Rust にも渡すようにした (`CarveFxBlock::rendering`、`Context::rendering`)。
  - 48kHz 以外のときのリサンプル (JUCE の LagrangeInterpolator) は、`audio_clip.rs` の `Lagrange` に、上書きする `process` を足して使う。
  - 古い曲の Modelled Drums (`drum-model`) が読み込みで Acoustic Drums に変わるのは、型の名前もプロパティも変えていないので、そのまま動く (曲 G で確かめた)。
- **ビット単位で同じ**: `--check-rust-ports` に足した。ランダムなノート、ランダムなつまみ (既定値、いちばん下で切れる値を含む)、コンプのオンとオフ、再生と書き出しの品質をブロックごとに混ぜ、44.1 / 48 / 96 kHz で鳴らす。ファクトリープリセット 7 個も鳴らす。2,784,000 サンプルとメーターがすべて一致。
  - `CtdDecoder.h` はヘッダーの中の inline 関数なので、`-ffp-contract=off` を付けた AcousticDrumsKernel.cpp のほかに、エディターなどにも同じ関数の写しができる。リンカーがどれを残しても同じになるよう、ヘッダーの中で `#pragma clang fp contract (off)` にした。
  - clang が sin と cos を 1 回の sincos にまとめる所 (FFT の表、ノイズの位相) は、Rust も `libm::sin_cos_f64` を使う。
- **出荷版との音の差**: Acoustic Drums を使うのは、サンプル曲の Back Room と曲 G (Modelled Drums からの読み替え) だけ。どちらも main と同じ鳴らし方 (C++ を FMA ありでビルド) の WAV とバイト単位で同じ。
- **エディター**: アプリの `AcousticDrumsEditor` は、選んだパッドの 7 つのつまみ (パラメーターではない) と、コンプのメーターと履歴の絵があるので、手組みのまま残した。表 (`AcousticDrumsKernel::editorLayout`、`src/plugins/AcousticDrumsTables.cpp`) には、28 個のパッドを 6 つの箱 (Kick & Snare、Hi-Hat、Toms、Cymbals、Percussion、Hand Drums) に、コンプの 6 つのつまみを Compressor の箱に載せた。Web はこの表を描き、アプリは表の `helpPage` からプリセットの帯の「?」を出す。UI Playground の `Generators/LayoutPage` に「Acoustic Drums」。

### Sampler を Rust に移す (2026-12-13)

読み込んだ音を鍵盤の高さに合わせて鳴らす Sampler (`src/kernels/sampler/Sampler.cpp`。Drum Kit もこれで鳴る) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/sampler.rs`)。アプリは Rust の Sampler で鳴らす。Web の playground と、ヘルプの記事 (`help/sampler/`) でも同じコードが鳴る。

- **移し方**: ほかと同じ「移したカーネル」(`effects::PORTS` の `carveSampler`、アプリ側は `SamplerPortKernel` = `kernels::Ported<kernels::sampler::Sampler>`)。
  - ファイルを読むのと音声への変換は、これまでどおり C++ がする。Rust には、変換済みの音声を指すポインターだけを渡す。
  - Shared に音の組を publish するとき、音ごとに平たい `SoundView` (左右のチャンネルの先頭、音声の持ち主の目印、レート、長さ、切り出し、ルート、鍵盤の範囲、ゲイン、パン) も作っておく。C の `CarveFxSound` (`carve_effects.h`) と同じ並びで、`SamplerPlugin.cpp` の `static_assert` がオフセットを確かめる。
  - `Sampler::PortBridge` は、組が変わったブロックと、prepare のあとの最初のブロックの前に、その組を `carve_fx_set_sounds` で渡す (`RustPort.h` は、ブリッジに `changedSounds()` があるときだけ呼ぶ)。prepare で新しいカーネルが作られても、前に publish した組を受け取れる。
  - Rust は C++ と同じく、渡された組にない音声を鳴らしている声を、その呼び出しの中で止める。古い組を Shared が手放すのは、そのあとになる。持てる音は 1024 個まで (作るときに場所を取っておき、音のスレッドではメモリを取らない)。それより多い分は無視される。
- **ビット単位で同じ**: `--check-rust-ports` に足した。ランダムな音の組 (モノとステレオ、44.1 kHz 以外のファイル、終わりを越える切り出し、空のもの、重なる鍵盤の範囲、端を越えるゲインとパン) を作り、ノートが鳴っているあいだにも、ときどき新しい組や空の組に替える。ランダムなノートと Level で、44.1 / 48 / 96 kHz で鳴らす。1,440,000 サンプルがすべて一致。わざと Rust の補間を 1 か所変えると DIFFER になることも確かめた。
- **出荷版との音の差**: Sampler.cpp も `-ffp-contract=off` でビルドするようになった。サンプル曲 4 つと曲 A〜G (曲 B を除く) のうち、Sampler (Drum Kit を含む) を使うのは曲 C と曲 D だけ。曲 D はバイト単位で同じ、曲 C は最大 −132.5 dBFS の差 (FMA を許した C++ との差)。
- **エディター**: アプリの Sampler と Drum Kit の画面 (波形、パッド、ファイルの読み込み) は手組みのまま。表 (`Sampler::editorLayout`) は Level のつまみだけで、Web のパネルと「?」に使う。「?」は Sampler と Drum Kit の画面の右上に出す。UI Playground の `Generators/LayoutPage` に「Sampler」。

### SF2 Player を Rust に移す (2026-12-13)

SoundFont (.sf2) を鳴らす SF2 Player (`src/plugins/SoundFontKernel.cpp`。合成は TinySoundFont) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/soundfont/`)。アプリは Rust の SF2 Player で鳴らす。Web の playground と、ヘルプの記事 (`help/soundfont/`) でも同じコードが鳴る。

- **移し方**: ほかと同じ「移したカーネル」(`effects::PORTS` の `carveSoundFont`、アプリ側は `SoundFontPortKernel` = `kernels::Ported<soundfont::SoundFontKernel>`)。パラメーターはない。
  - **ファイルを読むのは、アプリではこれまでどおり C++ (TinySoundFont の `tsf_load`)**。同じファイルを使う Generator どうしで 1 回だけ読んで共有するしくみ (`Font::load`) もそのまま。Rust には、TinySoundFont が読んだプリセットとリージョンの配列、float にしたサンプルを指すポインターだけを渡す (`CarveFxFont`、`carve_fx_set_font`)。Rust の `Region` と `Preset` は TinySoundFont の `tsf_region` (168 バイト) と `tsf_preset` と同じ並びで、`SoundFontKernel.cpp` と Rust のテストの両方が大きさとオフセットを確かめる。TinySoundFont はサンプルの数を持っていないので、`Font::load` が TinySoundFont と同じ歩き方でファイルのチャンクをたどり、最初の `smpl` の大きさから数える。
  - `SoundFontKernel::PortBridge` は、prepare のあとの最初のブロックの前に、そのとき publish されている音源を渡し、そのあとは新しい音源が来るたびに渡す。Rust は C++ と同じく、同じフォント (プリセットの配列が同じ) ならプリセットだけ替え、違うフォントなら声とチャンネルを新しくする。ブリッジが音源を持っているあいだ、フォントは生きている。
  - **Rust にも SF2 の読み込みを書いた** (`font::parse`、`tsf_load` の SF2 部分の移植。SF3 は読まない)。Web にはファイルを読む C++ がないので、ドロップされた .sf2 を読むのに要る。読み込みはアプリでは使わない。TinySoundFont はファイルの表を信じて範囲の外を読むことがあるが、Rust はすべての添え字を確かめる (壊れたファイルを 3000 通り作って読み、鳴らすテストがある)。正しいファイルなら TinySoundFont とビットまで同じものを作ることを、`--check-rust-ports` が確かめる (下)。
  - `carve_fx_process_block` は、パラメーターのない型には `params` が null でもよいことにした (それまでは null で何もせずに返っていた)。
- **ビット単位で同じ**: `--check-rust-ports` に足した。フォントは TinySoundFont の例 (florestan のピアノ) と、テストの中でランダムに作る 6 つ (ループのありなし、鍵盤とベロシティの範囲、エンベロープ、鍵盤で変わる Hold と Decay、フィルター、2 つの LFO、チューニング、パン、排他グループ、プリセットとインストゥルメントのグローバルゾーン)。ランダムなノートに加えて、ピッチベンド、サステイン、CC 7 / 11 / 10 (両方の半分)、RPN とデータ、CC 121、バンクセレクトを送り、鳴っているあいだにプリセットやフォントを替えたり、音源をなくしたりする。44.1 / 48 / 96 kHz で 1,440,000 サンプルがすべて一致 (手元で、回数を 40 倍にしたものと、ブロックごとのノートを大幅に増やしたものも一致)。同じ 7 つのフォントで、Rust の読み込みと TinySoundFont の読み込みが、プリセット、リージョン、サンプルともバイト単位で同じことも確かめる (「SF2 reader」の行)。
- **出荷版との音の差**: SoundFontKernel.cpp (TinySoundFont の実装を含む) も `-ffp-contract=off` でビルドするようになった。サンプル曲 4 つと曲 A〜G (曲 B を除く) のうち SF2 Player を使うのは曲 D だけ (3 つ)。main と同じ鳴らし方 (C++ を FMA ありでビルド) との差は最大 −135.0 dBFS。
- **エディター**: アプリの `SoundFontEditor` (フォントの読み込み、プリセットの一覧と絞り込み) は、つまみの表では書けないので手組みのまま。表 (`SoundFontKernel::editorLayout`) は中身が空で `helpPage` だけを持ち、「?」に使う。「?」は SF2 Player の画面の右上に出す。Web は空の表の上に、フォントとプリセットの一覧を自前で出す。

### Break を Rust に移す (2026-12-13)

ドラムのループを切り分けて鍵盤で鳴らす Break (`src/kernels/breakslicer/BreakSlicer.cpp`) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/break_slicer.rs`)。アプリは Rust の Break で鳴らす。Web の playground と、ヘルプの記事 (`help/break/`) でも同じコードが鳴る。

- **移し方**: ほかと同じ「移したカーネル」(`effects::PORTS` の `carveBreak`、アプリ側は `BreakPortKernel` = `kernels::Ported<kernels::breakslicer::BreakSlicer>`)。パラメーターはない。
  - **ファイルの読み込み、切れ目、テンポ合わせは、これまでどおり C++**。`setBreakSource` が音声 (ファイルごとに共有)、切れ目 (BreakSliceProperties の結果)、再生の速さ (Repitch のときは曲のテンポと小節数から) を `Program` にまとめて Shared に publish する。テンポが変わると、新しい速さの `Program` が来る。カーネルはテンポを読まない。
  - Rust には `Program` を指すポインターだけを渡す (`CarveFxLoop`、`carve_fx_set_loop`)。左右のチャンネルの先頭、音声の持ち主の目印、レート、長さ、切れ目の配列、速さ。C++ の `BreakSlicer::LoopView` は同じ並びで、`BreakPlugin.cpp` と `RustPort.h` の `static_assert` が大きさとオフセットを確かめる。
  - `BreakSlicer::PortBridge` は、prepare のあとの最初のブロックと、新しい `Program` が来たブロックの前に、それを渡す。ブリッジが `Program` を持っているあいだ、音声は生きている。Rust は C++ と同じく、音声が同じ (切れ目か速さだけが変わった) なら鳴っている声をそのまま続け、違う音声か空なら声を止める。
  - 再生モード (Reverse、Tape Stop、Fade In / Out、Buzz、Tune) は、これまでどおりノートの前後に来る SysEx で受け取る。
  - エディターのメーター (鳴っているスライスと位置) は、`carve_fx_meters` から `BreakSlicer::publishMeters` で Shared に戻す。
- **ビット単位で同じ**: `--check-rust-ports` に足した。ランダムなループ (2 チャンネル、いろいろなレート、長さ、重なる切れ目や端の切れ目、切れ目なし、音声なし)、0.125〜8 倍の速さを作る。ノートが鳴っているあいだに、ときどき同じ音声で切れ目や速さだけ替えたもの (テンポの変化)、違う音声、空のものに替える。ノート (スライスの外も、ベロシティ 0 も、オールノートオフも) に加えて、再生モードの SysEx (7 つのモード、長さのありなし、Tune、Buzz の高さと出だしの速さ、大きさの違うもの、ノートの前後、少しずれたもの、ノートのないもの) を送り、44.1 / 48 / 96 kHz で鳴らす。1,440,000 サンプルとメーターがすべて一致。わざと Rust を 6 か所 (Tape Stop の曲線、Buzz、Fade Out、Reverse、Tune、同じ音声の判定) 変えると、どれも DIFFER になることも確かめた。
- **出荷版との音の差**: BreakSlicer.cpp も `-ffp-contract=off` でビルドするようになった。サンプル曲 4 つと曲 A〜G (曲 B を除く) のうち Break を使うのは曲 F だけ。main と同じ鳴らし方 (C++ を FMA ありでビルド) との差は最大 −86.9 dBFS で、ほかの移植より大きい。再生位置をサンプルごとに足していくので、FMA の丸めの違いがたまるため。C++ を FMA なしでビルドしたものとは、バイト単位で同じ。
- **エディター**: アプリの `BreakEditor` (波形と切れ目、等分と Detect、ズーム、Repitch) は、つまみの表では書けないので手組みのまま。表 (`BreakSlicer::editorLayout`) は中身が空で `helpPage` だけを持ち、「?」に使う。「?」は Break の画面の右上 (Repitch の右) に出す。
- **Web**: プレイヤーを作ると、Rust の中で作る 1 小節のブレイクビーツ (BPM 170、16 スライス、`break_slicer::built_in_loop`) が入り、ページの BPM に合わせて速さが変わる。ページにファイルをドロップするか選ぶと、等分の切れ目 (4、8、16、32) と小節数、Repitch のありなしを付けて `cw_set_loop` で渡す。

### Modelled Voice を Rust に移す (2026-12-13)

歌詞を歌う Modelled Voice の声そのもの (`src/voice/VocalModel.cpp` の声帯、44 区間の声道と鼻、乱流) と、カーネルの部屋の響き (8 本の FDN) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/vocal_model/`)。アプリは Rust の声で歌う。Web の playground と、ヘルプの記事 (`help/vocal-model/`) でも同じコードが鳴る。

- **移し方**: ほかの楽器とちがい、カーネルごとではなく、声だけを移した。
  - **歌い方の計算 (歌詞からいつ口をどう動かすか、`VocalScore`) は、これまでどおり C++**。曲のノートは `VocalModelSinger` が前もって計算してトリガーの表に入れ、鍵盤で弾いた音はカーネルが音のスレッドでその場で計算する (`planNote`)。どちらも、できた動き (`vocal::Event`) を声に渡すだけ。
  - カーネルの中に `VocalModelEngine` を置き、声と部屋をそこに閉じこめた。中身は Rust (`carve_vocal.h` の `carve_vocal_*`) か C++ の元のもので、アプリは Rust を使う。C++ の元のものは `--check-rust-ports` が比べるためだけに残す。
  - `vocal::Event` は Rust の `Event` (`#[repr(C)]`、32 バイト) と同じ並びで、`VocalModelEngine.cpp` の `static_assert` がオフセットを確かめる。動きの列はコピーせずにそのまま渡す。
  - sin と cos を同じ角度で呼ぶところは、clang が `sincos` にまとめるので、Rust も `libm::sin_cos_f64` で同じものを呼ぶ。
- **ビット単位で同じ**: `--check-rust-ports` に足した (「carveVocalModel」の行)。ランダムなかなの歌詞 (拗音、促音、長音、ローマ字、空のもの) とランダムな高さ・長さ・強さのフレーズを `planPart` で計算してトリガーで歌わせ、途中から歌うトリガー (シーク)、鍵盤で弾く音、オールノートオフ、つまみの動き、工場出荷時のプリセット 8 つを混ぜて、44.1 / 48 / 96 kHz、モノとステレオで鳴らす。14,256,900 サンプルと、エディターに出す歌っている高さがすべて一致。わざと Rust を 2 か所 (声帯の 1 つの係数、部屋の混ぜ方) 変えると、どちらも DIFFER になることも確かめた。
- **出荷版との音の差**: 部屋の響きを `VocalModelKernel.cpp` から `VocalModelEngine.cpp` に移し、`-ffp-contract=off` でビルドするようになった (声は前から FMA なし)。サンプル曲 4 つと曲 A〜G (曲 B を除く) のうち Modelled Voice を使うのは曲 F と曲 G だけ。main と同じ鳴らし方 (C++ を FMA ありでビルド) との差は、曲 F が最大 −105.8 dBFS、曲 G が最大 −135.0 dBFS。C++ を FMA なしでビルドしたものとは、どちらもバイト単位で同じ。
- **エディター**: つまみを表 (`VocalModelKernel::editorLayout`) から組むようにした。母音の形のメニューは、上の帯から Mouth の箱の見出しに移した。Character のメニュー、鍵盤で歌う歌詞、いま歌っている高さは手組みのまま。「?」は表の `helpPage` から、プリセットの帯に出る。
- **Web**: Web には歌い方の計算がないので、`carve-render --dump-web-generators` がアプリの `planPart` で 4 つのフレーズ (かなの歌詞、自作の節) を計算して `generators.json` の `phrases` に書く。ページのボタンで `cw_sing` を呼ぶと、ノートごとのトリガーの時刻に、その動きを声に渡す (アプリの同期と同じ渡し方)。計算はつまみの最初の値で済ませてあるので、Web で Folds、Expression、Speed を動かしても、声の響きは変わるが、歌い方は作り直されない。鍵盤では歌わない。

### UTAU を Rust に移す (2026-12-13)

ボイスバンクの録音で歌う UTAU の、再生のところ (`src/plugins/UtauKernel.cpp`) を、Rust に 1 行ずつ移した (`carve-core/src/instruments/utau.rs`)。アプリは Rust の UTAU で鳴らす。Web の playground には入れない (ボイスバンクは配れないので、Web 版は作らないと決めた)。ヘルプの記事 (`help/utau/`) は、音を試すパネルなしで書いた。(2026-12-24 に、見る人の手元のボイスバンクを読み込んで歌わせるパネルを足した。[web.md](web.md) の「UTAU のページ」。)

- **移し方**: ほかと同じ「移したカーネル」(`effects::PORTS` の `carveUtau`、アプリ側は `UtauPortKernel` = `kernels::Ported<UtauKernel>`)。パラメーターはない。
  - **ノートの合成 (WORLD で高さと長さを変える) と、ボイスバンクと oto.ini の読み込み、録音の選び方と置き方は、これまでどおり C++** (`UtauSinger`、`voice::renderNote`、`voice::utau::layoutNote`)。合成はノートを置いたときに裏のスレッドで済ませ、結果 (スニペット) を Shared の表に入れる。WORLD (Harvest、CheapTrick、D4C) は外のライブラリーで、音のスレッドでは動かないので移さなかった。
  - Rust に移したのは、音のスレッドで動くところ全部: トリガーの SysEx でスニペットを鳴らす (レートを合わせる線形補間、途中から鳴らすスキップ)、前の音と波の位相をそろえる遅らせ (`alignmentDelay`)、鍵盤で弾いた音に「あ」の録音を高さを変えて鳴らすことと、離したときのフェード、CC 11 の強弱と Gain のなめらかな追従。
  - Rust にはスニペットを指すポインターだけを渡す (`CarveFxSnippet`、`carve_fx_set_snippets`)。`UtauKernel::PortBridge` が、ブロックの前に、そのブロックのトリガーが指すスニペットのうち合成の済んだものと、ノートオンがあれば「あ」の録音を渡す。C++ の `UtauKernel::SnippetView` は同じ並びで、`UtauKernel.cpp` と `RustPort.h` の `static_assert` が大きさとオフセットを確かめる。Gain は入力 (`inputs[0]`) で渡す。
  - スニペットを放してよいかは、C++ では声が `playing` を数えて決めていた。Rust では、ブロックのあとに、声がまだ読んでいるものの目印を `carve_fx_held` で返し、ブリッジが `playing` を数え、「あ」の録音を持つ。表を引くのはトリガーの時刻ではなくブロックの頭になるが、`UtauSinger` が放すまで 5 秒待つので、C++ のときと同じく問題ない。
- **ビット単位で同じ**: `--check-rust-ports` に足した (「carveUtau」の行)。スニペットは、作った声らしい音 (フレーズの高さのまわりの倍音、いろいろなレートと長さ、1 サンプルのもの、無音のもの) と、手元にボイスバンクがあれば (`CARVE_UTAU_BANK`、なければ `~/utau` から「か」を歌えるもの) 本物の合成 16 音 (歌詞、高さ、前の高さからのすべり、手描きの高さ、Voice と Expression のつまみをすべてランダムに)。重なるように並べたトリガー、同時に 2 つ、あとから途中から鳴らすもの、表にない id、表の外の id、途中で合成が済むもの、鍵盤 (ベロシティ 0、押していない鍵盤の離し)、途中で替わる「あ」の録音 (高さが分からないものと、ないものも)、CC 11、Gain の変化、オールノートオフとオールサウンドオフを混ぜて、44.1 / 48 / 96 / 22.05 kHz、モノ・ステレオ・3 チャンネルで鳴らす。9,199,800 サンプルがすべて一致し、ブロックごとのスニペットの `playing` の数も、カーネルを消したあと 0 に戻ることも一致。わざと Rust を 2 か所 (位相をそろえる遅らせの選び方、離したときのフェード) 変えると、どちらも DIFFER になることも確かめた。
- **出荷版との音の差**: UtauKernel.cpp も `-ffp-contract=off` でビルドするようになった。手元の曲 (曲 A〜H) のうち UTAU を使う 5 曲で、main と同じ鳴らし方 (C++ を FMA ありでビルド) との差は最大 −138.5 dBFS (1 曲は差なし)。C++ を FMA なしでビルドしたものとは、鳴る 4 曲ともバイト単位で同じ。
- **エディター**: アプリの `UtauEditor` (歌い手の選択、つまみ、高さの動きの絵) は手組みのまま。表 (`UtauKernel::editorLayout`) は中身が空で `helpPage` だけを持ち、「?」に使う。「?」は歌い手の名前の右 (画面の右上) に出す。`--dump-web-generators` は、表を持つ楽器を Effect として書き出さないようにした (UTAU が `generators.json` に入らないように)。

### Pitch Shifter を Rust に移す (2026-12-13)

最後まで C++ だったエフェクト、Pitch Shifter (`carvePitchShifter`) を Rust に移した (`carve-core/src/effects/pitch_shifter/`)。これで自前のエフェクトはすべて Rust で鳴る。Web の playground と、ヘルプの記事 (`help/pitch-shifter/`) でも同じコードが鳴る。

- **移し方**: 中身は外のライブラリー Signalsmith Stretch 1.4.0 と、その FFT の Signalsmith Linear 0.6.4 (どちらも MIT)。はじめは「FFT ごと写すことになる」ので移さないつもりだった (web.md) が、Pitch Shifter が通る道だけを 1 行ずつ写した。
  - `stretch.rs`: `SignalsmithStretch<float>` の `presetDefault`、`reset`、`setTransposeSemitones`、`process`、`processSpectrum` (ピーク探し、高さの写像、位相の予測)。フォルマントや時間の伸び縮みなど、Pitch Shifter が使わない機能は写していない。
  - `stft.rs`: `DynamicSTFT` (Kaiser 窓、完全再構成の補正、解析と合成)。`fft.rs`: `RealFFT` (半ビンずらし) → `SplitFFT` (外側 1・3・5) → `SimpleFFT` (基数 4)。Mac では Accelerate を使わない道なので、そのまま写せる。
  - libc++ の中身に合わせたところ: 乱数 (`default_random_engine` は minstd_rand、`uniform_real_distribution<float>` は 1 回引くだけ)、`std::polar` は clang が `sincos` にまとめるので `libm::sin_cos_f32`、`std::pow (2, float)` は double で計算する。
  - アプリ側は `PitchShifterKernel` = `kernels::Ported<kernels::pitchshifter::PitchShifter>`。MIDI を移調する量 (`midiTranspose`) は C++ の表から読む (`RustPort` に足した)。
- **ビット単位で同じ**: `--check-rust-ports` に足した (「carvePitchShifter」の行)。44.1 / 48 / 96 / 22.05 / 32 / 40 kHz (FFT の外側の大きさが 1・3・5 のすべて)、モノ・ステレオ・3 チャンネル、つまみの動き 5 通り (動かさない、途中で 1 回、毎ブロック、ゆっくり、段々)、無音と無音に近い区間、ブロックの大きさを変えた準備し直しを混ぜた 90 本、21,161,250 サンプルと遅延がすべて一致。わざと Rust を 2 か所 (FFT の 3 の段の足し算の順、エネルギーをならす係数) 変えると、どちらも DIFFER になることも確かめた。
  - 乱数を使うところ (`timeFactor` が大きいとき) は、リセットのあとと無音のあとの最初のブロックでしか通らず、そのときは過去の入力が無音なので、音には出ない。そのため `--check-rust-ports` では見えない。代わりに Rust のテスト (`uniform_matches_libcxx`) が、libc++ でビルドしたプログラムの出した値と比べる。
- **出荷版との音の差**: PitchShifter.cpp も `-ffp-contract=off` でビルドするようになった。手元の曲には Pitch Shifter を使うものがないので、手元の曲 8 つの全部の楽器とマスターに Pitch Shifter (−24〜+24 半音のいろいろな値) を差したものを作って比べた。C++ を FMA なしでビルドしたものとは 8 曲ともバイト単位で同じ。main と同じ鳴らし方 (C++ を FMA ありでビルド) とは、サンプルの差が最大 +0.8 dBFS (1 曲は差なし) と大きいが、100 ms ごとの音量の差は最大 0.93 dB。フェーズボコーダーは、1 ulp の違いでピークの選び方が変わり、位相がずれていくため。聞こえ方 (音量と音色) はほぼ同じで、波形がそろわない。
- **速さ**: Rust の FFT は C++ より少し遅い。Pitch Shifter を 9 つ差した曲の書き出しで、main より約 10% 長くかかった (FFT の内側のループを、境界の確かめが減るように書き直したあと)。
- **エディター**: これまでの横長のスライダー 1 本から、表 (`PitchShifter::editorLayout`) で組む大きなつまみ 1 つにした。「?」は表の `helpPage` から、プリセットの帯に出る。UI Playground の `LayoutEffects` に「Pitch Shifter」と「Pitch Shifter, up a fifth」。
- **Web**: `generators.json` の `effects` に入った。値の表示は、0 のとき「Original pitch」、それ以外は小数 2 桁の半音 (`values.js` の `shift`)。Web には遅延補償がないので、Bypass を切り替えると音が約 0.12 秒前後する。

### Drum Synth と Kick Designer を Rust に移す (2026-12-13)

Rust 版はいちばん初めに書いてあり (Web の playground でも鳴っていた) が、アプリは C++ のカーネルのまま鳴らしていた。これを、ほかの移植と同じ「移したカーネル」にした。アプリは Rust の Drum Synth と Kick Designer で鳴らす。ヘルプの記事 (`help/drum-synth/`、`help/kick-designer/`) と Web の playground は、これまでどおり同じ Rust のコードで鳴る。

- **Drum Synth**: `effects::PORTS` の `carveDrumSynth`、アプリ側は `DrumSynthPortKernel` = `kernels::Ported<DrumSynthKernel>`。`drum_synth.rs` の `DrumSynth` に `KernelEffect` を足した。声とノイズの順は `Instrument` (carve-core の曲の書き出しと Web) と共通で、ブロックの頭でつまみを読み、ノートオンごとに区切って鳴らすところだけが `DrumSynthKernel::process` の写し。準備し直しても鳴っている音は止めない (C++ と同じ)。パッドを光らせるもの (ブロックの中で叩かれた回数と、鳴っているか) は `meters` の 20 個で返し、`DrumSynthKernel::publishMeters` が Shared に書く。
- **Kick Designer**: 2 つに分けて移した。
  - **キックを作る (オフライン)**: `GabberKickPlugin::renderKick` は、パッチを `carve_gabber.h` の平らな形 (段と曲線の点はそのまま) にして、Rust の `gabber_kick::dsp::render` で作る。これまでどおりメッセージスレッドで、パッチかレートが変わったとき。
  - **鳴らす**: `GabberKickPortKernel` = `kernels::Ported<GabberKickKernel>` (`gabber_kick::GabberKickPort`)。できたキックは `carve_fx_set_kick` (`CarveFxKick`、C++ は `GabberKickKernel::KickView`) で渡す。C++ では、叩いている音は新しいキックが来ても前のキックを最後まで鳴らす (声が shared_ptr を持つ)。Rust では声が読んでいるキックの目印を `carve_fx_held` で返し、`GabberKickKernel::PortBridge` がそのキックを持っておく (UTAU のスニペットと同じしくみ。`RustPort.h` は `handsKick` の型でも `heldAfter` を呼ぶ)。
  - C++ の `gabber::render` と `GabberKickKernel` は、`--check-rust-ports` が比べる元として残す。エディターは曲線の絵に `GabberKickDsp.h` の関数をこれまでどおり使う。
- **Rust が C++ からずれていたところ** (Rust の方を直した): どれもステージの JSON の読み方で、アプリの再生には関係しない (アプリは C++ が読んだパッチをそのまま渡す)。Web と carve-core の曲の書き出しで効く。
  - 作ったばかりのジェネレーター (ツリーにステージがない) は、C++ では工場出荷のプリセット 0 の段をそのまま使う。Rust はそれも JSON を通したものとして丸めていた。前の比較で 85 件中 1 件だけ合わなかったのはこれ。いまは、JSON から来た数とメニューで選んだプリセット (アプリが JSON に書いて読み直す) だけを丸める。JSON に点がない段の形の点も丸めない。
  - serde_json は、17 桁以上の数を 1 ステップずれて読むことがある (float_roundtrip を付けないとき)。ステージの JSON は 1000 Hz 以上で 19 桁になる。ステージの文字列は `gabber_kick::dsp::juce_json_parse` (serde_json の raw_value で数の文字列を受け取り、正しく丸めて読む) で読むようにした (Web の `core_spec` も)。float_roundtrip はアプリが carve-core に渡す曲全部の読み方を変えるので使わない。juce::JSON は 18 桁までしか読まないが、15 桁の小数で書いたものなら、捨てた桁が読みを変えることはない (1000〜20000 の数を 200 万通り試して 0)。
- **ビット単位で同じ**: `--check-rust-ports` に 3 行足した。
  - 「carveDrumSynth」: ランダムなノート (ほとんどはドラムのある鍵盤、ベロシティもランダム)、つまみの動き (止めたまま、毎ブロック)、オールノートオフ、途中から鳴らす (準備し直し、全部止めてから先頭のサンプルで叩く)、44.1 / 48 / 96 kHz、ファクトリープリセット 8 個。2,976,000 サンプルとパッドのメーターがすべて一致。
  - 「carveGabberKick」: ランダムなパッチ (プリセットも) から作ったキック (鳴らすのと違うレートのものも、まだないものも) を渡し、ランダムなノート (半分はルートの 36、ほかは音程を変えて)、鳴っている途中の新しいキック、オールノートオフ、途中から鳴らすことを混ぜる。1,440,000 サンプルがすべて一致。
  - 「carveGabberKick's render」: オフラインのキック作り。ファクトリープリセット 8 個とランダムなパッチ 12 個 (すべての形の段、オフの段、ずらした曲線、点が少ないもの、範囲の外の値) を 22.05 / 32 / 44.1 / 48 / 96 kHz で、`gabber::render` と Rust (アプリと同じ渡し方) で作り、3,176,157 サンプルとピーク、制限したかがすべて一致。ステージの JSON を通したもの (C++ は `stagesToJson` → `stagesFromJson`、Rust は同じ文字列と、丸める前の数の両方)、プリセットを選んだツリー、作ったばかりのツリーも、6,640,180 サンプルすべて一致。数そのものも 20 万個、juce::JSON を通した値と Rust の丸めが一致。
  - わざと Rust を変えると DIFFER になることも確かめた: Drum Synth はスネアの胴の係数 (音が違う) とクラップの叩いた回数 (メーターだけ違う)、Kick Designer の再生はカットのフェードの長さと音程を変えたときの補間、キック作りは間引きフィルターの窓の係数、JSON は小数 14 桁で書くこととメニューのプリセットを丸めないこと。
- **出荷版との音の差**: DrumSynthKernel.cpp、GabberKickKernel.cpp、GabberKickDsp.cpp も `-ffp-contract=off` でビルドするようになった。手元の曲のうち、この 2 つを使う 13 曲を書き出して main と比べた。Drum Synth を使う 10 曲は main とバイト単位で同じ。Kick Designer を使う 3 曲は、最大 −110.5 / −130.5 / −135.0 dBFS の差 (main は C++ を FMA ありでビルドしていた)。プリセットの試聴では、Drum Synth の 8 個はバイト単位で同じ、Kick Designer は 8 個中 3 個がバイト単位で同じで、残りは最大 −156.5 dBFS。
- **`reference/drums` は消した**: tracktion の `te::Plugin` と、もうない `src/plugins/DrumSynthPlugin.cpp` を前提にビルドする仕組みで、動かなくなっていた。`--check-rust-ports` がアプリのビルドの中で本物の C++ のカーネルと比べるので、要らない。比べるケースも、そちらの方が多い (Rust の `Instrument` 版の決まった曲での回帰は `tests/drums.rs` に残る)。`examples/drums_reference.rs` も一緒に消した。
- **エディター**: そのまま。Drum Synth は表 (`DrumSynthKernel::editorLayout`) から組むパネルで、パッドは Shared の叩いた回数で光る。Kick Designer は手組みの画面 (つまみ、歪みの段、波形) で、波形は Shared に出したキックを描く。「?」はどちらも表の `helpPage` (`drum-synth`、`kick-designer`) から出る。

### 書き出しの頭の前置きをやめた (2026-12-14)

- 書き出しは、曲の頭からそのまま始める。前は tracktion のときとバイト単位で同じ書き出しにするため、頭の前に二つの前置きを残していた。
  - 範囲を 0.5 秒以上 (ブロック単位) 手前から一時ファイルに書き、その分を捨てる (`RenderPreroll`)。tracktion のレンダラが、遅延のあるグラフで最初のブロックだけ音をずらす癖を避けるためのものだった。
  - tracktion の「前置きのブロック」のまね。範囲の手前、半分は止めたまま、半分は曲を鳴らす。止めている間は、楽器に無音を流していた (`Host::preroll` と `prime`)。合わせて、楽器は曲の頭までに 1 秒ほど無音を聞いていた。`renderWithCore`、Mix Check の解析、先読みプレビューも、書き出しと同じ音にするため同じ無音を流していた。
- 二つとも消した。楽器は曲の最初のサンプルから鳴らし始める。曲の頭からの書き出しは、`renderWithCore` とサンプル単位で同じになる (`--check-core-export` に足した)。
  - `RenderPreroll` は `RenderFile` (`startRenderFile`、`finishRenderFile`、`discardRenderFile`) になった。一時ファイルに書いてから書き出し先を作るのは残した。正規化には全体の計測が要り、形式の変換もそこでするため。
  - 外部プラグインを最初のブロックでリセットし、無音を流して静かになるまで待つ処理 (`HostedInstance::startOver`) は残した。再生と同じインスタンスなので、再生で残ったリバーブの尾や声を書き出しに入れないためのもので、バイトを合わせるためのものではない。
  - 曲の途中から始まる範囲 (ループ範囲の書き出し、`--check-core-export` の「真ん中から」) は、直前の 1 秒 (`CoreExport::leadInSeconds`) を先に鳴らして捨てる。前は合わせて約 0.75 秒だった。carve-core の位置合わせは鳴っている音を拾い直さないので、これがないと範囲に入り込む短い音やエコーが消える。
- 書き出しの変わり方 (ユーザーの曲 17 曲、曲の頭からの WAV、新旧の比較):
  - 7 曲は 1 サンプルも変わらない。
  - 4 曲は頭の 0.02〜0.22 秒だけ変わる (差の最大 -22〜-30 dBFS)。0.5 秒より後は同じ。
  - 6 曲は 0.5 秒より後も違う (3 秒ほどで同じに戻るものから、曲の終わりまで続くものまで)。Slate の LFO、Vital (外部)、UTAU と Modelled Voice、Drum Kit のように自分で時を刻む状態が、前は無音の間に進んでいたため。サンプルの差は大きいところで 0 dBFS を超える (位相がずれた波どうし) が、0.1 秒ごとの音量の差は中央値で 0.25 dB 未満、最大 2.7 dB。
  - 頭にクリックは出ない。最初の 5 ms の大きさと高い成分は前と 2 dB 以内で、頭に音がある曲は前も頭から鳴っていた。
- そのため、再生と書き出しも合うようになった。Slate を使う曲は、前は再生と書き出しが -13 dBFS ずれていたが、サンプル単位で同じになった。`--check-core-playback` で落ちていたユーザーの曲が 1 つ通るようになった。
- `tests/references/core-references.json` の「真ん中から」の 5 つは、carve-core の音から書き直した (前置きの長さが変わったため)。


- **tracktion の組み込み 8 種の扱い** → 書き直す (2026-12-12 に決めた)。M3 の目的はエンジンを自分の手で持つことで、tracktion のコードを持ってきても、そこは自分のものにならない (いまの tracktion_engine は商用ライセンスの無料枠で使っていて、持ってきたコードはその条件に縛られたまま残る)。書き直すと音が変わるが、それは受け入れる。4OSC (Slate) は書き直す予定だったので、それに合わせる。
- **楽器を Rust に移すかどうか**: 再生を速くするための作業で、M3 には要らない。M3 のあとに、重い楽器から順にやる。

### 内蔵エフェクトを carve-core が自分で鳴らす (2026-12-14)

エンジンの固め直しの 2 段目。Carve の内蔵エフェクト (`carve-core/src/effects`、Ducker を含む 16 種) は、これまで曲の中では `hosted` として渡し、ブロックごとに Rust → C++ (CoreRender の `process`、`processCore`、`KernelCorePlugin`、`RustPort`) → Rust (`carve_fx_process_block`) と往復していた。DSP は Rust なのに、つまみの値、オートメーション、時刻とテンポ、サイドチェインの並べ方、メーターを C++ が受け持っていたため。これを Rust だけで回すようにした。

- **曲での書き方**: `{ "type": "native", "plugin": "carveEq", "effect": id, "generator" | "bus": 持ち主, "sidechain"?, "wires"?, "inputs"?, "settings"? }`。`sync/CoreSong.cpp` の `effectsOf` が、`plugins::nativeEffect (型)` が返す型 (Rust に移したエフェクト) をこう書く。外部プラグインと、まだ移していないもの (楽器) は `hosted` のまま。
  - `"settings"`: generator のエフェクトのオートメーション (パラメーターの番号、範囲、点の秒・値・曲がり) と、テンポを読む型 (Delay) にはテンポの段、Ducker にはキックのノートの頭 (`"events"`: 秒と、そこでの 1 拍の秒を交互に。下の「Ducker」)。秒とテンポは `"%.17g"` の文字列で渡す (juce::JSON は小数 15 桁までしか書かないので、8 未満の double は桁が落ちる)。
  - `"wires"`: サイドチェインの配線。ツリーの `SIDECHAINCONNECTIONS`、なければ tracktion が推した配線 (`guessSidechainWires`)。`"inputs"`: Compressor のトリガーのスイッチ (`CoreTraits::nativeInputs`)。
  - つまみの値は書かない。書くと、つまみを回すたびにチェーンが別物になり、作り直しでリバーブの尾が切れる。
- **つまみ (生きた値)**: 作るときに一度だけ `CarveInstrumentHost::bind` を呼ぶ。C++ (`CoreRender.cpp` の `bind`) は、エフェクトのツリーを聞く `plugins::LiveParameters` (パラメーターごとの `std::atomic<float>`。読み方は `KernelCorePlugin` と同じで、プロパティか既定値、範囲で切らない) と、再生なら transport の旗とメーターの輪 (`CarveMeterRing`) を渡す。Rust はブロックごとに atomic を読むだけで、C++ は呼ばない。エフェクトが消えるとき (アレンジメントを捨てるスレッド) に `unbind`。
- **オートメーション** (`native.rs`): tracktion と同じく、曲線があるときは 128 サンプル (×rate/44100) ごとの頭で読み、範囲で切る。点が 1 つしか残らないレーンは値で止める。補間は `automation.rs` の `Rounding::Fused`: アプリの `AutomationStream` は clang が arm64 で積和を 1 回の丸め (fmadd) にしていたので、同じ所を `mul_add` にした (逆アセンブルで 13 か所を照らし合わせた)。音量とパンは今までどおり `Separate`。
- **時刻のずれと遅延** (段取りの (c) も一緒にした): エフェクトに渡す時刻 (オートメーションとテンポを読む位置) は、その前の遅延と自分の遅延の分だけ前にずらす。これを C++ の `Latencies` (曲のツリーと生きているインスタンスの表から求めていた) から、carve-core の `player.rs` に移した。楽器の遅延 (`Instrument::latency`、Carve の楽器は 0) + チェーンのそこまで、バスは入ってくるものの最も遅いもの + バスのチェーン、マスターは全部の最も遅いもの + マスターのチェーン。`Effect::set_shift` で渡し、hosted のエフェクト (外部プラグイン。`CARVE_HOSTED_EFFECTS=1` のときは内蔵エフェクトも) には新しい `set_delay` で C++ に伝える。`LiveInstances`、`Latencies`、`shiftOf` は消した。楽器のずれは自分の遅延 (C++ で求める)。ミックスの位置合わせは前から Rust だけで、変えていない。
  - 前の C++ は、作ったインスタンスだけを数えていた (作られないミュートの楽器、外したトラック、トラックのないグループは 0)。Rust も作ったものだけを数えるので、同じ量になる。
  - 再生で曲を読み直して引き継いだチェーンは、前はずれを準備のときのまま持っていた。いまは引き継ぐたびに (`take_over`) 新しい値になる。
- **引き継ぎ**: チェーンを引き継ぐかは、`"settings"` を除いた spec で比べる (`native::identity`)。設定だけ違えば、エフェクトを作り直さず、新しい `Settings` を作っておいて引き継ぐときに渡す (`Effect::adopt`、オーディオスレッドでは入れ替えるだけ)。オートメーションの点を動かしても尾が切れない。前は、hosted のチェーンを引き継ぐと新しいオートメーションが届かなかった。
- **メーター**: Rust はブロック (オートメーションの区切りごと) のあとのメーターを輪に書く。`CorePlayback` が 1 秒に 30 回それを読み、型の表の `publish` (`K::publishMeters`) で窓の Shared (`LiveShared`) に順に入れる。BusCompressor の履歴も 1 ブロックずつ入る。
- **Ducker** (2026-12-14 に native にした): 前は、キックのノートの頭を `LiveSync::syncDuckerTriggers` が Ducker の Shared (`LiveShared`) に入れ、hosted の Ducker がそれを読んでいた。いまは `CoreSong.cpp` が同じ関数 (`sync::duckerTriggersOf`、LiveSync.cpp。キックのクリップを再生と同じく組み立てる。Pattern mode では `Listening::audition` の繰り返し) で求め、`"settings"` の `"events"` に書く。設定なので、再生中にキックのノートを足したり動かしたりしても、Ducker は作り直されず (尾もなめらかさも切れない)、次の曲の読み直しで新しいノートを `adopt` で受け取る。トリガーのない Ducker は `"events"` を書かず、音を素通しする (hosted で Shared が空のときと同じ)。
  - 窓が見るもの (いまのゲインの点と、カーブの上の「最後のキックからの秒」) は、Rust の Ducker がメーターの 1 つ目と 2 つ目に書き (`effects/ducker.rs` の `METER_SINCE_TRIGGER`)、`Ducker::publishMeters` が Shared の `currentGain` と `sinceTrigger` に入れる。hosted の通り道 (`RustPort`) では、そのあとで `PortBridge::after` が前と同じ double の値を入れ直すので、`--check-rust-ports` は変わらない。
  - `syncDuckerTriggers` は残した: `CARVE_HOSTED_EFFECTS=1` で hosted に戻したときに使い、Shared (窓のメーターの行き先) もそこで作る。
  - これで、上の「Mix Check の `fillLiveShared` は audition なしで Ducker のトリガーを書く」問題は再生では起きなくなった。再生のトリガーは再生の曲 (その audition) から作るので、Shared に誰が何を書いても音は変わらない。
- **型ごとの違い**: `CorePlugin.cpp` の型の表 (`CoreType::native`、`NativeEffect`: 入力の数、テンポを読むか、メーターがあるか、`inputs`、`publish`) に持つ。型の名前で分ける所は増やしていない。
- **切り替え**: `plugins::setNativeEffects (false)` か `CARVE_HOSTED_EFFECTS=1` で、前の通り道 (hosted) に戻る。C++ の参照カーネルと `--check-rust-ports` は残した。

#### 確かめたこと

- `carve-render --check-native-effects` (新しい): デモ、サンプルの 4 曲、内蔵エフェクト 16 種を全部入れた曲 (トラック、グループ、リターン、マスター。各トラックのエフェクトの 2〜3 個のパラメーターに、直線とゆるい・きついカーブ、範囲の外の値、同じ拍の 2 点、1 点だけのレーン。別のトラックで鍵をかける Compressor。遅延のあるエフェクトのあとにオートメーションのあるもの。Kick Designer に従う Ducker をトラック (遅延のあるエフェクトのあと、release・sync・curve にオートメーション)、グループ (sync あり)、リターンに。キックは 3 拍のパターンを長いクリップで繰り返し、ノートが繰り返しの継ぎ目とその少し前、テンポの変化の拍とその少し前に来る。和音 1 つ。テンポの変化 2 回) を 44.1 と 96 kHz で、native と hosted で書き出し、サンプル単位で全部同じ。キックを外した同じ曲とは音が違う (Ducker が本当に効いている) ことも確かめる。わざと `Rounding::Separate` にすると、その曲だけ 99.9% のサンプルが違う (最大 −22 dBFS) ので、確かめになっている。
- main (6613b53) のビルドと `cmp`: デモ、サンプル 4 曲、上の曲 (`.carve` にして古い carve-render で書き出し)、`--audition-presets` の 120 個、すべてバイト単位で同じ。
- carve-core の単体テスト (`native.rs`): 再生中につまみを回すと次のブロックから効く、オートメーションをずらした時刻で区切りごとに読んで範囲で切る、設定の引き継ぎ、メーターの輪、Ducker が設定のノートに従い、新しいノートを作り直さずに受け取る。
- Ducker: `carve-sync-tests "[ducker]"` (キックのノートを動かすと、ducker の spec は `"settings"` の `"events"` だけが変わる)。`--check-core-playback` の最後 (再生中に窓の Shared にゲインと「最後のキックからの秒」が届き、その秒が再生位置と合う。再生中にキックのノートを足すと、読み直しから先だけ音が下がる)。main (4c11a60、Ducker は hosted) のビルドと `cmp`: デモ、サンプル 4 曲、上の曲、`--audition-presets` の 120 個、すべてバイト単位で同じ。
- `--check-signal-path`、`--check-note-offs`、`--check-rust-ports`、`--check-core-export`、`--check-reinitialise`、`--check-dry-replay` (上の曲)、`carve-sync-tests`、`cargo test`、`./run.sh --check`。`CARVE_RUST_PROFILE=dev` のビルドで、デモ、サンプル、上の曲を書き出して、オーディオスレッドで Rust が確保しないこと。

#### 残り

- 外部プラグインの遅延: 止めた (enabled でない) 外部プラグインは、前の C++ はずれに数えず、Rust はミックスの位置合わせと同じく数える。止めた外部プラグインのあとにオートメーションのあるエフェクトがあるときだけ違う。
- 楽器 (generator) の native 化は、次の節から始めた。

### 内蔵楽器を carve-core が自分で鳴らす: その 1 (2026-12-14)

上の節の続き。楽器も、パラメーターとツリーの値だけで鳴るものから native にした。Slate、Drum Synth、Modelled Bass (BassModel)、Piano、Electric Bass、Acoustic Drums の 6 種。これらは曲の中で、Rust のプレイヤー → C++ の CoreRender (`render`、`processCore`、`KernelCorePlugin`、`RustPort`) → Rust (`carve_fx_process_block`) と往復していた。DSP は前から Rust (`src/instruments`、`KernelEffect` として作ってある) なので、往復をやめて `native.rs` がエフェクトと同じ仕組みで直接呼ぶ。

- **曲での書き方**: `{ "type": "native", "plugin": "carveSlate", "generator": id, "settings"? }`。`"effect"` がないのが楽器。`CoreSong.cpp` の `instrumentOf` が、`plugins::nativeInstrument (型)` が返す型をこう書き、ほかは今までどおり `hosted`。`"settings"` はエフェクトと同じ (楽器のオートメーションは `AutomationLane::instrumentTarget` のレーン、Slate はテンポを読むので `"tempo"`)。carve-core では楽器の型の表 (`instruments::TYPES`) に `"native"` を足した (`native::create_instrument`)。
- **ノート**: carve-core がブロックのイベントを、hosted のときに C++ へ渡していたのと同じ MIDI のバイトにする (`hosted::midi`、生の MIDI はそのまま、1 ブロック 512 個まで)。タイムスタンプは C++ と同じくブロックの頭からの秒 (オフセット ÷ レート)。オートメーションで 128 サンプルずつ区切るときは、C++ (`process`) と同じく、区切りの終わりより前のものをその区切りに入れて、区切りの頭からの秒にし直す。ライブのノート (`carve_engine_live_note`)、止めたときや飛んだときのノートオフはプレイヤーが前からイベントにしているので、そのまま届く。C++ の `ProcessBlock::allNotesOff` は、もともと立てていなかった (止めたことは CC やノートオフで届く)。
- **つまみ**: エフェクトと同じく `bind` で `LiveParameters` を渡す。楽器のときは `instances.instrument` でツリーを探す。
- **スイッチ (生きた入力)**: Electric Bass の奏法・モノ・フレットレス・アンプ、Acoustic Drums のパッドごとのつまみとコンプのスイッチは、ツリーのプロパティで、カーネルにはパラメーターでなく入力 (`Context::inputs`) として渡る。これを `CarveNativeBinding` の新しい `inputs` (atomic float の表) にした。C++ の `KernelLiveInputs<K>` が、ツリーを自前の Shared に読み (`CoreTraits::fromState`)、ポートの橋 (`PortBridge::before`) で数にして atomic に書く。ツリーが変わるたびに書き直すので、再生中にスイッチを変えても楽器は作り直されない。Rust は (サブ) ブロックごとに読む (C++ の `RustPort` が `before` を毎回呼んでいたのと同じ)。設定 (`"settings"`) にしなかったのは、つまみと同じく読み直しを待たずに効かせるため。
  - 前の hosted の再生は、窓が開いていて Shared がある (`LiveShared`) と、それを借りて、スイッチをツリーから読まなかった (窓の Shared には誰も書かない)。native はいつもツリーから読む。書き出しは前から自前の Shared でツリーから読んでいたので、音は同じ。
- **メーター**: エフェクトと同じ輪 (`CarveMeterRing`) で、窓の Shared (`LiveShared::instrumentKey`) に `publishMeters` で入れる。Modelled Bass は 1 回に 136 個 (弦 4 本 × 34) 書くので、`CARVE_METER_VALUES` を 16 から 160 にした (`plugins::maxNativeMeters`、型ごとに `static_assert`)。前の hosted の再生は、窓が開く前に作られたカーネルだと自前の Shared にメーターを書き、窓に届かなかった。
- **引き継ぎ**: 楽器の spec が `"settings"` だけ違えば、作り直さず新しい `Settings` を `Instrument::apply_update` で渡す (`native::instrument_update`、`identity` で比べる)。鳴っている声はそのまま。そのため、型の表の `update` は古い spec も受け取るようにした (`Option` を返し、`None` なら作り直す)。
- **遅延**: 楽器の時刻は自分の遅延の分だけずらす (`set_shift` 相当を `prepare` で。Carve の楽器は 0)。前は C++ が `latencySamples` で求めていた。楽器のあとのエフェクトのずれは前から `player.rs`。
- **パッドのモニター**: パッドがあるのはドラムキット (`drum-sampler`、Sampler) だけで、Drum Synth と Acoustic Drums にはない。Sampler はまだ hosted なので、`NoteMonitorKernel` は C++ の `render` に残した。Sampler を移すときに一緒に移す (下の「残り」)。
- **型ごとの違い**: `CorePlugin.cpp` の型の表。`NativeEffect` を `NativePlugin` にして、`liveInputs` (ツリーから読む入力があれば) を足した。楽器かどうかはカーネルの `PluginInfo::instrument`。Shared の中身をこのアプリしか用意できない型は `CoreTraits<K>::native = false` で hosted に残す (Sampler、SF2、Break、UTAU、Kick Designer)。Wavetable と Vocal Model は `RustPort` でないので、もともと対象外。(Kick Designer と Wavetable は次の節で native にした。)
- **切り替え**: `plugins::setNativeInstruments (false)` か `CARVE_HOSTED_INSTRUMENTS=1` で、楽器だけ前の通り道に戻る。`CARVE_LOG_MIDI` (C++ が楽器に渡した MIDI を出す) を付けたときも hosted になる。

#### 確かめたこと

- `carve-render --check-native-instruments [folder]` (新しい): デモ、サンプルの 4 曲 (Slate、Drum Synth、Acoustic Drums、Electric Bass が入っている)、6 種を全部入れた曲 (それぞれ 3 拍のパターンを長いクリップで繰り返し、和音、繰り返しの継ぎ目をまたぐノートとその少し前のノート、テンポの変化の拍とその少し前のノート。楽器のつまみ 2〜3 個に、エフェクトの検査と同じオートメーション。Electric Bass のスライド、Slate のピッチベンド。Electric Bass と Acoustic Drums のスイッチ。楽器の半分のあとに遅延のあるエフェクトとオートメーションのある Filter。テンポの変化 2 回) を 44.1 と 96 kHz で、native と hosted で書き出し、サンプル単位で全部同じ。オートメーションを外した同じ曲とは音が違う。続けて再生 (検査用のオーディオデバイス): ライブのノート、ノートが鳴っている途中での停止とシーク、テンポの変化をまたぐループ、再生中のつまみとスイッチ (Slate、Piano、Electric Bass の奏法、Acoustic Drums のコンプ) が、native と hosted でサンプル単位で同じ。つまみはその後から聞こえ、その前は 1 サンプルも変わらない。窓のメーター (Piano の鍵、Drum Synth と Acoustic Drums の打数) が輪を通って届く。ドラムキットのパッドが光る (hosted のまま)。
  - わざと区切りのノートのタイムスタンプを区切りの頭からにし直さないと、その曲は 98% のサンプルが違い (44.1 kHz)、再生も違う。生きた入力を読まないと、Back Room とその曲が違う。どちらも検査が落ちる。
- `--check-core-playback` に上の再生の検査を足した。
- main (11d3b32) のビルドと `cmp`: デモ、サンプル 4 曲、上の曲と前節の曲 (`.carve` にして古い carve-render で書き出し)、`--audition-presets` の 120 個、すべてバイト単位で同じ。
- carve-core の単体テスト (`native.rs`): 楽器がノートを C++ に渡していたとおりに受け取り、再生中のつまみとスイッチが次のブロックから効き、メーターが輪に届く。オートメーションの区切りにノートが分かれる。設定を作り直さずに受け取り、ほかが違えば作り直す。
- `--check-native-effects`、`--check-signal-path`、`--check-note-offs`、`--check-rust-ports`、`--check-core-export`、`--check-reinitialise`、`--check-dry-replay` (上の曲)、`carve-sync-tests`、`cargo test`、`./run.sh --check`。`CARVE_RUST_PROFILE=dev` のビルドで、デモ、サンプル、上の曲、`--check-native-instruments` を回して、オーディオスレッドで Rust が確保しないこと。

#### 残り (次の増分)

- Kick Designer と Wavetable は次の節 (その 2) で native にした。残りの Sampler / ドラムキット、SF2、Break、UTAU / Vocal Model は、その節の「残り」に。

### 内蔵楽器を carve-core が自分で鳴らす: その 2 (2026-12-14)

上の節の続き。Kick Designer と Wavetable も native にした。どちらも、ツリーの値から鳴らす前に作るもの (キック、テーブル) があるので、パラメーターとスイッチだけでは足りなかった。

- **パッチ** (`"settings"` の `"patch"`): 型が鳴らす前に音声スレッドの外で作るもの (Kick Designer はキック、Wavetable は選択とテーブル) の元。C++ の型の表 (`NativePlugin::patch`、`CoreTraits<K>::nativePatch`) がツリーから書き、`CoreSong.cpp` の `describeNative` が設定に入れる。設定なので、再生中にパッチを変えても楽器は作り直されず、曲の読み直しで受け取る。
  - carve-core では、型の表 (`effects::Port`) に `build` を足した: パッチとレートから作る (`BuildFn`)。前のパッチを渡すと、変わったところだけ作り、何も変わらなければ作らない。`native.rs` は、`prepare` (作ったとき、レートが変わったとき) と `instrument_update` (読み直し、メッセージスレッド側) で `build` を呼び、できたもの (`Built`) を `KernelEffect::take_built` でカーネルに渡す。`take_built` は入れ替えるだけで、入れ替えたもの (古いキック、古いテーブル) は `Built` に残して、引き継ぎの残り (古い `Settings`) と一緒に音声スレッドの外で捨てる。型の名前で分ける所はない。
  - 引き継ぎで比べるのは前と同じく `"settings"` を除いた spec なので、パッチが変わっても楽器は同じもの。
- **Kick Designer**: パッチは `GabberKickPlugin::readPatch` が読んだ値そのもの (数は `"%.17g"` の文字列、段の形は番号、曲線の点も)。Rust の `gabber_kick::build_kick` が、ffi_gabber (`carve_gabber_render`、hosted のときの `renderKick`) と同じ `dsp::render` で、鳴らすレートで作る。同じパッチで同じレートなら作り直さない (C++ の `atRate`: 同じレートのキックはそのまま)。
  - 鳴っている音は、新しいキックが来ても前のキックを最後まで鳴らす (C++ の声の shared_ptr)。native では `GabberKickPort` がキックを持つ: 新しいもの 1 つと、声がまだ読んでいる古いもの 2 つまで (声は 2 つなので足りる)。次のキックが来たとき、もう誰も読んでいない古いものを `Built` に入れて外に出す。音声スレッドでは確保も解放もしない。
  - `revision` は hosted の通り道 (`atRate`、`LiveSync::fillKick`) と窓だけのもので、native には要らない。窓の波形はこれまでどおり LiveSync が LiveShared に作るキックを描く (パッチを変えると、窓のためと再生のために 2 回作ることになる。1 回 数 ms)。
  - パラメーターが 0 個なので、`bind` の値の表が空でもよいようにした。
- **Wavetable**: C++ の `WavetableKernel::process` を Rust に移した (`instruments/wavetable/port.rs` の `WavetablePort`、`effects::PORTS` の `carveWavetable`)。55 個のパラメーターから `wt::makeSettings` と同じに設定を作り (テンポを読むのは LFO を拍に合わせているときだけ)、`carve_wt_engine_set_settings` と同じ変換 (`CarveWtSettings` → `Settings`) を通す。MIDI はサンプル位置 (`roundToInt (time × rate)`) で区切り、`carve_wt_engine_handle_midi` と同じ読み方。all-notes-off。C++ のカーネルは `juce::ScopedNoDenormals` の中で鳴っていたので、Rust も `effects::NoDenormals` (arm64 は FPCR の FZ、x86 は MXCSR の FTZ/DAZ) の中で鳴らす。
  - パッチは `wt::readChoices` の選択と、オシレーターごとのテーブルの出どころ: 工場のテーブルの番号か、読み込んだテーブルのフレーム (ツリーが持つ 16 ビットのまま。gzip を解いて、標準の base64 にする。`wt::loadImportedSamples`)。Rust は `carve_wt_table_from_frames` と同じ `Table::build` で作る。出どころが変わったオシレーターのテーブルだけ作り直す (選択だけ変えても、読み込んだテーブルの FFT はやり直さない)。
  - 窓: ボイス数と、テーブルを読んでいる位置は、メーター (3 つ) として輪で `WavetableKernel::publishMeters` に届く。テーブルの絵は、再生中のテーブルが LiveShared にないときの通り道 (ツリーから読む) で描く。
  - `CoreTraits<wt::WavetableKernel>::native = true`。`isNative` は、型の表に `native` があればそれに従うようにした (`RustPort` でない Wavetable も native にできる)。
- **切り替え**: これまでどおり `CARVE_HOSTED_INSTRUMENTS=1` (または `setNativeInstruments (false)`) で両方とも hosted に戻る。型ごとには `CoreTraits<K>::native`。C++ の `WavetableKernel`、`GabberKickKernel`、`renderKick` は hosted の通り道と比べる元として残した。

#### 確かめたこと

- `--check-native-instruments` の曲に Kick Designer と Wavetable を足した: キックは工場のプリセット 3 (段はツリーの JSON を通したもの) で、つまみを 1 つ動かしたもの。Wavetable はユニゾン、ワープ、フィルター、拍に合わせた LFO をカットオフへ、オシレーター B に WAV から読み込んだテーブル。ほかの楽器と同じく 3 拍のパターン (和音、継ぎ目、テンポの変化)、つまみ 3 つのオートメーション。44.1 と 96 kHz で native と hosted がサンプル単位で同じ。
  - 再生の検査: Kick Designer と Wavetable にライブのノート (和音) を足し、キックが鳴っている途中でパッチを変え (新しいキックができても、鳴っている音は前のキックのまま)、続けて新しいキックを叩く。Wavetable は同じときに選択 (フィルターの種類、ユニゾン)、オシレーター A のテーブル、つまみを変える。native と hosted でサンプル単位で同じ。窓のメーター (Wavetable のボイス数とテーブルの位置) が届く。
  - hosted の Wavetable は選択とテーブルをツリーからすぐ受け取り、native は曲の読み直しで受け取るので、この検査の再生は、変えたらすぐ (次のブロックの前に) 読み直す (`play` の `reloadAtOnce`)。アプリでは読み直しはメッセージループが次に回るときなので、選択を変えてから聞こえるまでが数 ms 遅れることがある (つまみとスイッチは前と同じくすぐ)。
  - 検査が効いていること: Wavetable がいつも 120 BPM を使うようにすると曲が 73% のサンプルで違う。読み込んだテーブルを ÷32768 で読むと 15% 違う。キックが再生中のパッチを受け取らないと再生が違う (-3 dBFS)。新しいキックが来たときに鳴っている音を切ると再生が違い、キックのパッチの基音を 1e-9 Hz ずらすと曲も違う。どれも検査が落ちる。
- main (3eb0228) のビルドと `cmp`: デモ、サンプル 4 曲、この曲と前節の曲 (`.carve` にして古い carve-render で書き出し、古い方は hosted)、`--audition-presets` の 120 個 (Kick Designer と Wavetable のプリセットを含む)、すべてバイト単位で同じ。
- carve-core の単体テスト (`native.rs`): Kick Designer がパッチのキックを鳴らし、新しいパッチで鳴っている音は前のキックのまま、次の音は新しいキックで、誰も読まなくなった古いキックは引き継ぎの残りで外に出る。同じパッチでは作り直さない。Wavetable は選択だけ変えてもテーブルを作らず、出どころが変わったオシレーターのだけ作る。
- `--check-native-effects`、`--check-signal-path`、`--check-note-offs`、`--check-rust-ports`、`--check-core-export`、`--check-reinitialise`、`--check-dry-replay` (この曲)、`--check-core-playback`、`carve-sync-tests`、`cargo test`、`./run.sh --check`。`CARVE_RUST_PROFILE=dev` のビルドで、デモ、サンプル、この曲、`--check-native-instruments`、`--check-native-effects` を回して、オーディオスレッドで Rust が確保しないこと。

#### 残り (次の増分)

- Sampler / ドラムキット (パッドを含む) と SF2 は次の節 (その 3) で native にした。
- **Break、UTAU / Vocal Model**: ループと切れ目、歌い手の用意した断片。C++ が時間をかけて用意するので、Sampler と同じく、ホストが貸すしくみができてから。

### 内蔵楽器を carve-core が自分で鳴らす: その 3 (2026-12-14)

上の節の続き。Sampler (ドラムキットも同じ型 `carveSampler`)、ドラムキットのパッド、SF2 Player を native にした。どれも鳴らすもの (音声ファイル、SF2 のフォント) が楽器のツリーでなく generator にあり、C++ が読む。

- **ホストが貸す** (新しいしくみ): `CarveInstrumentHost` に `lend_audio`、`lend_font`、`release` を足した (`carve_engine.h`、`hosted.rs`)。パッチを作るとき (`build`、音声スレッドの外) に、Rust がパスを渡すと、C++ が読んだもの (ファイルの音声 `CarveLentAudio`、SF2 のフォント `CarveFxFont`) を指すビューと手形 (handle) を返す。手形が生きているあいだ、中身は生きている (C++ の `shared_ptr` をヒープに置いたもの)。Rust では手形を `Lent` で持ち、`Drop` で `release` を呼ぶ。`Lent` は `build` が作るもの (`Built`) の中にあり、カーネルが入れ替えたあとは、引き継ぎの残りと一緒に音声スレッドの外で捨てられる。
  - コピーでなく貸すので、メモリには 1 つ: 窓の Shared (LiveSync が作る) や、同じファイルを使うほかのトラックと同じものを指す。C++ の読み込みのキャッシュ (`readSamplerFile`、`Font::load`) がそのまま共有する。
  - `effects::Port::build` と `instruments` の型の表の `update` は、ホスト (`Option<&CarveInstrumentHost>`) も受け取るようにした。`Native` は作ったときのホストを覚えておき、`prepare` の `build` に渡す。
- **Sampler**: パッチは generator の音の一覧 (`samplerSoundsOf` と同じもの。パス、ファイルの更新時刻、抜き出しの頭と長さ、ルート、鍵の範囲、ゲイン、パン。秒とゲインは `"%.17g"`)。`sampler::build` が音ごとに `lend_audio` で音声を借り、`setSamplerSounds` と同じ式 (`roundToInt`、`jlimit`) で抜き出しを求めて `Sound` の組を作る。借りられない音 (ファイルがない、読めない) は飛ばす (前と同じ)。`take_built` は `set_sounds` で組を入れ替え (外した音声を読んでいる声はその場で止まる)、古い組 (と、その借りた音声) を `Built` に入れて外に出す。同じファイルなら C++ のキャッシュが同じ音声を貸すので、鍵の範囲だけ変えても鳴っている声は続く (hosted と同じ)。
  - 更新時刻をパッチに入れたので、ファイルを書き直すとパッチが変わり、C++ が読み直したものを借りる。
  - 窓の一覧 (`Shared::summary`) はこれまでどおり LiveSync が作る (同じキャッシュから読むので、読み込みは 1 回)。
- **ドラムキットのパッド**: `CarveNativeBinding` に `notes` (`CarveNoteMonitor`: 鍵ごとの打数と押さえているか。`NoteMonitorKernel::Shared` と同じ並びで、`CoreRender.cpp` の `static_assert` が確かめる) を足した。再生で、generator がパッドを持つ (`hasPads`) とき、`bind` が `LiveShared` の `NoteMonitorKernel::Shared` を渡す (押さえている鍵は消してから)。Rust は楽器に渡す MIDI (`render` で作る、hosted のときと同じメッセージ) を、`NoteMonitorKernel` と同じ読み方 (juce の `isNoteOn` / `isNoteOff` / `isAllNotesOff` / `isAllSoundOff`) で数える。spec に印は付けなかった: パッドがあるかは `bind` が曲から分かる。C++ の `render` の `NoteMonitorKernel` は、hosted の楽器 (`CARVE_HOSTED_INSTRUMENTS=1`) のためだけに残る。
- **SF2**: パッチはファイルのパス、更新時刻、バンクとプログラム。`soundfont::build` が `lend_font` でフォントを借り、プリセットがなければ最初のもの (バンク、プログラムの順で最小。`setSoundFontSource` と同じ) にする。フォントがない (ファイルがない、読めない、パスが空) ときは無音 (前と同じ)。`take_built` は `set_font` で渡す (同じフォントならプリセットだけ替え、鳴っている音は続く)。`prepare` でフォントを忘れるので、持っているもの (`held`) を `prepare` の中で渡し直す (C++ の `PortBridge::prepare` と同じ)。
  - 前の節の「残り」では、Rust の SF2 の読み込み (`font::parse`) を使う段取りだったが、C++ のフォントを借りることにした。SF2 は数百 MB になることがあり、窓 (LiveSync の `Font::load`) と別に Rust でもう 1 つ読むとメモリが 2 倍になる。C++ と同じ読み込み (TinySoundFont の `tsf_load`) なので、壊れたファイルや Rust が読まない形式でも hosted と同じになる。同じフォントの 2 つのトラックは、`Font::load` のキャッシュで 1 つを共有する。窓のエラー表示 (`LoadReport`) はこれまでどおり LiveSync。
- **型ごとの違い**: `CorePlugin.cpp` の型の表。`CoreTraits<SamplerPortKernel>` と `CoreTraits<SoundFontPortKernel>` から `native = false` を外し、`nativePatch` を足した。`NativePlugin::patch` は、ツリーに加えて generator が持つもの (`InstrumentSources`: 音の一覧、SF2 のファイルとプリセット。`CoreSong.cpp` の `describeNative` が曲から読む) も受け取るようにした。型の名前で分ける所は増やしていない。
- **切り替え**: これまでどおり `CARVE_HOSTED_INSTRUMENTS=1` (または `setNativeInstruments (false)`) で hosted に戻る。型ごとには `CoreTraits<K>::native`。

#### 確かめたこと

- `--check-native-instruments` の曲に Sampler、ドラムキット、SF2 Player 2 つを足した。音のファイルは検査が書く (WAV 44.1 kHz モノ、AIFF 48 kHz ステレオ、FLAC 32 kHz モノ。テンポラリの `carve-native-instruments/`、毎回同じビット)。Sampler は重なる鍵の範囲、抜き出し (長さを短くしたもの、頭だけのもの)、ないファイル。ドラムキットはパッドごとの音で、2 つは同じファイルの別の所、1 つはないファイル。SF2 は TinySoundFont の例のフォント (`florestan-subset.sf2`) を 2 つのトラックで使い、1 つはフォントにないプリセット (最初のものになる)。ほかの楽器と同じ 3 拍のパターン (和音、継ぎ目、テンポの変化)、Sampler の Level のオートメーション。44.1 と 96 kHz で native と hosted がサンプル単位で同じ。それぞれの音を外した曲とは音が違う (どれも本当に鳴っている)。
  - 再生の検査: Sampler、ドラムキット、SF2 にライブのノート (和音、同じキーの叩き直し) を足し、鳴っている途中で、Sampler の音のファイルを替え、ドラムキットのパッドの鍵を動かし、SF2 のプリセットを替える (1 つはフォントにないプリセットへ、もう 1 つはそこからあるプリセットへ)。native と hosted でサンプル単位で同じ。ドラムキットのパッドが、native でも hosted でも光る (打数が合い、最後に押さえている鍵が残らない)。
  - 検査が効いていること: Sampler の抜き出しの頭を 1 サンプルずらすと曲が 86% のサンプルで違い (最大 −18.7 dBFS)、再生も違う。SF2 の最初のプリセットへの戻りをやめると、再生が違う (−1.9 dBFS)。この曲では最初のプリセットがファイルの先頭でもあり、新しいチャンネルは何もしなくても先頭を鳴らすので、書き出しでは違いが出ない。再生でプリセットを替えるときに、前のプリセットのままになるので違いが出る。どちらも検査が落ちる。
- main (e714e2f) のビルドと `cmp`: デモ、サンプル 4 曲、この曲と内蔵エフェクトの曲 (`.carve` にして古い carve-render で書き出し、古い方は Sampler と SF2 が hosted)、`--audition-presets` の 120 個、すべてバイト単位で同じ。
- carve-core の単体テスト: Sampler のパッチが借りた音声を C++ と同じに切って鳴らし、ないファイルを飛ばし、同じパッチでは作らず、入れ替えた古い組の音声を音声スレッドの外で返す (`sampler.rs`)。SF2 のパッチがプリセットのないとき最初のもの (バンク、プログラムの順) に戻り、フォントがなければ無音、`prepare` のあとも同じフォントを鳴らす (`soundfont/mod.rs`)。パッドのある楽器がノートを数え、ベロシティ 0 のノートオンとオールノートオフで離す (`native.rs`)。
- `--check-native-effects`、`--check-signal-path`、`--check-note-offs`、`--check-rust-ports`、`--check-core-export`、`--check-reinitialise`、`--check-dry-replay` (この曲)、`--check-core-playback`、`carve-sync-tests`、`cargo test`、`./run.sh --check-full` (`fuzz.sh --replay` を含む)。`CARVE_RUST_PROFILE=dev` のビルドで、デモ、サンプル、この曲、`--check-native-instruments`、`--check-native-effects` を回して、オーディオスレッドで Rust が確保しないこと。

#### 残り (次の増分)

- **Break**: `setBreakSource` が作る `Program` (音声、切れ目、速さ) をパッチと貸し出しで作る。パッチはファイルのパスと更新時刻、切れ目 (generator の BreakSliceProperties の結果を秒で、`"%.17g"`)、速さ (Repitch のときは曲の頭のテンポと小節数から C++ が求めた値をそのまま)。音声は `lend_audio` で借りる (Break の読み込みを `readSamplerFile` にそろえれば、Sampler と同じキャッシュになる)。`take_built` で `set_loop` に渡す (同じ音声なら声が続く、は Rust にもうある)。メーター (鳴っているスライスと位置) は輪で `BreakSlicer::publishMeters` に。再生モードの SysEx は今のまま MIDI で届く。Sampler とほぼ同じ大きさ。
- **UTAU / Vocal Model**: 歌い手の断片は、曲を読んだあとに C++ のワーカーが合成して増えていく (再生中にも)。パッチの時に一度借りるしくみでは足りない。`bind` で、ホストが書き換える断片の表 (トリガーの id ごとのビュー。合成が終わるたびに新しい表を atomic に差し替える) と、ライブのノートの録音を渡し、Rust はブロックごとに今の表を読む。声がまだ読んでいる断片は、今の `held()` の約束 (報告された手形はホストが生かしておく) を輪でホストに返す。今回の `Lent` (手形と `release`) はそのまま使える。Vocal Model は Rust に移した `RustPort` でない (C++ のカーネル) ので、先に移すか、hosted のままにする。

### 内蔵楽器を carve-core が自分で鳴らす: その 4 (2026-12-14)

上の節の続き。Break と UTAU を native にした。Modelled Voice (Vocal Model) は「その 5」で。

- **Break**: パッチは generator のループのファイルのパス、更新時刻、切れ目 (秒、`"%.17g"`)、Repitch のときはループが曲の何拍分か (`拍子 × 小節数`) と曲の頭のテンポ (`"beats"`、`"bpm"`。Repitch でなければ 0)。LiveSync が `setBreakSource` に渡すのと同じ値を、`CoreSong.cpp` の `describeNative` が `InstrumentSources` に入れる。
  - 音声は新しい `lend_loop` で借りる (`carve_engine.h`、`hosted.rs`)。`lend_audio` (Sampler の `readSamplerFile`) と別にしたのは、Break の読み込み (`BreakPlugin.cpp` の `loadAudio`、新しい入口は `readBreakFile`) が、いつも 2 チャンネル (モノは左を右に写す)、10 分より長いものは読まない、と違うため。Break の窓 (BreakEditor の波形、Detect、ゼロ交差への吸い付き) は 2 チャンネルの `Audio` を読むので、Sampler のキャッシュにそろえると窓の動きが変わる。`lend_loop` は窓の Shared と同じキャッシュから貸すので、メモリには 1 つ。
  - `break_slicer::build` が `setBreakSource` と同じに `Program` を作る: 切れ目はファイルのフレームで `jlimit (0, 長さ, 秒 × レート)`、速さは `jlimit (0.125, 8, ループの秒 ÷ (拍 × 60 ÷ BPM))`、Repitch でなければ 1。借りられない (ファイルがない、読めない、長すぎる、パスが空) ときは音声のないループ (鳴っている声は止まり、何も鳴らない。前と同じ)。前のパッチと、同じファイルで同じ切れ目、速さの差が 1e-12 未満なら何も作らない (`setBreakSource` が渡さないのと同じ)。
  - `take_built` は `set_loop` で渡す。同じ音声 (切れ目か速さだけ変えた、同じファイルを指し直した) なら鳴っている声は続き、違う音声なら止まる。これは前からの Rust の `set_loop` のまま。古いループ (と借りた音声) は `Built` に入れて音声スレッドの外で返す。
  - メーター (鳴っているスライスと位置) は輪で `BreakSlicer::publishMeters` に届く。ループのないブロックは何も書かない (窓の再生位置はそのまま。前と同じ)。
  - 再生モード (Reverse、Tape Stop など) の SysEx は、これまでどおりノートの前後に MIDI で届く。
  - hosted (`CARVE_HOSTED_INSTRUMENTS=1`) のときは、これまでどおり LiveSync の `setBreakSource` が Shared に入れたものを `PortBridge` が渡す。窓の波形とエラー表示 (`LoadReport`) は、native でも LiveSync が作る。
- **型ごとの違い**: `CoreTraits<BreakPortKernel>` から `native = false` を外し、`nativePatch` を足した。`InstrumentSources` に Break のものを足した。型の名前で分ける所は増やしていない。

#### 確かめたこと

- `--check-native-instruments` の曲に Break を 3 つ足した: ステレオの WAV (44.1 kHz) を Repitch (1 小節) で、自前の切れ目 (近すぎて落ちるもの、ループの終わりの近く) で。モノの AIFF (48 kHz) を 8 等分で、録音のままの速さで。ないファイル。ほかの楽器と同じ 3 拍のパターンに、Tape Stop か Reverse、Buzz、Fade Out、Fade In と Tune (−5)、最後の切れ目より上のノート。44.1 と 96 kHz で native と hosted がサンプル単位で同じ。ファイルのある 2 つは、外すと曲の音が違う。
  - 再生の検査: Break にライブのノートを足し、鳴っている途中でループを変える (1 つ目は切れ目を動かす、2 つ目は Repitch にする、3 つ目はないファイルから 1 つ目のファイルへ)。native と hosted でサンプル単位で同じ。窓の再生位置 (スライスと秒) が輪を通って届く。
  - 検査が効いていること: 速さを 1e-9 だけずらすと、曲が 31% (44.1 kHz) のサンプルで違い (最大 −100 dBFS)、再生も違う。ループを渡すたびに鳴っている声を止めると、再生が違う (−30.8 dBFS)。どちらも検査が落ちる。
- main (4d5b226) のビルドと `cmp`: デモ、サンプル 4 曲、この曲と内蔵エフェクトの曲 (`.carve` にして古い carve-render で書き出し、古い方は Break が hosted)、`--audition-presets` の 120 個、すべてバイト単位で同じ。
- carve-core の単体テスト (`break_slicer.rs`): パッチが借りたループを C++ と同じに切って速さを合わせて鳴らし、速さの差が 1e-12 未満なら作らず、同じ音声の切れ目の変更で鳴っている声が続き、古いループの音声を音声スレッドの外で返し、ないファイルで止まる。

### UTAU (その 4 の続き)

- **何が鳴っていたか**: UTAU の再生 (トリガーで断片を鳴らす、位相をそろえる遅らせ、ライブのノートの「あ」、CC 11、Gain) は前から Rust (`instruments/utau.rs`) で、C++ の `UtauKernel` は `--check-rust-ports` の比べる元。曲の中では hosted で、ブロックごとに Rust → C++ (`RustPort` と `UtauKernel::PortBridge`) → Rust と往復していた。断片の合成 (WORLD) とボイスバンクの読み込みは、これまでどおり C++ の `UtauSinger` が裏のスレッドで。
- **断片はパッチにしない**: 断片は曲を読んだあとに、再生中にも、ワーカーが合成し終えたものから増えていく。パッチを作るときに一度借りるしくみでは足りないので、`bind` で歌い手の表そのものを渡す (`CarveNativeBinding` の新しい `snippets`、`CarveSnippetTable`)。
  - 表は `UtauKernel::Shared` の `table` (id ごとの `std::atomic<Snippet*>`) をそのまま指す。`Snippet` は新しい標準レイアウトの土台 `SnippetHead` (`ready`、`playing`、音声の先頭、長さ、レート、高さ。`CarveSnippetHead` と同じ並びで、`CoreRender.cpp` の `static_assert` が確かめる) を継ぐ。`Snippet` は標準レイアウトでないので、表のポインターから土台までのずれ (`head_offset`) を `Shared` を作るときに実物で測って渡す。ワーカーは音声を書いたあと `Snippet::publish` で土台を埋め、`ready` を release で立てる。
  - ライブのノートの「あ」の録音は、これまでの `Exchange` (shared_ptr。Rust は触れない) に加えて、`Shared::liveRecording` (土台への atomic なポインター) にも出す。入れ替えた古いものは `Shared` が持ち、5 秒たって誰も読んでいなければ歌い手のタイマーで捨てる (`collectLiveRecordings`)。`Shared` は `bind` が unbind まで持つので、楽器より先に消えない。
  - Rust (`utau.rs` の `Lending`) は、`UtauKernel::PortBridge` がしていたことを自分でする: ブロックの前に、トリガーが指す断片のうち `ready` のもの (同じものは 1 度、名指しの順、1024 まで) と、ノートオンがあれば録音を引き、それぞれの `playing` を 1 つ増やす。ブロックのあとは、声がまだ読んでいるものを数え直してから、前の数を戻す (読んでいる断片が 0 になる瞬間はない)。カーネルが消えるとき (unbind の前、音声スレッドの外) にすべて戻す。音声スレッドでは確保も解放もロックもしない。歌い手は `playing` が 0 で、表から外して 5 秒たったものしか捨てないので、引いてから数えるまでのすき間も、声が読んでいる断片も、解放されない (前の hosted と同じ約束)。
  - Gain (`Shared::outputGain`) も `bind` で入力として渡す (`NativePlugin::fromShared`、`CoreTraits<UtauPortKernel>::nativeFromShared`)。ツリーにない値なので、ツリーから読む入力 (`liveInputs`) にはしない。
  - hosted に戻したとき (`CARVE_HOSTED_INSTRUMENTS=1`) は、これまでどおり `PortBridge`。
- **型ごとの違い**: `CoreTraits<UtauPortKernel>` から `native = false` を外し、`nativeFromShared` を足した。carve-core では `KernelEffect::bind_snippets` (UTAU だけが使う)。型の名前で分ける所は増やしていない。

#### 確かめたこと

- `--check-native-instruments` の曲に UTAU を足した。ボイスバンクは検査が書く (`carve-native-instruments/bank`: あ、い、う、か、さ、ら の 6 つの録音。声帯のパルスの倍音を母音のフォルマントで形づけたものと、子音のノイズ。oto.ini も。毎回同じビット)。手元のボイスバンクがなくても回る。ほかの楽器と同じ 3 拍のパターンに歌詞を付けて、44.1 と 96 kHz で native と hosted がサンプル単位で同じ。ボイスバンクを外すと曲の音が違う。
  - 再生の検査: ライブのノート (「あ」の録音)、鳴っている途中で歌詞を全部書き換え (断片がすべて作り直され、再生中にワーカーが合成したものを、次のブロックの前に受け取る)、Gain を変える。native と hosted でサンプル単位で同じ。合成の終わる時刻はワーカーしだいなので、この検査の再生は、曲を渡したあと (最初と書き換えのあと) に合成を待ってから次のブロックを鳴らす (`play` の `waitForSingers`)。合成の済んでいない断片のトリガーが鳴らないこと、済んだら次のトリガーから鳴ることは、単体テストで確かめる。
  - 検査が効いていること: native で録音を引かないと再生が違う (−23.3 dBFS)。Gain を読まないと違う (−16.0 dBFS)。再生の途中から新しく出た断片を引かないと、再生が違う (−11.2 dBFS)。どれも検査が落ちる。
- carve-core の単体テスト (`utau.rs`): 表から、ずれのある土台の断片を引き、合成の済んでいない断片は鳴らず、済んだら次のトリガーから鳴り、録音はできてから鳴る。どれも手で渡したときと同じ音。声が読んでいるあいだ `playing` が 1 で、鳴り終われば 0、押さえた鍵の録音はカーネルを消すと 0。

#### 残り (次の増分)

- **Modelled Voice (Vocal Model)**: 下の「その 5」で native にした。

### 内蔵楽器を carve-core が自分で鳴らす: その 5 (2026-12-14)

Modelled Voice (Vocal Model) を native にした。これで内蔵の楽器はすべて carve-core が自分で鳴らす。

- **何が鳴っていたか**: 声 (声帯、声道、鼻、乱流) と部屋 (FDN) は前から Rust (`instruments/vocal_model/`)。それを呼ぶカーネル (`VocalModelKernel`) と、鍵盤で弾いた音をその場で計画するもの (`VocalScore.cpp` の `planNote`、`planRelease`、`leadTime`) は C++ で、曲の中では hosted (Rust → C++ のカーネル → Rust の声) だった。歌詞の計画 (`VocalModelSinger` の `preparePart`、`replanAll`) は、これまでどおり C++ がメッセージスレッドで作る。
- **ライブの計画を Rust に移した** (`vocal_model/score.rs`): `planNote` (区間の記録なし)、`planCoda`、`planRelease`、`leadTime`、`pressureFor` と、その下の `consInfo` の表、`consGesture`、`liveExpr`、`hold` など。`VocalScore.cpp` は `-ffp-contract=off` で、`std::min`/`std::max` の NaN の扱いと `roundToInt` も写したので、`Event` の列はビット単位で同じ。`Mora` は 16 バイトのまま (`#[repr(C)]`)。
- **カーネルを Rust に移した** (`vocal_model/kernel.rs` の `VocalModelPort`): `VocalModelKernel::process` と同じ順に、ブロックの頭でつまみを声に渡し、MIDI の間を鳴らし、トリガーの SysEx (`7D 43 56` と id) で表の計画を声に予約し (先行の秒と、ブロックの中の時刻)、ノートオンでライブの計画、ノートオフでリリース、All Notes Off / CC 123 / CC 120 で止める。メーターは `voiced` と `sungHz` (輪で `VocalModelKernel::publishMeters` に)。
- **計画の表は bind で渡す** (UTAU と同じ形): `CarveNativeBinding` の新しい `plans` (`CarvePlanTable`) が、`VocalModelKernel::Shared` の `table` (id ごとの `std::atomic<Plan*>`) をそのまま指す。`Plan` は新しい標準レイアウトの土台 `PlanHead` (列の先頭、数、先行の秒) を継ぎ、歌い手が計画を作り終えたら `seal` で埋める。表のポインターから土台までのずれは `Shared` を作るときに実物で測る。計画はトリガーの時刻に声へコピーされ、歌い手は表から外して 5 秒待ってから捨てるので、数えない (前の hosted と同じ約束)。
- **鍵盤で歌う歌詞はロックなし**: 前は `liveMoras` を `SpinLock` で守り、音声スレッドが try していた。今は作り直すたびに新しい `LiveLyric` (通し番号、数、モーラ 64 個) を `Shared::liveLyric` に atomic に差し替え、古いものは 5 秒たってから歌い手のタイマーで捨てる (`collectLiveLyrics`)。どこまで歌ったか (`liveIndex`) はカーネルが持ち、通し番号が変わったら頭に戻る。C++ のカーネルも同じにした (`--check-rust-ports` と hosted のため)。
  - 使う人に見える違い: 歌詞の位置はカーネルが持つので、楽器が作り直されると (曲の読み込み、再生の準備のやり直し) 頭に戻る。前は `Shared` にあったので作り直しをまたいで続いていた。歌詞を変えたとき、止めたときに頭に戻るのは前と同じ。
- **型ごとの違い**: `CoreTraits<VocalModelKernel>` を `native = true` にし、`nativeFromShared` を足した。carve-core では `KernelEffect::bind_plans` (Modelled Voice だけが使う) と、つまみの今の値で準備する `prepare_with` (hosted の `KernelCorePlugin::prepare` がツリーの値で声を作るのに合わせた)。型の名前で分ける所は増やしていない。
- hosted に戻したとき (`CARVE_HOSTED_INSTRUMENTS=1`) は、これまでどおり C++ の `VocalModelKernel` が鳴らす。

#### 確かめたこと

- `--check-rust-ports`: 新しい「vocal planners」で、`planNote` 40000 回 (ひとつずつ)、つながった 4000 列 (ライブのリリースを含む)、`planRelease` 20000 回と `leadTime`、`pressureFor` を、C++ と Rust で `Event` と状態をビット単位で比べる (137464 回、1653660 個、すべて同じ)。カーネルは、C++ のカーネル + Rust の声と、Rust のカーネル (`carve_fx` から) を、日本語と英語の歌詞、途中で差し替えるライブの歌詞、メーターまで比べる (13248900 サンプル、同じ)。
  - 検査が効いていること: 子音の数値を 1 つ 0.45 → 0.46 にすると計画が違う (3974 回)。`liveExpr` の 0.13 → 0.131 で計画もカーネルも違う。通し番号が変わっても歌詞を頭に戻さないとカーネルが違う。どれも落ちる。
- `--check-native-instruments` の曲に、日本語 (きゃ、ん、っ、ー を含む) と英語の歌い手を足した。ほかの楽器と同じ 3 拍のパターン (テンポの変化、ループ、つなぎ目をまたぐノート) に歌詞を付けて、44.1 と 96 kHz で native と hosted がサンプル単位で同じ。歌い手を外すと曲の音が違う。
  - 再生の検査: 両方の歌い手にライブのノート、鳴っている途中で歌詞とライブの歌詞を書き換え、息のつまみを回す。native と hosted でサンプル単位で同じ。窓のメーター (歌っている高さ) が輪を通って届く。
  - 検査が効いていること: ライブの歌詞を読まない (いつも「あ」) と再生が違う (−7.7 dBFS)。トリガーの先行のずれを半分にすると曲も再生も違う (最大 −5.0 dBFS)。歌詞を差し替えたときに頭に戻さないと再生が違う (−9.8 dBFS)。どれも落ちる。
- `--check-native-effects`、`--check-signal-path`、`--check-note-offs`、`--check-core-export`、`--check-reinitialise`、`--check-dry-replay` (この曲)、`--check-core-playback`、`carve-sync-tests`、`cargo test`、`./run.sh --check`。`CARVE_RUST_PROFILE=dev` のビルドで、デモ、サンプル、この曲、`--check-native-instruments`、`--check-native-effects`、`--check-core-playback`、`--check-rust-ports` を回して、オーディオスレッドで Rust が確保しないこと (dev の `--check-rust-ports` では、Chorus、Modelled Bass、Kick Designer が −138 dBFS 以下で C++ と違う。最適化の違いで、この変更とは関係がない。release ではすべて同じ)。
- main (9dccd1c) のビルドと `cmp`: デモ、サンプル 4 曲、この曲と内蔵エフェクトの曲 (`.carve` にして古い carve-render で書き出し、古い方は Modelled Voice が hosted)、`--audition-presets` の 120 個 (Modelled Voice の 7 個を含む)、すべてバイト単位で同じ。

#### hosted の通り道の棚卸し (消していない)

内蔵の楽器がすべて native になったので、次のものは、外部プラグインと、`CARVE_HOSTED_INSTRUMENTS=1` / `CARVE_HOSTED_EFFECTS=1` (と `CARVE_LOG_MIDI`) のときのためだけにある。消すかどうかは別に決める。

- **外部プラグインのため (残る)**: `CoreRender.cpp` の `create`、`render`、`process`、`processHosted`、`prepareHosted`、`renderSidechain`、`latency`、`setDelay` と `HostedInstance`。外部プラグインの通り道なので、これは残る。
- **内蔵のエフェクトで、まだ hosted のもの**: Reference Player (`ReferencePlayerKernel`) と Master Analyzer (`MasterAnalyzerKernel`) は Rust の移植がなく、いつも `KernelCorePlugin` で鳴る。`CoreRender.cpp` の `processCore`、`prepareCore` はこの 2 つのためにも要る。
- **戻すときだけ (内蔵の楽器とエフェクト)**:
  - `KernelCorePlugin<K>` の `process` と `prepare` (内蔵の楽器とエフェクトを C++ のカーネルとしてブロックごとに呼ぶ所)。
  - `kernels/plugin/RustPort.h` と、各型の `PortBridge` (`UtauKernel`、`BreakSlicer`、`Sampler`、`SoundFontKernel`、`AcousticDrumsKernel`、`ElectricBassKernel`、`GabberKickKernel`、`Ducker`、`Compressor`、`Limiter`)。Rust → C++ → Rust と往復していた所。`RustPortsCheck` も `RustPort` を使う。
  - `CoreRender.cpp` の `Instance::monitor` (`NoteMonitorKernel`: hosted のドラムキットのパッドを光らせる)。native では carve-core が数える。
  - 歌い手と Break の、hosted のカーネルだけが読む Shared の中身: `UtauKernel::Shared` の `Exchange` (ライブの録音の shared_ptr。native は `liveRecording` を読む)、`BreakSlicer` の `setBreakSource` が Shared に入れるループ。
  - Ducker のトリガーの時刻を live の Shared に入れる所 (native では曲の設定で渡る)。
- **比べる元として残すもの**: C++ の参照カーネル (`VocalModelKernel`、`VocalScore.cpp` の計画、`UtauKernel` ほか) は `--check-rust-ports` の物差し。Rust の移植が落ち着いたら消すことを提案する。`--check-native-instruments` と `--check-native-effects` は hosted の通り道と比べるので、それを消すなら、これらの検査を参照カーネルとの比べ方に替える必要がある。

### エンジンの足固め その 3: 曲を JSON でなく構造体で渡す (2026-12-14)

アプリは、曲を編集するたびに carve-core へ曲全体を渡し直す (`MainComponent::reloadCorePlayback` → `CorePlayback::load`)。これまでは `model::Song` から `juce::var` の木を作り、`juce::JSON::toString` で文字列にし、Rust が `Song::from_json` で読み直していた。これを、C の構造体 (`include/carve_song.h`) で渡すようにした。

#### 測ったもの

`carve-render --bench-reload [曲.carve]` を足した (`tests/ReloadBench.cpp`)。曲を省くと、検査用の大きな曲を作る: 内蔵の楽器ぜんぶ + オートメーションした内蔵エフェクト 3 つずつ、グループ、リターン、マスターのエフェクト、音量とパンのオートメーション、64 音のパターンを 16 回置いたものを 4 倍にして、ジェネレーター 72、パターンのノート 5160、クリップ 1224 (JSON にすると 7.73 MB。うちクリップが 6.84 MB、プラグインの指定が 0.81 MB)。4 つの編集 (ノートを 1 つ動かす、トラックの Volume、オートメーションの点を動かす、トラックを足す) のあと、UI スレッドが `CorePlayback::load` で待つ時間の中央値 (10 回、Apple Silicon、release、ms)。

| | 合計 | flush | 曲を作る | 渡す | Rust が読む | prepare | 差し替え |
|---|---|---|---|---|---|---|---|
| 前 (JSON) | 約 245 | 0.98 | 70.4 | 130 (`JSON::toString`) | 18.4 | 13.5 | 0.85 |
| 後 (構造体) | 約 50 | 0.96 | 26.5 | 8.8 (読むのを含む) | — | 11.0 | 0.58 |

- 4 つの編集で差はない。どの編集でも曲全体を作り直すため。最初の読み込みは 866 ms → 679 ms。
- 前の 245 ms のうち 200 ms は、`juce::var` の木 (MIDI のイベント 1 つごとに `DynamicObject` と `Identifier`) と、その文字列化だった。
- `CARVE_PERF` を付けると、`core.reload` のほかに `core.reload.convert` / `.handover` / `.prepare` / `.replace` も記録する (`CorePlayback::getLoadTimes`)。

#### 形

- **C++ の側** (`src/sync/CoreSong.h`): `coreSongOf` は `juce::var` でなく `CoreSong` (トラック、バス、クリップ、MIDI のバイト列、プラグインの指定を普通の構造体と `std::vector` で) を返す。`makeCarveSong` が、それを指す `CarveSongDesc` (ポインターと数だけの C の構造体) を組み、`carve_song_new` に渡す。Rust はその場で `Song` に写し (`src/ffi_song.rs`)、C++ の側の構造体はすぐ捨ててよい。できた `CarveSong*` を `carve_engine_load_song`、`carve_preview_new_song`、`carve_analysis_new_song` に渡す。再生、書き出し、解析、プレビューのすべてがこの道を通る。
- **プラグインの指定はこれまでの形のまま**: Rust の `Song` の中のプラグインの指定は `serde_json::Value` のまま (`native.rs`、`player.rs` の比べ方や、型ごとのパッチの読み方はそのまま)。構造体からは、`describeNative` が作っていたのと同じキーの `Value` を組む。型ごとのパッチ (`settings.patch`) は型が持つ小さなかたまりなので、これまでどおり JSON の文字列で渡す (プラグイン 1 つに 1 回で、軽い)。
- **数は JSON を通したときと同じにする**: juce::JSON は double を小数 15 桁で書き、serde_json (`float_roundtrip` なし) はそれを少しずれて読むことがある。音をビット単位で前と同じにするため、構造体で渡す double は Rust が `through_json` で「juce::JSON が書いて serde_json が読んだ値」にしてから使う。ふつうの数 (1e-5〜1e6、小数あり) は、書いた 15 桁の小数を整数で求めて serde_json と同じ割り算をする (文字列にしない)。それ以外は Rust で juce と同じ書き方をして serde_json で読む。`"%.17g"` の文字列で渡していた数 (秒、テンポ、イベント) は丸めずにそのまま。
  - これは前の渡し方に音を合わせるための丸めで、いつか外してよい (外すと、小数 15 桁より細かい値を持つ曲の音が 1 ulp 単位で変わる)。
- **JSON の読み込みは残す**: `Song::from_json` と `carve_engine_load` は、`carve-core` の CLI、テスト、Web のために残した。`CARVE_DUMP_SONG` は、構造体から前と同じ JSON (`coreSongJson`) を書く。
- **ついでに軽くしたもの**: `prepare_against` がエフェクトの鎖を前の版と比べるとき、指定から `settings` を外した写しを作っていた (`native::identity`)。写さずに比べる `native::same_identity` にした (prepare が 13.5 → 11.0 ms)。

#### プレビューの丸めがひとつ減った

プレビュー (`preview::plan`) は、曲を `Value` にして作り替えたあと、`to_string` して `from_json` で読み直していた。ここで数がもう一度 (Rust の書き方 → serde_json の読み方で) 丸まることがあった。いまは `serde_json::from_value` で読むので、プレビューの曲の数は再生する曲と同じになる。プレビューの音が前と 1 ulp 単位で違うことがありうる (再生と同じ音になる方へ)。

#### 確かめたこと

- `carve-sync-tests "[handoff]"`: (1) `through_json` が `juce::JSON::toString` → serde_json と同じ値を返すこと (境目の数と、ランダムな double・拍・dB・float。手元では `RC_PARAMS="max_success=100000"` で回した)。(2) デモ、サンプル 4 曲 (2 通りの Listening)、ランダムな編集の列で作った曲で、構造体から作った `Song` が JSON から読んだ `Song` と同じこと (`carve_song_matches_json`)。`through_json` をわざと恒等にすると両方落ちる。
- origin/main (31ebdfa) のビルドと `cmp`: デモ、サンプル 4 曲、内蔵エフェクトの曲と内蔵楽器の曲 (`.carve`)、上の大きな曲、`--audition-presets` の 120 個、計 128 個の WAV がすべてバイト単位で同じ。

### エンジンの足固め その 3 の続き: 変わっていないものを使い回す (2026-12-14)

上の 50 ms は、編集のたびに曲全体を作り直していた分。編集が触っていない所を前回の結果から使い回すようにした。音は 1 ビットも変えない。

#### 測ったもの

`carve-render --bench-reload` (上と同じ大きな曲、4 つの編集、10 回の中央値、ms)。

| | 合計 | flush | 曲を作る | 渡す | prepare | 差し替え |
|---|---|---|---|---|---|---|
| 前 (その 3) | 約 48.5 | 0.95 | 25.5 | 8.6 | 10.6 | 0.56 |
| 1. クリップを使い回す | 約 32.6 | 0.95 | 9.9 | 8.6 | 10.5 | 0.56 |
| 2・3. Rust の予定とバイト列 | 約 21.5 | 0.94 | 9.9 | 6.6 | 2.7 | 0.54 |
| 歌い手の比べ方を版数に | 約 18.5 | 0.91 | 7.1 | 6.5 | 2.7 | 0.54 |

- 4 つの編集でほぼ同じ。どれも、触ったトラック 1 本 (トラックを足すなら 0 本) だけを作り直すため。

#### 1. ジェネレーターごとの MIDI クリップを使い回す (`src/sync/ClipCache.h`)

- `CorePlayback` が `ClipCache` を持ち、`coreSongOf` に渡す。ジェネレーターごとに、前回作った `CoreClip` (パターンを MIDI にし、`midiClipOf` でバイト列にし、並べ替えたもの) をとっておく。
- 使えるかどうかは、曲のツリーのリスナーが上げる版数で決める。中身を比べない (`passInputsOf` のように XML に書くと、作り直すより重い)。変更がツリーのどこに落ちたかで分ける:
  - ジェネレーターの中: そのジェネレーターの版数を上げる。ただし、ミキサーのプロパティ (音量、パン、ミュート、ソロ、グループ) と、オートメーション、モジュレーター、センド、エフェクトの下は上げない (`passInputsOf` と同じ分け方)。ジェネレーターの id が変わったら全部。
  - プレイリストの置き場所 (`CLIP`): それが指すジェネレーターの版数を上げる。指すジェネレーターが変わったとき (前のが分からない) と、プレイリストの並びが変わったときは全部。オーディオクリップとビジュアルクリップは何もしない。
  - グループ、リターン、マスター、マスタリング: 何もしない (クリップは読まない)。
  - それ以外 (曲のプロパティ = テンポ、テンポと拍子の変化、ジェネレーターの並び、これから増えるかもしれない子): 全部 (`epoch`)。
  - つまり「クリップを変えないと分かっている所」以外は捨てる側に倒す。
- とっておいたものは、ジェネレーターのノード (同じ id の別のノードなら使わない) と、聞き方 (サンプルレート、Pattern mode の自分のパターンとループの長さ) も比べてから使う。
- 歌い手 (UTAU、Modelled Voice) のクリップはとっておかない。中身が歌い手のインスタンス (ツリーより後から来ることがある) で決まるため。ただし、`compileClipsPreparing` が前回のパスを使い回すかどうかの比べ方を、XML の文字列から `ClipCache::passKey` (キャッシュの通し番号、`epoch`、ジェネレーターの版数、ノードの番号) にした。読むものの範囲は `passInputsOf` と同じ。キャッシュを渡さない道 (書き出し、解析) は、これまでどおり XML で比べる。両方の鍵は形が違うので、どちらかのパスがあれば、もう一方は作り直す (前と同じく安全な側)。
- `startOver` (別の書類) で全部捨てる。

#### 2. Rust の prepare: トラックの予定とフェーダーの曲線を引き継ぐ (`player.rs`)

- `schedule` が作るもの (イベント、ノートの span、コントローラーのレーン、`Event::Raw` が指すバイト列) を `Arc<Scheduled>` にし、`TrackState` と `Layout` で分け合う。次の版で、同じ id のトラックのクリップが前の版と**ビット単位で**同じ (`same_clips`)、テンポマップも同じ (`same_tempo`、サンプルレートを含む) なら、`schedule` を呼ばずに `Arc` を渡す。オーディオスレッドは読むだけ (これまでも作った後は書かない)。
- 音量とパンのオートメーション (`automation::interpolate`、10 ms ごとに曲線をなめる) も同じ: 点がビット単位で同じでテンポも同じなら、前の版がサンプリングしたもの (`StripCurves`、再生に使っていない写し) を複製して使う。
- 比べるために、前の版のクリップを `Layout` に持つ (`Arc<Vec<Clip>>`、使い回したときは前のものをそのまま)。下の 3 で、クリップの写しは安くなった。

#### 3. MIDI のバイト列をクリップごとに 1 本に (`song.rs` の `MidiList`)

- `Clip::midi` を `Vec<Midi>` (メッセージごとに `Vec<u8>`) から `MidiList` (位置と長さの表 + クリップで 1 本のバイト列) にした。C++ から来たバイト列は 1 回の写しで受け取る。JSON の形 (`[{ "beat", "data" }]`) は変えていない (シリアライズを自分で書いた)。
- 渡すの残り (6.5 ms) の半分は、C++ がネイティブのプラグインのパッチを JSON の文字列にする所 (`SongDesc::spec`、Wavetable のパッチが大きい)。残りは Rust がクリップのイベントごとに `through_json` をかける所とプラグインの指定を組む所。

#### 4. フェーダーだけの変更: 作らなかった

- 1〜3 のあと、この大きな曲 (72 トラック) でトラックの音量を動かしても約 18.5 ms。トラックの少ないふつうの曲では、曲全体を作り直しても数 ms に収まる。値だけを音声スレッドへ送る道 (オートメーションのないトラックだけ、確保なしで、グライドも今と同じに) を足して保つほどの差ではないと判断した。
- 曲を作る (7.1 ms) の残りは、ネイティブのプラグインの指定 (`describeNative`: Wavetable のパッチを組む所、オートメーションの点を秒にする `Song::secondsFromBeats`)。次に削るならここと、上のパッチの文字列化。どちらもプラグインの木の変更で鍵を作れば、クリップと同じやり方でとっておける。

#### 確かめたこと

- `carve-sync-tests "[reload]"` (`tests/ReloadProperties.cpp`): 空の曲とデモ曲から、ランダムな編集の列 (ジェネレーターを足す・消す・複製・並べ替え、パターン、ノートの位置・長さ・音高・強さ・歌詞、コントローラーの曲線、置き場所の追加・移動・長さ・移調・パターン・別のジェネレーターへ、テンポ、テンポと拍子の変化、ループ、ミキサー、エフェクト、オートメーション、グループ、Undo / Redo、書類の子を写しで置き換える、Pattern mode、サンプルレート) のたびに、キャッシュを持ち越して作った曲と、持たずに作った曲を JSON にして比べる。歌い手は新しく作る側では別のインスタンスで歌わせ、`compileClipsPreparing` の記憶が混ざらないようにした。手元では `RC_PARAMS="max_success=2000"`。わざと壊すと落ちる: ジェネレーターの版数を上げない (47 ケース目)、`epoch` を上げない (デモ曲の側、60 ケース目)、`passKey` を定数にする (2000 回で 40 ケース目)。
- `cargo test` の `player::reuse_tests`: ランダムな曲 (testTone のトラック、ノートと MIDI のバイト列のクリップ、ループ、音量とパンのオートメーション) にランダムな編集 (ノートの拍を 1 ulp 動かす、強さ、クリップの追加・削除、MIDI の 1 バイト、点の値を 1 ulp、テンポ、テンポ変化、サンプルレート、トラックの追加・削除・ミュート) を 24 回ずつ 400 曲。毎回、新しい `Layout` の各トラックの予定と曲線が、作り直したものと同じこと、使い回しが実際に起きたこと (1000 回より多い) を見る。`same_clips`、`same_tempo`、`made_from` をそれぞれわざと緩めると落ちる。
- origin/main (6943927) のビルドと `cmp`: デモ、サンプル 4 曲、内蔵エフェクトの曲と内蔵楽器の曲、上の大きな曲、`--audition-presets` の 120 個、計 128 個の WAV がすべてバイト単位で同じ。書き出しはキャッシュを通らない (`renderWithCore`) ので、これが見ているのは Rust の 2・3 と、キャッシュなしで作る曲が変わっていないこと。キャッシュを通る再生は、上の性質テストと `--check-core-playback` (再生中に同じ曲を渡し直しても 1 サンプルも変わらない) で見る。
- `CARVE_RUST_PROFILE=dev` (音声スレッドで確保すると止まる) で、デモとサンプル 4 曲の書き出し、`--check-core-playback`、`--check-note-offs` が通る。

### Slate の音量を 0.34 に揃えた (2026-12-14)

Slate は 4OSC の値をそのまま読むが、音量を決める部分は自前の決まりで書いていた。そのため、0.34 の曲を開くと Slate のトラックだけ音量が変わっていた (既定の音で +3.3 dB、プリセットによって -3.5〜+3.4 dB)。tracktion の 4OSC のソース (v3.2.0 の `tracktion_FourOscPlugin.cpp`、`tracktion_Oscillators.cpp`、`tracktion_Envelope.{h,cpp}`) を読んで、音量に効く部分を 4OSC と同じ決まりにした。C++ の参照 (`src/kernels/slate/Slate.cpp`) と Rust (`carve-core/src/instruments/slate.rs`) は同じに直し、`--check-rust-ports` はビット単位で一致する。

違っていたところ (4OSC の決まり → 前の Slate):

- 出力に 0.6 (-4.4 dB) を掛けていた。4OSC は声の和にマスターレベルを掛けるだけ。
- ベロシティの曲線。4OSC は `v * 25^v * 0.04` (ベロシティ 100 で -8 dB、88 で -12 dB)。前は直線 (100 で -2 dB)。ベロシティの値も 4OSC と同じく `MPEValue::from7BitInt` で 0〜1 にする。
- パン。4OSC は左右のゲインを直線で動かす (中央で 1、端でその側が 2)。前は等パワー。ユニゾンは 4OSC と同じく、Detune の幅を下から上へ等間隔に並べ、声を交互に Spread だけ右と左に置く (前は Detune の 2 倍の幅、パンも位置に比例)。Spread を上げると大きくなるのは 4OSC と同じ。
- フィルターの Q。4OSC は RBJ のバイカッドで、Q は 0.707 / (1 - 0.99 × レゾナンス)。24 dB の 2 段目は Q 0.707 で、段の間で ±1 にクリップする。前は k = 2 - 1.96 × レゾナンス (レゾナンス 0 で Q 0.5) を 2 段とも。状態変数フィルターのまま k = 1 / Q にすれば同じ応答になる。バンドパスは RBJ と同じく山の高さを 1 にした (前は Q 倍)。ベロシティはフィルターの前に掛ける (クリップの効き方が変わる)。
- フィルターのエンベロープ。4OSC は直線 (`LinEnvelope`。1 サンプルに 1 / (時間 × レート) ずつ動く) で、深さは Env Amt × 137 半音。前は一次の曲線で 72 半音。プラックのように速く閉じる音で差が大きかった (Soft Pluck で 3.5 dB)。
- アンプのエンベロープ。4OSC の `ExpEnvelope` (Analog はアタックが exp(-0.5)、ディケイとリリースが exp(-5) だけ行き過ぎる先を目指す一次の曲線。Analog でないときは -96 dB 先を目指す)。前は Analog が 1.3 を目指すアタックと -60 dB で止まる曲線、Analog でないときは直線。
- ノイズ。4OSC は標準偏差 0.1 の正規分布。前は ±1 の一様分布 (RMS で 15 dB 大きい)。一様のまま RMS を 0.1 に合わせた。
- レガート。4OSC は重ねて弾いたノートでもエンベロープをその場から始め直し、ベロシティも新しいノートのものにする。前はピッチだけ変えていた。Acid Squelch に和音を弾かせると 2.5 dB 違った。押さえているキーへ戻るときは、前と同じく音高だけ戻す (4OSC は戻らずに止まっていた)。
- グライドは 4OSC と同じく直線 (Glide の時間で着く)。前は一次の曲線。
- 発振器の位相。4OSC は無音から鳴り始めるノートごとに乱数で決めていた。前の Slate は決まった位相から走り続けたので、ユニゾンの重なり方がいつも同じで、4 声のユニゾンで 1.5 dB 大きかった。同じように、無音から鳴るノートごとに位相を乱数で決める (種は決まっているので、書き出しは毎回同じ)。

0.34 にあって今の Slate にないもの: モノ (レガートでない) で重ねたときの 10 ms のフェードと位相の振り直し (Slate はその場から鳴らし直す)、カットオフの 50 ms の平滑化、Analog の切り替えで係数が作り直されない 4OSC の不具合。どれもふつうの曲では音量にほとんど効かない。

**確かめ方**: `carve-render --check-slate-level` (`tests/PresetAudition.cpp`)。新しい Slate、4OSC の既定の音、ファクトリープリセット 12 個、0.34 の曲に入っていた形の 4OSC の状態 (エフェクトとモジュレーションのマトリクス付き) を、`--audition-presets` と同じフレーズで 32 回続けて鳴らし、平均の音量を v0.34.1 で 32 回鳴らした平均と比べる。マスターフェーダーの既定値が 0.34 のあとで -3 dB から 0 dB に変わった (`MasterBus::defaultVolumeDb`) ので、参照に 3 dB を足す。0.34 も乱数の位相なので、1 回だけ (`--audition-presets` の最大 400 ms の RMS) では Reese Bass と Soft Pluck が 3〜4 dB 揺れる。32 回の平均どうしなら 0.5 dB 以内に収まる。直す前は 15 件中 13 件が 0.5 dB を超えた。直したあとは全部 0.25 dB 以内。

| | 0.34 (+3 dB) | 直す前 | 直したあと |
|---|---|---|---|
| 新しい Slate | -12.61 | -9.41 | -12.63 |
| 既定 (4OSC の曲から) | -15.70 | -12.38 | -15.72 |
| Fat Saw Bass | -19.25 | -20.58 | -19.30 |
| Sub Bass | -17.43 | -18.28 | -17.49 |
| Reese Bass | -18.56 | -20.28 | -18.81 |
| Acid Squelch | -23.81 | -26.10 | -23.61 |
| Supersaw Lead | -24.71 | -24.92 | -24.83 |
| Square Lead | -16.75 | -16.48 | -16.80 |
| Chip Lead | -16.32 | -15.75 | -16.43 |
| Soft Pluck | -27.44 | -30.98 | -27.44 |
| Brass Stab | -19.41 | -18.19 | -19.50 |
| Warm Pad | -21.06 | -19.46 | -21.11 |
| Organ | -17.65 | -14.24 | -17.56 |
| Glass Keys | -22.02 | -20.44 | -21.97 |
| Acid Squelch (4OSC の曲から) | -23.81 | -26.10 | -23.61 |

(32 回の平均の音量、dBFS。左右の平均を、フレーズと 1 秒の余韻にわたって)

**1.0.0-alpha.1 の曲**: alpha.1 (2026-12-14) で Slate を使って保存した曲は、上の「直す前」から「直したあと」の分だけ音量が変わる (新しい Slate と既定の音は 3.2〜3.3 dB 小さく、プリセットは -3.3〜+3.5 dB)。移し替えは足さなかった。alpha.1 の曲の `carveSlate` と、0.34 から移し替えた `carveSlate` は、ファイルの上では見分けがつかない (どちらも同じ型名とパラメーター)。曲の版を見て分けても、alpha.1 の音に戻すには前の決まりの Slate を丸ごと残すことになり、マスターレベルを足し引きするだけでは戻らない (差がプリセットごとに -3.3〜+3.5 dB で違う)。0.34 から来た曲を元の音量で鳴らすほうを取った。

**ほかに変わったもの**: サンプル曲は Slate を使うので、`tests/references/core-references.json` の 17 シナリオ (Back Room の Keys、Boom Bap の Bass と Keys、Neon Streets の Bass・Chords・Lead、Slow Bloom の Pad・Arp・Sub と、それぞれのミックス) を `CARVE_WRITE_CORE_REFERENCES=core` で書き直した。`--audition-presets` を origin/main のビルドと比べると、変わったのは Slate の 12 個だけで、ほかの 108 個はバイト単位で同じ。`--audition-presets --state` は `type="4osc"` の状態も曲を読むときと同じく移し替えて鳴らすようにした。

### UTAU のボコーダーを Rust に: WORLD を world-rs に替えた (2026-12-24)

UTAU のノートの合成 (`voice::renderNote`) が使う WORLD を、C++ の mmorise/World から、Rust に移植した [world-rs](https://github.com/JamesFysh/world-rs) に替えた。C++ の WORLD はビルドから外した。

- **形**: `carve-core/src/world.rs` (解析、高さだけ、合成) と C の口 `include/carve_world.h` (2026-12-25 に合成ごと Rust に移し、`include/carve_singing.h` に替わった)。`src/voice/VoiceSynth.cpp` は、時間の引きのばし、高さの線、声のつまみ、解析の使い回しをこれまでどおり受け持ち、WORLD を呼ぶところだけが替わった。音のスレッドでは動かない。
- **フォーク**: [hashrock/world-rs](https://github.com/hashrock/world-rs) の `fix/harvest-fix-step1-sign` ブランチを、`Cargo.toml` でコミットを固定して使う (はじめは `carve-core/vendor/world-rs` に取り込んでいたが、同じ日に移した)。
  - 理由: crates.io には 0.1.0 しかなく、壊れた入力で panic することがある。それを直した 0.2.0 にも、C++ とピッチが食い違うバグが 1 つある。Harvest の `fix_step1` で、C++ の `fabs((f0 - ref) / ref)` が `(f0 - ref).abs() / ref` になっていて、`ref` が負のとき (ピッチが 1 フレーム途切れた直後など) に、捨てるはずのフレームを残していた。フォークが元と違うのは、この 1 行とそのテストだけ。
  - 更新するとき: フォークに push し、`Cargo.toml` の `rev` を替え、`carve-core` と `carve-core/web` の `Cargo.lock` を更新する。`world.rs` の `the_pitch_is_the_cpp_worlds_across_a_gap` は、この修正が消えると落ちる。使っているコミットがどのブランチからもたどれなくなるとビルドできなくなることがあるので、フォークのそのブランチは消さず、履歴も書き換えない。
  - 元で直って crates.io に出たら、crates.io の版に替える。
- **C++ の WORLD との差**: 修正の前は、録音 30 個のうち 4 個ほどで Harvest のピッチがずれ (最大 2.3 Hz)、曲の書き出しで最大 -33 dBFS の差が出た。修正のあとは、録音ごとの再合成の SN 比が最小 232 dB (中央値 248 dB)、VCV の音源で歌わせた 5 曲 (ふつうの歌、濁音と半濁音、Voice と Expression のつまみ、2 オクターブ下、15 半音上) の書き出しは 1 曲がバイト単位で同じ、残りも差は最大 -168 dBFS。
- **速さ** (x86-64、同じ 5 曲の書き出し): 合計の時間も CPU 時間も約 2 割減った。1 スレッドでは D4C が C++ の 0.56 倍、Synthesis が 0.77 倍、CheapTrick と Harvest は同じくらい。48 ノートを歌わせたときのメモリーは、合成中の山が 75 MB から 91 MB に増え、終わって返したあとは同じ (約 64 MB)。
- **壊れた入力**: 使う 4 つの口に、レート (1 Hz〜2 GHz)、長さ、NaN、大きすぎる振幅をでたらめに混ぜて渡しても panic しない (crates.io の 0.1.0 は 1 件 panic した)。world-rs は `unsafe` を禁じている。依存する rustfft と transpose には SIMD などの `unsafe` がある。RustSec に載っているのは transpose の RUSTSEC-2023-0080 だけで、使っている 0.2.3 で直っている。
- **Web**: `world.rs` は wasm でもそのまま動く。`carve_web.wasm` は 0.37 MB (gzip で 0.12 MB) 増えた。

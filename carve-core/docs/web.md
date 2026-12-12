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

- **ジェネレーター**: Wavetable、Drum Synth、Kick Designer。
- **つまみ**: アプリのパラメーター表 (名前、範囲、スキュー、既定値) から作る。既定から動かしたものは色が付き、ダブルクリックで既定に戻る。値の表示 (Hz、dB、% など) はアプリと同じ。
- **プリセット**: アプリのファクトリープリセットがそのまま並ぶ。Wavetable は 52 個、Drum Synth は 8 個、Kick Designer は 8 個。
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
  check.mjs         wasm を node で鳴らす検査
  serve.py          127.0.0.1 だけで配る。キャッシュはさせない
scripts/web-playground.sh
tests/WebGenerators.cpp   --dump-web-generators の中身
```

- **パッチの形**: アプリのものと同じ。PLUGIN 要素のプロパティそのもので、`.carvepreset` が持つものと同じ。そのため、ページで作った音はプリセットファイルにすればアプリに戻せる。
- **鳴らすコード**: アプリと同じ Rust のコードを通す。
  - Wavetable は、アプリが `CARVE_RUST_WAVETABLE` で使う `wavetable::engine::Engine` を、`WavetableParams.cpp` の `makeSettings` と同じ手順で作った設定で鳴らす。
  - Drum Synth と Kick Designer は、carve-core の `instruments::create` に渡す。この 2 つはもともとアプリのプロパティ名を読む。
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

## まだやっていないこと

- Wavetable の取り込んだテーブル (`WAVETABLE_A` / `B` の子要素) は鳴らさない。ファクトリーテーブルの番号だけを使う。
- エフェクト。carve-core にはまだ自前のエフェクトがない (`effect.rs` はホストのものだけ)。
- `generators.json` がアプリと食い違っても、気づく検査はない。アプリ側を変えたら `--refresh` すること。

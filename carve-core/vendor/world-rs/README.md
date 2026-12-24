# world-rs (取り込み)

UTAU の歌声合成に使う WORLD ボコーダーの Rust 移植。使っているのは `carve-core/src/world.rs` だけ。

- 元: <https://github.com/JamesFysh/world-rs> の commit `862760c762c8c09d9c0ccb0e67d7812d64696b54` (v0.2.0)。`world-rs/src/` をそのまま写し、`Cargo.toml` は書き直した
- ライセンス: BSD-3-Clause ([LICENSE](LICENSE)、[NOTICE](NOTICE))

## 取り込んだ理由

- crates.io にあるのは 0.1.0 だけで (2026-12 時点)、壊れた入力で panic することがある。直した 0.2.0 は公開されていない
- 0.2.0 にも、C++ の WORLD とピッチが食い違うバグが 1 つある (下)

## 元からの変更

`src/harvest/postprocess.rs` の `fix_step1` の 1 行だけ。C++ の `fabs((f0 - ref) / ref)` が `(f0 - ref).abs() / ref` になっていて、`ref` が負のとき (ピッチが 1 フレーム途切れた直後など) に、捨てるはずのフレームを残していた。直すと、実際のボイスバンクの録音で、C++ の WORLD との差は数値誤差だけになる。直さないと、ところどころでピッチが 2 Hz ほどずれる。

`carve-core/src/world.rs` の `the_pitch_is_the_cpp_worlds_across_a_gap` が、この修正が消えると落ちる。

## 新しい版にするとき

`src/` を写し直し、上のテストを回す。元で直っていて crates.io に出ていれば、このフォルダーを消して crates.io の版を使う。

# Carve の Web 版

`.carve` をブラウザーで開いて鳴らす。音は carve-core (Rust) を WebAssembly にしたもので、アプリと同じエンジン。画面は依存なしの素の JS で書く。

**まだ公開していない。** `pages.yml` はこのフォルダーを見ないので、main に入れてもサイトには載らない。

```
./run.sh --web-app            # wasm をビルドして http://127.0.0.1:8770/ で配る
./run.sh --web-app --once     # ビルドだけ
```

## できること (段階 1)

- `.carve` を開く (「開く」、ドロップ、見本の曲)。ファイルはブラウザーの外へ出ない
- 再生・停止・位置の移動 (ルーラーをクリック)・ループ範囲
- プレイリストの表示、拡大 (ピンチ、Ctrl / Cmd + ホイール)、行ごとの音量

鳴らせないトラックは、黙って違う音にせず無音にして、理由を画面に出す: 外部プラグイン、ファイルの要る音源 (Sampler、Drum Kit、SF2、SFZ、Break、オーディオクリップ)、UTAU、英語の歌、LFO を割り当てたトラック。

## 作り

| ファイル | 役目 | アプリでの元 |
|---|---|---|
| `src/tree.rs` | XML と、属性の読み方 | `juce::parseXML`、`juce::var` |
| `src/load.rs` | 読み込みの直し、旧形式の置き換え | `SongLoad.cpp`、`LegacyInstruments.cpp` |
| `src/tempo.rs` | 拍・秒・小節 | `TempoSequence.cpp`、`SongTempo.cpp` |
| `src/clips.rs` | 配置を MIDI にする | `ClipContent.cpp`、`TriggerContent.cpp`、`CoreSong.cpp` |
| `src/convert.rs` | carve-core に渡す曲 | `CoreSong.cpp` |
| `src/live.rs` | 再生中に読むつまみの値、歌の計画 | `CoreRender.cpp` の `bind` |
| `src/view.rs` | 画面が描く JSON | — |
| `src/tables.json` | 型とつまみの表。手で直さない | `carve-render --dump-web-tables` |
| `www/` | 画面と AudioWorklet | — |

wasm は 2 つ動く。ページの側は曲を読んで描くため、AudioWorklet の側は鳴らすため。スレッドは使わない (要るヘッダーを GitHub Pages が付けられない)。

## 変えたら回すもの

```
cd web && CARGO_TARGET_DIR=../carve-core/target cargo test --release
scripts/web-app.sh --once && node web/check.mjs
scripts/check-web-song.sh     # アプリと比べる。build/carve-render が要る
```

同じ規則が C++ と Rust に 2 つある。**左の列の元を変えたら Rust も直し、`scripts/check-web-song.sh` で確かめる。** エンジンに渡す曲が数値まで同じで、書き出しの差が -80 dBFS 以下であることを見る。wasm の歌だけは波形が変わりうるので (声のモデルが最下位ビットの差に敏感)、そのときは音量で比べる。新しい規則は `tests/everything.carve` に足し、`CARVE_DUMP_SONG=web/tests/everything.json` で正解を作り直す。型やつまみを足したら `scripts/web-app.sh --once --refresh`。

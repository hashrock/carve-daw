# Carve の Web 版

`.carve` をブラウザーで開いて鳴らす。音は carve-core (Rust) を WebAssembly にしたもので、アプリと同じエンジン。画面は依存なしの素の JS で書く。

**まだ公開していない。** `pages.yml` はこのフォルダーを見ないので、main に入れてもサイトには載らない。

```
./run.sh --web-app            # wasm をビルドして http://127.0.0.1:8770/ で配る
./run.sh --web-app --once     # ビルドだけ
```

## できること (段階 3 まで)

- `.carve` を開く (「開く」、ドロップ、見本の曲)、保存する (ダウンロード)。知らない要素や、鳴らせないトラックの設定も、そのまま残す
- 再生・停止・位置の移動 (ルーラー)・ループ範囲。再生したまま編集できる
- Playlist: クリップを置く・動かす・複製・消す・Pattern の長さを変える、ミュートとソロ、拡大 (ピンチ、Ctrl / Cmd + ホイール)
- Piano Roll: ノートを足す・動かす・伸ばす・複製・消す、ベロシティ、歌詞、Pattern の追加と複製
- Generator: 音源とエフェクトのつまみ、プリセット、エフェクトの追加・並べ替え・オンオフ、サイドチェイン。絵はアプリと同じ配置
- Mixer: 音量・パン・ミュート・ソロ・センド・グループ・リターン・マスター、レベルメーター
- WAV の書き出し (24 bit)
- 取り消しとやり直し (200 回)。1 回のドラッグは 1 回で戻る
- 編集中の曲をこのブラウザーに残す (IndexedDB)。閉じても、次に開くと続きから

ファイルはブラウザーの外へ出ない。

| 操作 | マウス | 指 |
|---|---|---|
| 置く | 空いた所をクリック | 空いた所をタップ |
| 選ぶ / 動かす | クリック / ドラッグ | タップ / 選んだものをなぞる (ほかの所をなぞると送る) |
| 消す | 右クリック、右ドラッグ、Delete | 長押し |
| 複製 | Cmd / Ctrl + ドラッグ、ノートは ⌘D も | — |
| クリップを Piano Roll で開く、歌詞を打つ | ダブルクリック | 選んだものをもう一度タップ |
| グリッドを無視 | Alt | — |
| 範囲を選ぶ (Piano Roll) | Shift + ドラッグ | — |

まだないもの: ノートとクリップのコピー・貼り付け、ピッチ曲線、テンポとループ範囲の編集、トラックの追加、オートメーションの編集、マスタリングのエフェクトの追加 (入っているものは動かせる)。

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
| `src/document.rs` | 編集・取り消し・未保存の判定 | — |
| `src/view.rs` | 画面が描く JSON | — |
| `src/tables.json` | 型とつまみの表。手で直さない | `carve-render --dump-web-tables` |
| `www/` | 画面、Worker (`player.js`)、AudioWorklet (`worklet.js`) | — |

wasm は 2 つ動く。ページの側は曲を編集して描くため、Worker の側は鳴らすため。Worker は約 85 ms 先まで音を作って AudioWorklet に渡す。編集のたびに曲を組み直しても、その間に音が途切れない。SharedArrayBuffer は使わない (要るヘッダーを GitHub Pages が付けられない)。

つまみの絵は、ヘルプのページと同じもの (`carve-core/web/www` の `layout.js` と `generators.json`) を使う。`serve.py` が `/play/` として配るので、写しは作らない。公開するときは、同じ場所に置く必要がある。

編集は画面が JSON で頼み、`document.rs` が曲の木に対して行う。ドラッグの間は、毎回「始まりからの変化の全部」を同じ `step` で送る。

## 変えたら回すもの

```
cd web && CARGO_TARGET_DIR=../carve-core/target cargo test --release
scripts/web-app.sh --once && node web/check.mjs
scripts/check-web-song.sh     # アプリと比べる。build/carve-render が要る
```

同じ規則が C++ と Rust に 2 つある。**左の列の元を変えたら Rust も直し、`scripts/check-web-song.sh` で確かめる。** エンジンに渡す曲が数値まで同じで、書き出しの差が -80 dBFS 以下であることを見る。wasm の歌だけは波形が変わりうるので (声のモデルが最下位ビットの差に敏感)、そのときは音量で比べる。新しい規則は `tests/everything.carve` に足し、`CARVE_DUMP_SONG=web/tests/everything.json` で正解を作り直す。型やつまみを足したら `scripts/web-app.sh --once --refresh`。

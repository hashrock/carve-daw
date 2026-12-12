# 再生と停止

transport バーの再生ボタンで曲が鳴り始め、「小節」欄が進む。停止ボタンで止まり、先頭 (001) に戻る。

## Sub-features

- `play`: 再生 / 一時停止ボタンで再生が始まり、小節カウンターが進む。
- `stop`: 停止ボタンで止まり、小節カウンターが 001 に戻る。

## How to get to it (user POV)

- transport バーの ▶ (help「再生 / 一時停止 (スペース)」) と ■ (help「停止して先頭に戻る」)。
- スペースキー。このマップではまだ確かめていない (キー入力はフォーカスに依存する)。

## Driving it with cua-driver

Preconditions:

- 音符のある曲が開いている。先に `journeys/open-sample-song.js` を実行する。
- 曲は止まっていて、小節は 001。

- **再生する。** `scripts/drive.sh "$RUN" journeys/transport-playback.js` を実行する。help「再生 / 一時停止」のボタンを押し、3 秒待つ。
- **結果。** 返り値の `before` が `001`、`playing` が `002` 以上 (120 BPM で 3 秒は 1.5 小節)、`stopped` が `001`。`pass: true`。
- **証拠。** `$RUN/transport-playing.png` は再生中の画面で、再生位置の線がクリップの上を進んでいる。

## Gotchas

- 実際に音が鳴る (既定の出力デバイス)。待ち時間は短くする。
- transport のボタンには名前がない。help の文字列で探す (`getState({query:"再生 / 一時停止"})`)。
- 「小節」欄は最初の `AXTextArea`。BPM、ループ開始、長さの欄が続く。

# サンプル曲を開く

空の曲の画面に出る「サンプル曲を開く...」から、付属のサンプル曲 (Carve Demo、Neon Streets ほか) を選ぶと、その曲が Playlist に開く。開いた曲は保存先を持たないコピーなので、タイトルは `Untitled` のまま。

## Sub-features

- `sample-menu`: 空の曲の画面のボタンで、サンプル曲のメニューが開く。
- `sample-open`: メニューで選んだ曲の Generator とクリップが Playlist に並ぶ。

## How to get to it (user POV)

- 起動直後 (空の曲) の画面中央の「サンプル曲を開く...」ボタン。
- 左上のロゴ (「Carve」ボタン、help「開く、保存、書き出し」) のメニュー。このマップではまだ確かめていない。

## Driving it with cua-driver

Preconditions:

- 起動直後の空の曲が開いている (曲を足したり開いたりしていない)。

- **メニューを開いて Carve Demo を選ぶ。** `scripts/drive.sh "$RUN" journeys/open-sample-song.js` を実行する。`AXButton "サンプル曲を開く..."` を押すと `menu` ウィンドウが開く。その中で名前が `Carve Demo` で始まる `AXMenuItem` を押す。
- **結果。** 返り値の `lengthBefore` が `001`、`lengthAfter` が `004` (「長さ」欄。デモ曲は 4 小節)。`pass: true`。
- **証拠。** `$RUN/open-sample-song.png` に Bass / Chords / Lead の 3 行と、Bassline・Am F・Melody のクリップが写っている。

## Gotchas

- Playlist の行とクリップは accessibility tree に出ない。開いたことは「長さ」欄の値とスクリーンショットで確かめる。
- メニュー項目の名前は「Carve Demo  -  いちばん小さな曲：…」のように説明つき。完全一致ではなく前方一致で探す。
- ボタンは曲が空のときだけ出る。何か足した後なら、起動し直す。

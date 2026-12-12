# Mixer

「Mixer」ボタンで Mixer ウィンドウが開き、Generator ごとのストリップ (音量フェーダー、dB 欄、Group の選択、M / S) と MASTER が並ぶ。M でそのストリップをミュートする。

## Sub-features

- `mixer-open`: 「Mixer」ボタンで `Mixer` ウィンドウが開く。
- `mixer-mute`: ストリップの M を押すと On、もう一度押すと Off。
- `mixer-volume`: フェーダー (`AXSlider`) と dB 欄 (`AXTextArea "-6.0 dB"`)。このマップではまだ確かめていない。

## How to get to it (user POV)

- 上のバーの「Mixer」ボタン。

## Driving it with cua-driver

Preconditions:

- サンプル曲 Carve Demo を開いた直後 (先に `journeys/open-sample-song.js`)。Bass の M は Off。

- **Mixer を開いて Bass をミュートし、戻す。** `scripts/drive.sh "$RUN" journeys/mixer-mute.js` を実行する。`AXButton "Mixer"` を押し、`Mixer` ウィンドウの最初の `AXButton "M"` を 2 回押す。
- **結果。** 返り値の `first` が `Off`、`muted` が `On`、`unmuted` が `Off`。`pass: true`。
- **証拠。** `$RUN/mixer-muted.png` に、Bass の M が点いた Mixer が写っている。

## Gotchas

- Mixer はメインとは別のウィンドウ。`list_windows` で `title === "Mixer"` のものを探す。もう開いているときはボタンを押さず、そのウィンドウを使う (ジャーニーはそうしている)。
- スクリーンショットを撮るために読むと、それまでのトークンが無効になる。押す前に読み直す。
- 途中で失敗すると、M が On のまま残る。次の実行は `note` にそう書いて失敗する。起動し直してから実行する。

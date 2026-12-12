# Generator の追加と undo

「+ Generator」のメニューで楽器やオーディオの行 (Generator) を足すと、Playlist に行が増え、曲が未保存になる (タイトルに `*`)。取り消すと行が消え、保存した状態と同じに戻るので `*` も消える。

## Sub-features

- `generator-menu`: 「+ Generator」で種類のメニューが開く (シンセ & キーボード、ドラム、ボーカル、サンプラー、ビジュアル、プラグイン、Sound Library、Audio track、Reference track)。
- `generator-add`: 選んだ種類の行が Playlist の末尾に増える。
- `unsaved-mark`: 曲を変えるとタイトルに `*` が付く。
- `undo`: 「取り消す」で行が消え、`*` も消える。

## How to get to it (user POV)

- Playlist の行の下の「+ Generator」ボタン。
- 取り消すは、上のバーの ↶ (help「取り消す (⌘Z)」) または ⌘Z。

## Driving it with cua-driver

Preconditions:

- 起動直後の空の曲、またはサンプル曲を開いた直後の曲 (タイトルに `*` がない)。

- **Audio track を足して取り消す。** `scripts/drive.sh "$RUN" journeys/add-generator-undo.js` を実行する。`AXButton "Generator"` を押し、`menu` ウィンドウの `AXMenuItem "Audio track"` を押す。続いて help「取り消す」のボタンを押す。
- **結果。** 返り値の `before` が `Untitled - Carve DAW`、`added` が `Untitled * - Carve DAW`、`undoEnabled` が `true`、`undone` が `Untitled - Carve DAW`。`pass: true`。
- **証拠。** `$RUN/add-generator-added.png` に新しい行 (`Audio 4` など) が写り、`$RUN/add-generator-undone.png` ではその行がない。

## Gotchas

- 種類のうち、シンセ・ドラムなどはサブメニュー。JUCE のサブメニューは、バックグラウンドのクリックやキー入力では開かなかった (2026-12-12)。トップの項目 (Audio track、Reference track) を使う。
- `*` はフラグではなく、保存した曲との比較で決まる (AGENTS.md)。だから undo で `*` が消えることが、比較が正しく働いている証拠になる。

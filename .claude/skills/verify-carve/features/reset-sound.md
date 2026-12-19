# 発音をリセット

音が残って止まらないときに、鳴っている音と残響をすぐに止める。再生は続き、曲・undo・つまみは変わらない。音が止まること自体は `carve-render --check-reset-sound` が全楽器で確かめるので、ここで見るのは入口だけ。

## Sub-features

- `RESET-MENU`: ロゴメニューの「発音をリセット」(iPad ではここだけ)。
- `RESET-EDIT`: メニューバーの 編集 > 発音をリセット。
- `RESET-KEY`: ⌘.

## How to get to it (user POV)

ロゴ → 発音をリセット、編集 → 発音をリセット、⌘.

## Driving it with cua-driver

Preconditions: 音符のある曲が開いている (`journeys/open-sample-song.js`)。

- **ロゴメニュー**: `journeys/reset-sound.js`。再生中に選び、小節が進み続けることと、タイトルに `*` が付かないことを見る。「発音をリセットしました」の表示は tree に出ないので、`reset-sound-after.png` を開いて見る。
- **編集メニュー**: `cua-driver invoke_menu` の path に `["編集", "発音をリセット"]`。`run_script` の中からは呼べない。
- **⌘.**: 背景のアプリには `hotkey` の ⌘ の組み合わせが届かない (⌘B も同じ)。確かめるなら、ユーザーの許可を得てアプリを前面に出す。

## Gotchas

- メニューが開いている間は、メインウィンドウの tree を読めない。小節は開く前に読む。

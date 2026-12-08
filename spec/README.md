# 保存・編集・undo の Quint モデル

`document.qnt` は、Generator 1 つ分の保存・編集・undo を [Quint](https://quint-lang.org/) で書いたモデル。対象は次のとおり。

- 曲のツリーと JUCE の undo 履歴。履歴は子ノードを index で覚える。
- sync が組み立てる live の Instrument。
- live のつまみを undo なしで曲に写すキャプチャ。
- 未保存判定（`capturedDocument` 同士を `isSameDocument` で比べる）。

対応する実装は `document.qnt` の冒頭に書いてある。

モジュールは 2 つある。

- `current`: 今の実装。
- `legacy`: 754e660 より前のキャプチャ、replace、undo。モデルがその時に直したバグを見つけられることを確かめるためのもの。

## 実行

```sh
npm i -g @informalsystems/quint
quint typecheck spec/document.qnt
quint run spec/document.qnt --main=current --invariant=holds --max-steps=20 --max-samples=200000
quint run spec/document.qnt --main=legacy --invariant=knobsKept --max-steps=5 --max-samples=50000
quint run spec/document.qnt --main=legacy --invariant=saveReloadsAsSeen --max-steps=8 --max-samples=50000
```

CI（`.github/workflows/test.yml` の `specs`）と `./run.sh --check` は `scripts/check-specs.sh` で、`document.qnt` の冒頭にある `// quint-ci:` の行（`current` の `holds` と、`legacy` で破れるはずの性質）を回す。サンプル数は上より少ない。新しい仕様を足すときも同じ行を書く（[DEVELOPMENT.md](../docs/DEVELOPMENT.md) の「検査」）。

`quint verify`（Apalache）は使えない。モデルが長さの変わるリストを `range(0, length)` で回すため、Apalache が受け付けない。検証はシミュレータによるランダム探索で行う。

## 性質

| 名前 | 内容 |
|---|---|
| `historyIntact` | undo/redo が、記録したのと違う子ノードを取り除かない |
| `oneHolderPerType` | Instrument 状態は plugin type ごとに 1 つ |
| `saveReloadsAsSeen` | 保存した直後に開き直すと、画面と同じものが出る |
| `noFalseUnsaved` | 開き直しても画面と同じなら「*」は出ない |
| `noMissedUnsaved` | 「*」が出ていないなら、開き直しても画面と同じ |
| `knobsKept` | undo・redo・replace で Instrument が戻るとき、最後に触っていたつまみで戻る |

`holds` は 6 つすべてをまとめたもの。

## 結果（2026-12-08）

- `current` は `holds`（6 つすべて）を満たす。20 ステップ × 20 万本のシミュレーションで違反なし。
- `knobsKept` は、#153 の修正（undo・redo の前に live のつまみをキャプチャする）より前は破れていた。最短の反例:
  1. Synth を Piano に replace する
  2. Piano のつまみを回す
  3. undo する
  4. redo する

  Piano が初期値で戻る。`legacy` モジュールでは今も同じ反例が出る。
- `legacy` は `historyIntact`、`oneHolderPerType`、`saveReloadsAsSeen` も破る。754e660 のコミットメッセージにある「replace、保存、undo、保存、開き直すと 4OSC が初期値」と同じ。
- #151 の修正を外すと（比較用コピーから使われない状態を落とさない）、`noFalseUnsaved` が破れる。replace を 3 回して元の Instrument に戻すだけでも「*」が残る。

## モデルにないもの

- 複数の Generator と、その複製・並べ替え
- エフェクトとマスタリング
- 外部プラグイン（`PLUGIN` の state）
- solo（undo されない）
- sync の遅れ（モデルでは毎回すぐに追いつく）
- Generator の type 以外の編集（`other` という整数ひとつで代表させている）

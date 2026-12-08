# Quint モデル

状態遷移のバグが出やすいところを [Quint](https://quint-lang.org/) で書いたモデル。どれも実装の関数をそのまま写していて（対応はファイル冒頭のコメント）、修正前の実装を表すモジュール（`legacy` など）も持つ。モデルがそのバグを見つけられることを確かめるためのもの。

| ファイル | 対象 |
|---|---|
| `document.qnt` | 保存・編集・undo（Generator 1 つ分） |
| `editsync.qnt` | EditSync の増分同期（リスナーの安い経路と遅延フル resync）と undo/redo |
| `utau.qnt` | UTAU シンガーの非同期再合成キュー（wanted / skipped の受け渡し） |

## CI での実行

各ファイルの冒頭にある `// quint-ci:` 行が、そのファイルの実行方法の一覧になっている。CI（`.github/workflows/test.yml` の `specs`）と `./run.sh --check` は、`scripts/check-specs.sh` でこれを回す。サンプル数は手で回すときより少ない。新しい仕様を足すときも同じ行を書く（[DEVELOPMENT.md](../docs/DEVELOPMENT.md) の「検査」）。

```
// quint-ci: test --main=<module>                                                  quint test をこのモジュールで
// quint-ci: run --main=<module> --invariant=<名前> --max-steps=N --max-samples=N       違反なしで終わること
// quint-ci: violates --main=<module> --invariant=<名前> --max-steps=N --max-samples=N  反例が見つかること（修正前のモジュール）
```

`editsync.qnt` と `utau.qnt` の本体モジュールは定数（`FIXED`、`NAIVE`）を取るので、`quint test` は `--main` に実体のモジュールを渡す。CI の設定はどれも 1 本あたり数秒〜20 秒程度。

`quint verify`（Apalache）は使えない。長さの変わるリストを `range(0, length)` で回すため。検証はシミュレータによるランダム探索で行う。

# document.qnt: 保存・編集・undo

`document.qnt` は、Generator 1 つ分の保存・編集・undo を [Quint](https://quint-lang.org/) で書いたモデル。対象は次のとおり。

- 曲のツリーと JUCE の undo 履歴。履歴は子ノードを index で覚える。
- sync が組み立てる live の Instrument。
- live のつまみを undo なしで曲に写すキャプチャ。
- 未保存判定（`capturedDocument` 同士を `isSameDocument` で比べる）。

対応する実装は `document.qnt` の冒頭に書いてある。

モジュールは 2 つある。

- `current`: 今の実装。
- `legacy`: 754e660 より前のキャプチャ、replace、undo。モデルがその時に直したバグを見つけられることを確かめるためのもの。

### 実行

```sh
npm i -g @informalsystems/quint
quint typecheck spec/document.qnt
quint run spec/document.qnt --main=current --invariant=holds --max-steps=20 --max-samples=200000
quint run spec/document.qnt --main=legacy --invariant=knobsKept --max-steps=5 --max-samples=50000
quint run spec/document.qnt --main=legacy --invariant=saveReloadsAsSeen --max-steps=8 --max-samples=50000
```

### C++ へのリプレイ

`tests/traces/document/` に `current` のトレース（ITF）を置いてある。`carve-sync-tests` の「Quint traces replay step for step on the app's code」（`tests/QuintTraceReplay.cpp`）が、各トレースの操作を実物の Song・UndoManager・Edit に順に行い、各ステップでモデルの状態と比べる（Generator の type、Instrument 状態の並びとつまみ、live のつまみ、undo/redo の可否、保存したファイル、「*」、開き直したときの見え方）。

仕様を変えたら作り直してコミットする。同じ仕様と seed からは同じファイルができる。

```sh
python3 scripts/quint-traces.py            # 16 本 × 24 ステップ、seed 7
./run.sh --sync-test "[quint]"
```

### 性質

| 名前 | 内容 |
|---|---|
| `historyIntact` | undo/redo が、記録したのと違う子ノードを取り除かない |
| `oneHolderPerType` | Instrument 状態は plugin type ごとに 1 つ |
| `saveReloadsAsSeen` | 保存した直後に開き直すと、画面と同じものが出る |
| `noFalseUnsaved` | 開き直しても画面と同じなら「*」は出ない |
| `noMissedUnsaved` | 「*」が出ていないなら、開き直しても画面と同じ |
| `knobsKept` | undo・redo・replace で Instrument が戻るとき、最後に触っていたつまみで戻る |

`holds` は 6 つすべてをまとめたもの。

### 結果（2026-12-08）

- `current` は `holds`（6 つすべて）を満たす。20 ステップ × 20 万本のシミュレーションで違反なし。
- `knobsKept` は、#153 の修正（undo・redo の前に live のつまみをキャプチャする）より前は破れていた。最短の反例:
  1. Synth を Piano に replace する
  2. Piano のつまみを回す
  3. undo する
  4. redo する

  Piano が初期値で戻る。`legacy` モジュールでは今も同じ反例が出る。
- `legacy` は `historyIntact`、`oneHolderPerType`、`saveReloadsAsSeen` も破る。754e660 のコミットメッセージにある「replace、保存、undo、保存、開き直すと 4OSC が初期値」と同じ。
- #151 の修正を外すと（比較用コピーから使われない状態を落とさない）、`noFalseUnsaved` が破れる。replace を 3 回して元の Instrument に戻すだけでも「*」が残る。

### モデルにないもの

- 複数の Generator と、その複製・並べ替え
- エフェクトとマスタリング
- 外部プラグイン（`PLUGIN` の state）
- solo（undo されない）
- sync の遅れ（モデルでは毎回すぐに追いつく）
- Generator の type 以外の編集（`other` という整数ひとつで代表させている）

# editsync.qnt: EditSync の増分同期と undo/redo

曲ツリーの変更はすべて、その場で EditSync のリスナーに届く。リスナーは安い経路（`applyMixerStateOnly`、`applyTempoOnly` など）をその場で実行するか、フル resync を後回しにする（`scheduleResync`）。後回しの先は、停止中なら次のメッセージループ（AsyncUpdater）、再生中なら 150 ms に 1 回（Timer）。モデルにあるもの:

- Generator（`notes` = 拍で置く MIDI、`timed` = 秒で置く歌声やブレイク、`audio` = wave クリップ）、配置の有無、音量、テンポマーカー 1 つ、return バス 1 つ
- Edit のトラック（Generator のスタンプか、バス）、クリップごとに置いたときのテンポ
- 1 ジェスチャ = 1 トランザクション。変更 1 つごとにリスナーが走る。undo/redo は記録した変更を逆順・正順に流し直す
- Pattern モード（`setAudition`。その場で resync）、再生・停止、時間経過（Timer）

ジェスチャは AsyncUpdater が配達されてから次が来る（ループが入力より先に配る）。Timer は再生中ならジェスチャをまたいで残る。

モジュール: `editsyncFixed`（このブランチの EditSync）、`editsyncLegacy`（修正前）。

### 性質

| 名前 | 内容 |
|---|---|
| `agreesWhenQuiet` | resync が何も予定されていなければ、Edit はフル resync が作るものと同じ（トラック、音量、クリップ、テンポ）。`sync::findSyncProblems` はこのうちトラック配置しか見ない |
| `busTracksHaveNoClips` | バスのトラックにクリップが載らない（載ると誰も取り除かない） |
| `noMisdirectedWrites` | 安い経路が、ある Generator の状態を別の Generator のトラックに書かない（resync までの一瞬でも） |

`holds` は 3 つすべて。

### 結果（2026-12-08）

`editsyncFixed` は `holds` を満たす（16 ステップ × 20 万本で違反なし、約 16 秒）。`editsyncLegacy` の最短の反例と、それぞれ C++ で確かめた結果:

1. `agreesWhenQuiet`（4 ステップ）: notes の Generator を足して配置し、テンポマーカーの bpm を変える。`applyTempoOnly` がすべての Generator のトラックを `syncAudioClips` に渡していて、これが wave クリップ以外を消す。テンポマーカーを動かすだけで、全楽器の MIDI クリップが次のフル resync まで消えていた。
2. `agreesWhenQuiet`: Pattern モードで、プレイリストにないパターンを試聴中にテンポマーカーを変える。`repositionPatternClips` は試聴クリップを知らないので、ループが古いテンポの長さのまま残る（1 を直した後も残る）。
3. `busTracksHaveNoClips`（5 ステップ）: return バスがある状態で再生し、audio Generator を足して 150 ms 以内にテンポマーカーを変える（redo を 2 回素早く押すと起きる。停止中でも、1 回の undo が両方の変更を流し直せば起きる）。`applyTempoOnly` は全トラックを位置で数えるので、まだトラックのない新しい Generator に return のトラックを割り当て、そこに wave クリップを挿す。以後どの resync もバスのクリップを消さない。
4. `noMisdirectedWrites`（5 ステップ）: Generator を消して（resync 待ち）、その後ろの Generator のフェーダーを動かす。`applyMixerStateOnly` が消えた Generator のトラックに音量を書く。次の resync で直る一瞬の誤り。

1・2 は 4ce7c85、3・4 は 2ed9751 で直した。どちらも `carve-sync-tests` にケースがある（`[sync][tempo]`）。テストは修正前の実装で失敗する。

`quint test` のシナリオ: `tempoMarkerKeepsClipsTest`（1）、`patternModeTempoTest`（2）、`waveClipOnReturnTest`（3）。両方のモジュールで通る（修正前では違反することを確かめる）。

### モデルにないもの

- エフェクト、センド、オートメーション、グループ（安い経路のうち `applySendsAndReturnsOnly` と `applyAutomationOnly` は、同じ「resync 待ちなら任せる」修正を受けているが、モデルにはない）
- Generator の並べ替えと複製（位置ずれの起き方は追加・削除と同じ）
- 拍子記号、テンポマーカーの追加・削除（子ノードの増減でフル resync になる）
- 歌声とブレイク以外の `timed` の区別、配置の複数個

# utau.qnt: UTAU シンガーの再合成キュー

メッセージスレッドは resync のたびに音符を頼み（`prepare`）、パスが続くあいだは送らずに貯め（`queued`）、落ち着いたら（`flushQueued`）ワーカーに渡す。始まる前に曲から消えた音符は飛ばし（`skipped`）、戻ってきたら送り直す。2 つのスレッドは snippet ごとの 2 つの atomic、`wanted` と `skipped` で出会う。コードのコメントは「どちらか一方だけが合成に進む」と言っている。モデルは、ワーカー側の atomic 操作 1 つを 1 ステップにして、メッセージスレッドを任意の間に挟む。パスは 2 ステップ（全音符の `wanted := true`、次に全音符の `skipped.exchange (false)` と `endPreparing`）。

モジュール: `utauQueue`（今の実装）、`utauNaive`（ジョブが「不要」を見たら `skipped` を立てて終わる、二度見しない版）。

### 性質

| 名前 | 内容 |
|---|---|
| `oneSynthesis` | snippet の音声を書くのは 1 つのワーカーが 1 回だけ |
| `pendingCounts` | `getNumPending` が、キューの数とワーカーが抱えている数の和に等しい（レンダリングはこれが 0 になるのを待つ） |
| `noSilentNote` | すべて落ち着いたら、曲にある音符の snippet はすべて合成済み |

`holds` は 3 つすべて。

### 結果（2026-12-08）

- `utauQueue` は `holds` を満たす。30 ステップ × 30 万本で違反なし（約 2 分）。CI は 20 ステップ × 2 万本（約 12 秒）。実装のバグは見つからなかった。
- `utauNaive` は `noSilentNote` を破る。最短の反例（`quint test` の `noteBackDuringSkipTest`）: 音符を頼む → flush でジョブができる → 音符が曲から消える → ジョブが「不要」を見る → 音符が戻る（`wanted := true`、`skipped` はまだ立っていないので送り直さない）→ ジョブが `skipped` を立てて終わる。音符は二度と合成されない。今の実装はここで `wanted` をもう一度見て、自分で `skipped` を取り消して合成する。

### モデルにないもの

- 合成の失敗（`failed`。失敗した音符は送り直さない、という設計どおり）
- 指紋による再利用（`lastPassResults`）。`reuseSlot` は `snippetFor` の既存キーと同じ手順なので、モデルでは区別しない
- id の巡回（65536 個）、テーブルと再生側（`startSnippet`）、退役した snippet の解放
- VocalModelPlugin（計画は同期的で、非同期のキューがない）

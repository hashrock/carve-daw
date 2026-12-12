# Quint モデル

状態遷移のバグが出やすいところを [Quint](https://quint-lang.org/) で書いたモデル。どれも実装の関数をそのまま写していて（対応はファイル冒頭のコメント）、修正前の実装を表すモジュール（`legacy` など）も持つ。モデルがそのバグを見つけられることを確かめるためのもの。

| ファイル | 対象 |
|---|---|
| `document.qnt` | 保存・編集・undo（Generator 1 つ分） |
| `editsync.qnt` | EditSync の増分同期（リスナーの安い経路と遅延フル resync）と undo/redo |
| `utau.qnt` | UTAU シンガーの非同期再合成キュー（wanted / skipped の受け渡し） |
| `notes.qnt` | note-on / note-off（再生中の編集でクリップが鳴らす音符、ライブ入力の鍵盤） |
| `midiimport.qnt` | MIDI を曲として読み込むときのテンポ・拍子、長いパターンの長さの上限、分割で作る配置の数 |

## CI での実行

各ファイルの冒頭にある `// quint-ci:` 行が、そのファイルの実行方法の一覧になっている。CI（`.github/workflows/test.yml` の `specs`）と `./run.sh --check` は、`scripts/check-specs.sh` でこれを回す。サンプル数は手で回すときより少ない。新しい仕様を足すときも同じ行を書く（[DEVELOPMENT.md](../docs/DEVELOPMENT.md) の「検査」）。

```
// quint-ci: test --main=<module>                                                  quint test をこのモジュールで
// quint-ci: run --main=<module> --invariant=<名前> --max-steps=N --max-samples=N       違反なしで終わること
// quint-ci: violates --main=<module> --invariant=<名前> --max-steps=N --max-samples=N  反例が見つかること（修正前のモジュール）
```

`editsync.qnt`、`utau.qnt`、`notes.qnt` の本体モジュールは定数（`FIXED`、`NAIVE` など）を取るので、`quint test` は `--main` に実体のモジュールを渡す。CI の設定はどれも 1 本あたり数秒〜20 秒程度。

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

# notes.qnt: note-on と note-off

鳴らした音符は、必ず何かが止める。止めるものがない音符は鳴り続ける。音符を鳴らすところは 2 つあり、モジュールも 2 つに分けた。状態は共有しない。

- `playback`: 曲の MIDI クリップ。再生中に編集され、EditSync がクリップを作り直す。
- `live`: コンピューターのキーボードや MIDI 機器で弾く鍵盤（`MidiInputController`）。弾いている間に選択が移り、Generator が消えたり戻ったり、楽器が差し替わったりする。

対応する実装は `notes.qnt` の各モジュールの前に書いてある。`carve-render --check-note-offs`（`tests/CorePlaybackCheck.cpp`）の 6 つのシナリオは、`playback` の中の決まった道筋のいくつかにあたる。tracktion の再生をやめてからは、MIDI を覗くのではなく、carve-core の再生を耳で (出力の音量で) 確かめている。

## playback

1 つの Generator のトラック。パターンをプレイリストに置き、ブロックごとに再生し、再生中に編集する。モデルにあるもの:

- 編集（パターンの音符の追加・削除、配置の追加・削除・移動）。EditSync は resync を予定するだけで、resync までエンジンは古いクリップを鳴らし続ける
- resync（`rebuildClips`）。配置 1 つにクリップ 1 つ。配置の id で対応させ、消えた配置のクリップは消し、中身や位置が変わったクリップはその場で書き換える
- ノード（tracktion の `LoopingMidiNode`）。クリップの EditItemID で前のグラフのノードを見つけ、ActiveNoteList を引き継ぐ。中身が変わっていれば、今の位置で鳴っていないはずの音を止め、鳴っているはずの音を鳴らし直す
- `CombiningNode`。グラフから消えたノードの ActiveNoteList に残る音を止める
- 再生開始・シーク・停止（どれも `PlayHead::setPosition`。プラグインに isAllNotesOff が届く）。ループの折り返しは位置の設定ではなく、連続しないブロックになるだけ
- 楽器。鳴っている音高の集合。note-off はその音高を何回鳴らしていても止める（Wavetable の `Synth::noteOff` と同じ）

定数 `LOOPING`（`newClipAdded` が `canUseProxy` を外して LoopingMidiNode にする）と `BY_ID`（クリップを配置の id で対応させる）。どちらも 783c237 で入った。

| モジュール | LOOPING | BY_ID | |
|---|---|---|---|
| `playbackFixed` | ✓ | ✓ | 今の実装 |
| `playbackLegacy` | | | 783c237 より前 |
| `playbackNoIds` | ✓ | | 比較用 |
| `playbackMidiNode` | | ✓ | 比較用 |

### 性質

| 名前 | 内容 |
|---|---|
| `noStrayNote` | resync 済みの曲でブロックを 1 つ鳴らしたあと、楽器が鳴らしているのは、曲がそのブロックの終わりでまだ鳴らしている音だけ |
| `ownedByANode` | （LOOPING のとき）楽器が鳴らしている音は、どれかのノードの ActiveNoteList にある。つまりノードがいつか止める |

`holds` は 2 つとも。止まらない音は、止まるはずだった最初のブロックの後で `noStrayNote` を破る。

### 結果（2026-12-08）

- `playbackFixed` は `holds` を満たす（24 ステップ × 20 万本で違反なし）。
- `playbackLegacy` は `noStrayNote` を破る。最短の反例は、鳴っている音符を消して resync し、次のブロックを鳴らすだけ（`deleteSoundingNoteTest`）。MidiNode は今のシーケンスから note-off を作るので、消えた音符の note-off は来ない。鳴っているクリップの配置を消しても同じ（ノードごと消え、何も送らない）。
- 破れるのは `LOOPING` を外したときだけ。`playbackMidiNode` は破れ、`playbackNoIds`（位置で対応させるが LoopingMidiNode）は破れない。位置で対応させると、消した配置の後ろのクリップが隣の中身で書き換わるが、書き換わったノードは引き継いだ ActiveNoteList のうち今の位置にない音を止める。だからモデルの上では、音が止まらない原因は MidiNode の方だった。id で対応させることは、編集のたびに後ろのクリップを全部書き換えない（鳴っている音を切って鳴らし直さない）ために要る。これは「止まらない音」とは別の性質で、モデルでは見ていない。

## live

鍵盤で弾いた音を、選択中の Generator の楽器で鳴らす。モデルにあるもの:

- 音源（`juce::MidiKeyboardState`）が 2 つ。`TypingKeyboard::state`（画面の鍵盤もここに弾く）と MIDI 機器の `keyboardState`。state は音ごとに 1 ビットで、`noteOn` は毎回リスナーに知らせ、`noteOff` はビットが立っているときだけ知らせる
- 押す・離す（`handleEvent`）。押した音は今のターゲットで鳴らして `held` に覚え、離した音は覚えた押鍵の行き先に note-off を送る
- ターゲットの移動（`setTarget`）、Generator の削除と undo での復活（トラックごと楽器が作り直される）、楽器の差し替え
- MIDI 機器のオフ・オン（`refreshDevices`。設定で切る、抜く）。聞いていない機器からは何も届かない
- 停止・シーク（全部の楽器が止まる）

MIDI スレッドのキュー（`push` と `handleAsyncUpdate`）はモデルにない。押す・離すは、その場で処理まで進む。キューが溢れたときにイベントを捨てる上限は、note-off を失う既知の道で、モデルから外した（コードのコメントどおり、モーダルの裏で際限なく溜めるよりはよい、という判断）。

定数 `BY_SOURCE` が修正。`held` を音源と音で引き、同じ鍵盤がすでに押している音の note-on は前の押鍵を終わらせ、聞かなくなった機器の押鍵はその場で終わらせる。修正前は、離した音がどの音源から来たかを見ず、同じ音高の最初の押鍵を終わらせていた。

### 性質

| 名前 | 内容 |
|---|---|
| `releaseSilences` | 今聞いている鍵をいま全部離せば、どの楽器も何も鳴らしていない |
| `heldReleasable` | `held` に覚えている押鍵の数は、音高ごとに、これから来る離鍵の数を超えない |

`holds` は 2 つとも。

### 結果（2026-12-08）

`liveFixed` は `holds` を満たす（30 ステップ × 30 万本で違反なし）。`liveLegacy`（修正前の `MidiInputController`）は両方を破る。見つかった反例は 2 つで、どちらも実装のバグだった:

1. 同じ鍵盤で同じ音を 2 回押す（A のあと Z で 1 オクターブ下げて K、または打鍵と画面の鍵盤）。state は 2 回とも note-on を知らせ、離鍵は 1 回しか知らせない。`held` に 1 つ残った押鍵が、次にその音高を離したときに使われる。選択を別の Generator に移してから同じ音を弾くと、note-off は前の Generator に行き、新しい Generator の音が鳴り続ける（`doublePressTest`）。押鍵を録音していれば、残った押鍵の開始位置から長い音符が書かれる。
2. MIDI 機器で鍵を押したまま、その機器を設定で切る（または抜く）。離鍵はもう届かず、音が鳴り続ける（`deviceOffTest`）。

どちらも 6bf5d3e で直した。1 は `carve-sync-tests` の `[live]`（`tests/LiveInputNoteOffs.cpp`）で、本物の `MidiInputController` を打鍵用の state から動かして確かめた。修正前の実装で失敗する。2 は物理 MIDI 機器がないと C++ では再現できないので、モデルとコードを読んだだけ。

### モデルにないもの

- MIDI スレッドのキューとその上限（上記）
- チャンネル。モデルの音源は 1 チャンネル。実装はチャンネルも鍵に含める
- 曲の差し替え（`setSong`）。古い Generator をすべて消して新しいものを足すのと同じで、削除と復活でまかなえる
- 録音と Capture。`heldReleasable` が守る `held` の正しさが前提になるが、書く音符の位置や長さは見ていない
- クリップの音とライブの音の相互作用（同じ楽器の同じ音高を両方が鳴らすと、先の note-off が両方を止める。止まりすぎで、止まらない音にはならない）
- 楽器ごとの違い。モデルの楽器は音高の集合。Break は note-off がなくてもスライスの終わりで止まり、モノフォニックの Wavetable は押さえている音の列に戻るが、どれも「その音高の note-off で止まる」は同じ
- 外部プラグイン

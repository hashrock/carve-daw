# Quint モデル

状態遷移のバグが出やすいところを [Quint](https://quint-lang.org/) で書いたモデル。どれも実装の関数をそのまま写していて（対応はファイル冒頭のコメント）、修正前の実装を表すモジュール（`legacy` など）も持つ。モデルがそのバグを見つけられることを確かめるためのもの。

| ファイル | 対象 |
|---|---|
| `document.qnt` | 保存・編集・undo（Generator 1 つ分） |
| `utau.qnt` | UTAU シンガーの非同期再合成キュー（wanted / skipped の受け渡し） |
| `notes.qnt` | note-on / note-off（再生中の編集でクリップが鳴らす音符、ライブ入力の鍵盤） |
| `midiimport.qnt` | MIDI を曲として読み込むときのテンポ・拍子、長いパターンの長さの上限、分割で作る配置の数 |
| `transport.qnt` | carve-core の再生・停止（コマンドのキューと backlog、停止・シーク・ループ、再生中の差し替え、別の文書を開くとき、ライブの鍵盤、シンガー） |
| `touch.qnt` | Playlist に触れる指（2 本指、80 ms の待ち、長押し、音量のポップアップ、取り消し） |

## CI での実行

各ファイルの冒頭にある `// quint-ci:` 行が、そのファイルの実行方法の一覧になっている。CI（`.github/workflows/test.yml` の `specs`）と `./run.sh --check` は、`scripts/check-specs.sh` でこれを回す。サンプル数は手で回すときより少ない。新しい仕様を足すときも同じ行を書く（[DEVELOPMENT.md](../docs/DEVELOPMENT.md) の「検査」）。

```
// quint-ci: test --main=<module>                                                  quint test をこのモジュールで
// quint-ci: run --main=<module> --invariant=<名前> --max-steps=N --max-samples=N       違反なしで終わること
// quint-ci: violates --main=<module> --invariant=<名前> --max-steps=N --max-samples=N  反例が見つかること（修正前のモジュール）
```

`utau.qnt`、`notes.qnt`、`transport.qnt` の本体モジュールは定数（`FIXED`、`NAIVE` など）を取るので、`quint test` は `--main` に実体のモジュールを渡す。CI の設定はどれも 1 本あたり数秒〜20 秒程度。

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
python3 scripts/quint-traces.py --spec document   # 16 本 × 24 ステップ、seed 7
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

# editsync.qnt（消した）

EditSync（曲を tracktion の Edit へ増分で写していたもの）の安い経路と遅延 resync のモデルだった。2026-12-08 に 4 つのバグを見つけ、C++ で直した。M3 13d で EditSync が tracktion と一緒になくなったので、モデルも消した（git の履歴にある）。carve-core は曲を毎回まるごと作り直す（`coreSongOf`）ので、同じ種類の食い違いは起きない。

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

# transport.qnt: 再生・停止

carve-core の再生を、UI スレッドとオーディオスレッドの 2 つに分けて書いたモデル。UI スレッドがコマンドを送り、オーディオスレッドがブロックごとにそれを取り出して曲を鳴らす。そのあいだに、止める・シークする・ループする・編集を差し替える・別の文書を開く・鍵盤を弾く、が任意の順に挟まる。`notes.qnt` の `playback` は tracktion 時代の EditSync とクリップのノードのモデルで、こちらは今の carve-core のプレイヤーそのもの。

## モデルにあるもの

- UI スレッド: 再生、停止、シーク、ループの設定、編集と読み込み（`Session::load`。前の版に対して準備して `Controller::replace`）、別の文書を開く（`MainComponent::loadSong`: 停止、`Session::start_over`、0 へのシーク。読み込みは次のメッセージループで）、ライブの鍵盤（`Session::live`）、離鍵が届かない鍵、UI のタイマー（`collect_garbage`）
- キュー: rtrb のキュー（モデルでは 2 つ。実物の `COMMAND_CAPACITY` は 64）と、その後ろの `Controller` の backlog（`send`・`wait`・`flush`）
- オーディオスレッド（`Player::process`）: `apply_commands`、前のブロックの終わりでループが折り返したときに残した離鍵（`flush_pending`）、ブロックの中の曲のイベント（ブロックの途中・終わりでのループの折り返し、開始とジャンプのあとに鳴っている音符を鳴らし直す `strike_held`）、楽器が送られたものを鳴らす
- 鳴っているもの: 楽器ごとに、クリップの鍵、ライブの鍵、シンガー（UTAU、Modelled Voice）が歌っている音符。シンガーの音符はトリガーの SysEx で始まり、鍵ではないので、離鍵では止まらない。自分の長さが尽きるか、停止・シークの `Event::Halt` で止まる

時間は単位で数える（1 単位が 1 拍。ブロックは 1 単位か 2 単位）。音符 [s, e) は s で鳴り、e で離す。プレイヤーのレイテンシは 0（停止した位置がそのまま聞こえている位置）。

### 拍と秒

曲ごとにテンポがある（`TEMPOS`: 1 拍が 1 秒か 2 秒）。シークとループは秒でプレイヤーに渡る。プレイヤーは位置とループを、いま持っている曲のサンプルで覚え、`Replace` でテンポが変わると同じ拍に移す。モデルではこれを拍で持つ: `Seek` と `SetLoop` は、適用したときにプレイヤーが持っている曲のテンポで拍に戻し、`Replace` では動かさない。だから、別の曲のテンポで秒にした時刻は、違う拍に落ちてそのまま残る。

曲の終わりだけが単独で渡ることはない。範囲のない曲では、曲の終わりがループの終わりとして渡る。

## コードとの対応

| モデル | コード |
|---|---|
| `setLoopTo`、`loadAgainst` の後半、`uiSent`、`loadedTempo` | `CorePlayback::setLoop`・`sendLoop`・`load`、`sentLoop`、`loadedTempo`（src/sync/CoreRender.cpp） |
| `seekTo` | `Transport::setPositionBeat`、`CorePlayback::setPositionBeat` |
| `sendOne`、`waitIn`、`flushed` | `Controller::send`、`wait`、`flush`（carve-core/src/player.rs） |
| `applyCmd` | `Player::apply_commands`（Play、Stop、Seek、SetLoop、Live、Replace） |
| `releases`、`releaseAll` | `push_releases`、`Arrangement::release_all` |
| `halted` | `Arrangement::halt`。楽器側は utau.rs の `Utau::halt`、vocal_model/kernel.rs の `halt`。ライブの鍵は残る |
| `takeOver` | `Arrangement::take_over` と、Replace がそのブロックで古いトラックに送られていたイベントを引き継ぐところ |
| `unit`、`eventsAt`、`strikeHeld` | `Player::process_with_stems` の再生部分、`strike_held` |
| `prepare` | `Arrangement::prepare_against`（同じ id・同じ種類のトラックは引き継ぎ、それ以外は楽器を作る） |
| `load`、`openDocument`、`keyDown`、`keyUp` | `Session::load`、`MainComponent::loadSong` と `CorePlayback::startOver`、`Session::live`（src/sync/CoreRender.cpp の `CorePlayback` 経由） |
| `renderInst` | 楽器。synth は鍵ごとに鳴る・止まる（離鍵はその鍵のクリップとライブの両方を止める）、singer は鍵をライブとして聞き、トリガーで歌い、Halt で歌をやめる |

## モジュール

定数で、バグそれぞれの前のコードを選ぶ。下の 2 行と `transportApp` のほかは、`LOOP_IN_SECONDS` と `SEEK_IN_SECONDS` は偽、キューは 2 つ。

| モジュール | DROP_WHEN_FULL | START_OVER | HALT | COALESCE_REPLACE | |
|---|---|---|---|---|---|
| `transportFixed` | | ✓ | ✓ | | 今の実装 |
| `transportDropWhenFull` | ✓ | ✓ | ✓ | | fdf5d78 より前: キューが一杯なら捨てる |
| `transportNoStartOver` | | | ✓ | | 89137b1 より前: 文書を開いても前の曲の楽器を引き継ぐ |
| `transportNoHalt` | | ✓ | | | ed8cdf2 より前: 停止・シークでシンガーを止めない |
| `transportCoalesceReplace` | | ✓ | ✓ | ✓ | このモデルで見つけたバグの修正より前: backlog で待っている曲を次の曲で置き換える |
| `transportLoopInSeconds` | | ✓ | ✓ | | 1cc2c9fb より前: アプリが、自分の持つ曲のテンポでループを秒にする |
| `transportSeekInSeconds` | | ✓ | ✓ | | 拍で渡すようにする前: アプリが、自分の持つ曲のテンポで位置を秒にする |
| `transportApp` | | ✓ | ✓ | | `transportFixed` と同じで、キューが 64（C++ へのリプレイ用） |

## 性質

ブロックを鳴らした直後に見るもの:

| 名前 | 内容 |
|---|---|
| `stopSilences` | 止まっていれば、曲のものは何も鳴っていない（クリップの鍵も、歌も）。ライブの鍵は止めても鳴り続けてよい |
| `singersHalted` | シンガーが歌っている音符は、最後の停止・シークより後に始まったもの |
| `releasable` | 楽器が鳴らしているクリップの鍵は、そのトラックの `active` に数えてある。つまり離鍵（音符の終わり、停止、シーク、ループの折り返し、差し替え）がいつか止める |
| `noStrayNote` | 再生中、楽器が鳴らしているクリップの鍵は、曲が今の位置で鳴らしているもの（または折り返しで離鍵を残しているもの） |
| `takeoverMatches` | どのトラックも自分の楽器を鳴らしている: そのトラックのために、その種類で作ったもの。引き継ぐ楽器が見つからなかったトラックはない（`Status::missing` が 0） |
| `oneDocument` | 鳴らしている曲の楽器は、どれもその文書のために作ったもの |

コマンドがすべてプレイヤーに届いてから見るもの:

| 名前 | 内容 |
|---|---|
| `liveHeld` | ライブの鍵が鳴っているのは、その曲の文書で押さえている鍵か、離鍵が届かなかった鍵だけ |
| `transportAgrees` | プレイヤーの再生・停止が、UI の言っているとおり |
| `loopOnBeats` | ループが、UI の頼んだ拍にある。ループ・テンポ・曲のどれが先に届いても |
| `loopKeptOnceLoaded` | 同じことを、曲を読み込み終えたあとだけで見る（ここで違えば、ずっと違うまま）。`holds` には入れず、`transportLoopInSeconds` の反例に使う |

いつでも見るもの:

| 名前 | 内容 |
|---|---|
| `seekLands` | シークは、頼まれた拍に着く |
| `orderKept` | コマンドはなくならず、追い越さない。適用したもの、続いてキューと backlog で待っているものを並べると、送ったものから「後に同じ種類が来たシークとループの設定」を抜いたものになる |

`holds` は `loopKeptOnceLoaded` のほかすべて。止まらない音は `releasable`・`noStrayNote`・`stopSilences`・`singersHalted` のどれかを破る。歌の音符は長さが尽きれば止まるので、止まらないのは停止・シークを越えて歌い続けるときだけ。

## 結果（2026-12-15）

- `transportFixed` は `holds` を満たす。40 ステップ × 100 万本で違反なし（10 コアで約 3 分半）。CI は 30 ステップ × 3 万本（8 コアで約 5 秒）。
- 修正前の 3 つのバグは、それぞれのモジュールで 1 秒もかからずに見つかる（CI の `violates` 行）。名前つきのシナリオ（`quint test`）が最短の道筋:
  - `transportDropWhenFull`: キューが一杯のあいだに停止を押すと、プレイヤーは鳴り続ける（`droppedStopTest`、`transportAgrees`）。離鍵も捨てられ、鍵が鳴り続ける（`droppedReleaseTest`、`liveHeld`）。
  - `transportNoStartOver`: 離鍵の届かなかった鍵を押さえたまま同じ文書を開き直すと、新しい文書の同じ id のトラックが古い楽器を引き継ぎ、鍵が鳴り続ける（`reopenedTest`、`liveHeld`、`oneDocument`）。
  - `transportNoHalt`: シンガーが歌っているところで停止すると、歌が止まらない（`stopSingerTest`、`singersHalted`、`stopSilences`）。
- **新しいバグを 1 つ見つけて直した**（`transportCoalesceReplace`、`takeoverMatches`）。`Controller::wait` は、backlog で待っている曲を次の曲で置き換えていた（「最新の曲だけが意味を持つ」）。ところが `Session::load` は次の曲を前の曲（待っている方）に対して準備する。引き継ぐトラックの index も、作らずに引き継ぐ楽器も、前の曲のもの。置き換えると、次の曲はプレイヤーが鳴らしている、さらに前の曲から引き継ぐ。トラックの並びが違えば別のトラックの楽器を、前の曲で種類を変えたトラックなら古い種類の楽器を、前の曲で足したトラックなら何も見つけられない（無音、`Status::missing`）。間に送ったライブの鍵の index も、前の曲のもの。最短の道筋（`twoEditsTest`）: キューが一杯のあいだに、トラック 0 を synth から singer に変えて読み込み、さらに音符を足して読み込む。トラック 0 は singer の曲で synth の楽器を鳴らす。起きるのは、オーディオスレッドが止まっていて（デバイスの切り替え、スリープ）キューが 64 個一杯のあいだに、2 回以上読み込んだとき。直し方: 曲は置き換えず、順に待たせる（シークとループの設定は今までどおり、後ろの同じ種類で置き換える）。`carve-core/tests/queue_full.rs` の `an_edit_waiting_behind_another_takes_over_from_the_song_before_it` が、修正前は `missing_instruments() == 1` で落ちる。backlog は読み込み 1 回につき曲 1 つ分伸びる。その曲は、引き継ぐトラックの楽器を持たないので小さい。

### 秒と拍（2026-12-24）

- `transportFixed` は、位置・ループ・テンポだけを動かす `timeStep` でも `holds` を満たす（CI は 30 ステップ × 3 万本を、`step` とは別に回す）。
- `transportLoopInSeconds` は `loopKeptOnceLoaded` を破る。最短の道筋（`loopBeforeSongTest`）: 遅い曲を開いている所へ速い曲を開き、曲の差し替えより先にループが届く。4 拍のループが 2 拍で戻る。曲が先なら何も起きない（`songBeforeLoopTest`）。
- **C++ へのリプレイで新しいバグを 1 つ見つけて直した**。再生中にテンポを変えると、聞こえている位置（`Status::audible`。再生ヘッドと、停止したときの位置）がずれた。`Player` の `marks` は「何サンプル出したとき、どこにいたか」を覚えるが、テンポが変わったあとも、変わる前に出したサンプルを新しいテンポで数えていた。今は `Replace` でテンポが変わったら、聞こえている所と鳴らしている所から数え直す。モデルの `pos` は正しく、コードの方が違っていた。
- `transportSeekInSeconds` は `seekLands` を破る（`seekBeforeSongTest`）。テンポを変えてから曲が読み込まれるまでの間にシークすると、違う拍に着く。普段はメッセージループの 1 回分だが、書き出し中は読み込みを止めているので、その間ずっと起きていた。位置もループと同じく拍で `CorePlayback` に渡し、読み込んだ曲のテンポで秒にするようにした（tests/LoopTempoTests.cpp の `A seek lands on its beat, ...`）。

## Rust へのリプレイ

`tests/traces/transport/` に `transportFixed` のトレース（ITF）を置いてある。ランダムなもの 24 本（40 ステップ）と、名前つきのシナリオ 12 本。`cargo test --release`（carve-core/src/player/trace_tests.rs の `transport_traces_replay_step_for_step_on_the_player`）が、各トレースのコマンドを本物の `Session`・`Controller`（キューの大きさはモデルと同じ 2）に送り、本物の `Player` でブロックを鳴らし、各ステップのあとでモデルの状態と比べる: backlog とキューの長さ、再生中か、位置、聞こえている位置、ループ、`Status::missing`、トラックごとに、最後のブロックで送られたイベント、`active`、残している離鍵、どの楽器を鳴らしているか（どのトラックのために、どの種類で、どの文書で作ったか）。

1 単位は、モデルのテンポ 1 で 128 サンプル（8192 Hz、960 bpm で 1/4 拍）、テンポ 2 で 256 サンプル（480 bpm）。synth は testTone、singer は wavetable（種類が違うので、種類を変えると楽器を作り直す）。synth の音符はアプリと同じく MIDI のバイト列で、singer の音符はトリガーの代わりの SysEx で送る。楽器の中（何が鳴っているか）は比べず、送られたイベントを比べる。モデルの楽器はイベントから決まる。

仕様を変えたら作り直してコミットする。同じ仕様と seed からは同じファイルができる。

```sh
python3 scripts/quint-traces.py --spec transport
cd carve-core && cargo test --release trace_tests
```

確かめたこと: プレイヤーの次の改変は、どれもリプレイが落とす。停止で Halt を送らない、差し替えで残らない音符を離さない、差し替えで折り返しの残した離鍵を見ない、差し替えがそのブロックの古いイベントを引き継がない、ブロックの終わりの折り返しで離鍵を残さない、シークでライブの鍵を止める、待っている曲を置き換える、差し替えでループを新しいテンポに移さない。

## C++ へのリプレイ

`tests/traces/transport-app/` に `transportApp` のトレースを置いてある。`timeStep` のランダムなもの 24 本（40 ステップ）と、シナリオ 2 本。`carve-sync-tests "[quint]"`（tests/TransportTraceReplay.cpp）が、アプリの `Transport` と `CorePlayback` に同じ操作をし、音を出さないデバイスで carve-core を 1 ブロックずつ鳴らして、再生中かと位置をモデルと比べる。Rust のリプレイは秒を受け取る側、こちらは拍を秒にする側を見る。`TransportBar` のタイマーは通らない（tests/LoopTempoTests.cpp が見る）。

確かめたこと: `CoreRender` を 1cc2c9fb の前に戻し、秒でループを渡すと、`loopBeforeSongTest` を含めて落ち、`songBeforeLoopTest` は通る。

```sh
python3 scripts/quint-traces.py --spec transport-app
./run.sh --sync-test "[quint]"
```

## モデルにないもの

- レイテンシ（停止は聞こえている位置で止まる。`Status::audible`）
- 曲の途中のテンポ変更（モデルのテンポは曲に 1 つ。tests/LoopTempoTests.cpp が見る）
- コントローラー・ピッチベンドの送り直し（`resend_controllers`）、MIDI のチャンネル（アプリの音符は 1 チャンネル）
- 同じ鍵で重なる音符（アプリの MIDI は、重なられた方の離鍵を落とす。モデルでは重ならない）
- `block_events` の上限（`push_event` は上限を超えたら捨てる）、ゴミのキューとリーク
- エフェクト・バス・フェーダー・オーディオクリップの引き継ぎ（`effects_from`、`strip_from`、`audio_from`）、ミュートとサイドチェイン
- 同じ種類の楽器の設定の変更（`apply_update`）。モデルでは種類が同じなら引き継ぐだけ
- 外部プラグイン（Halt は届かない。`hosted.rs`）、Modelled Voice の細かい違い（押さえたライブの鍵があれば、歌の予定だけを消す）
- `CorePlayback::startOver` のホスト側（取っておいたカーネル、`clipCache`）、書き出し中の停止（`setSuspended`。そのあいだアプリは読み込まない）
- 止まりすぎ。クリップの離鍵が同じ鍵のライブの音も止めるのは、止まらない音にはならないので見ていない

# touch.qnt: 指の順番

Playlist に 2 本までの指が触れたとき、何が始まり、何が取り消されるかのモデル。押す・動かす・離す・80 ms の時間切れ・長押し・ポップアップの開閉・指の下の部品が消える・Esc・別の曲を開く・画面の回転を、好きな順に起こす。対応する実装（`FirstFingerWait`、`TwoFingerScroll`、`LongPressAsRightClick`、`VolumeFaderPopup`、`PlaylistComponent` のドラッグ）は、ファイルの冒頭に書いてある。

### 不変条件

| 名前 | 内容 |
|---|---|
| `scrollBeginsNothing` | 2 本指のスクロールは、曲を何も変えない |
| `editsStay` | 1 本目が別の場所にある 2 本目は、前の編集を取り消さない |
| `onlyAHeldPressIsTimed` | 長押しを計るのは、押した部品の上に指があるときだけ |
| `restIsRest` | 指が全部離れたら、何も途中で残らず、次の長押しも効く |
| `oneStep` | 1 つの操作（ポップアップを開いてから閉じるまで）は、undo 1 回で元に戻る |
| `noEmptyStep` | 音量のドラッグを取り消したあとに、何もしない undo が残らない |
| `pressStaysInItsSong` | 押したときの曲と違う曲には、何もしない |
| `longPressPaintsNothing` | 空いた所の長押しは、曲も undo も押す前のままにする |
| `dragHasItsFader` | つまみのドラッグ中は、そのフェーダーが出ている |

### 見つけた不具合

`touchFixed` が今の実装。ほかのモジュールは定数を 1 つだけ変えた、直す前の動きで、どれも `violates` で反例が出る。

| モジュール | 直す前の動き |
|---|---|
| `touchNoWait`、`touchNoRejoin` | 585c0ec8 より前。2 本指の 1 本目で描く。スクロール中に離して置き直した指で描く |
| `touchDismissTimes` | 6155c8cb より前。ポップアップを閉じた指で、長押しのリングが出る |
| `touchOthersFirst` | 1 本目がツールバーやフェーダーの上にあるとき（長押しのあとも）、2 本目が Playlist に触れると、直前の編集が取り消される |
| `touchTimesBeside` | スクロール中に離して置き直した指を止めると、長押しのリングが出る。もう 1 本を離したあとも止めていると、下の Clip が消える |
| `touchHeldOver` | 押してから曲が替わると、待っていた押下や長押しが新しい曲に効く |
| `touchPaintsAtOnce` | 空いた所を長押しすると、押した時点で描いた Clip がすぐ消え、undo が 2 回分残る |
| `touchKeepsOff` | つまみのドラッグが Esc や曲の差し替えで切れると、次の 1 回だけ長押しが効かない |
| `touchHalfBack` | つまみを持ったまま画面を回すと、フェーダーが消えたままドラッグが続き、undo が 2 回に分かれる |
| `touchEmptyStep` | 開いているフェーダーのつまみのドラッグを取り消すと、何もしない undo が 1 回残る |

585c0ec8 の「描いて音も鳴らす」は、モデルでは「2 本目が来たときに 1 本目の操作が始まっている」こととして見る。

長押しは、空いた場所では描いた Clip を消すので、undo は 2 回分残る（直していない。`oneStep` は長押しで区切る）。

### C++ へのリプレイ

`tests/traces/touch/` のトレースを、`carve-sync-tests` の「Quint traces of fingers replay on the app's own playlist」（`tests/TouchTraceReplay.cpp`）が本物の Playlist で再生し、各ステップで Clip、音量、undo の数、出ているフェーダー、長押しが効くかを比べる。1 本目の指は JUCE の配送を通す（指の下の部品が消えたときの振る舞いがそこで決まるため）。デスクトップの JUCE は入力元を 1 つしか持たないので、2 本目はテストが配る。

ピアノロールと Flipbook のキャンバスはモデルに入れていない（ピアノロールは同じ `TwoFingerScroll` を使い、`tests/TwoFingerTests.cpp` で確かめる）。

```sh
python3 scripts/quint-traces.py --spec touch   # 24 本 × 30 ステップと名前付きの手順、seed 7
```

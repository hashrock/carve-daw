---
name: verify-document-spec
description: Carve DAW の「保存・編集・undo」(Generator 1 つ分) を Quint のモデル spec/document.qnt と、そのトレースを実物の C++ で再生するテストで確かめる。Generator::setInternalState / replaceInstrument、captureLivePluginState、dropStaleInstrumentStates、isSameDocument、MainComponent の undo・保存・未保存の判定 (「*」) を変えるとき、または undo の後につまみの値が戻らない、保存して開き直すと違う、などのバグを疑うときに使う。
---

# verify-document-spec: 保存・編集・undo の検証

## 何を約束しているか

- **性質**: 保存して開き直すと、画面と同じものが出る。undo・redo・楽器の差し替えで楽器が戻るとき、最後に触っていたつまみの値で戻る。「*」(未保存の印) は、開き直したときに違うものが出るときにだけ付く。
- **破れたときの害**: ユーザーの音作りが黙って消える (保存したのに初期値で開く、undo でつまみが戻る)。または、保存しても「*」が消えない、あるいは変更したのに「*」が付かず、保存しないまま閉じてしまう。

`spec/document.qnt` の `holds` は、6 つの不変条件をまとめたもの。

| 名前 | 内容 |
|---|---|
| `historyIntact` | undo/redo が、記録したのと違う子ノードを取り除かない |
| `oneHolderPerType` | Instrument の状態は plugin type ごとに 1 つ |
| `saveReloadsAsSeen` | 保存した直後に開き直すと、画面と同じものが出る |
| `noFalseUnsaved` | 開き直しても画面と同じなら「*」は出ない |
| `noMissedUnsaved` | 「*」が出ていないなら、開き直しても画面と同じ |
| `knobsKept` | undo・redo・replace で Instrument が戻るとき、最後に触っていたつまみの値で戻る |

## 道具と、そう選んだ理由

検証は 2 段になっている。

1. **Quint のモデル** (`spec/document.qnt`、Quint 0.35、`mise.toml` で固定)。問いは「操作をどんな順で並べても、性質が破れないか」で、これはモデル検査が向く。このリポジトリには Quint の仕組みがすでにあり、CI と `./run.sh --check` で回っている。
2. **C++ でのトレース再生** (`tests/QuintTraceReplay.cpp`、`carve-sync-tests "[quint]"`)。モデルから作ったトレース 16 本 (各 24 ステップ) の操作を、本物の `Song`・`juce::UndoManager`・tracktion の `Edit` に順に行い、各ステップでモデルの状態と比べる。これがモデルとコードをつなぐ。コードを壊すと、ここで落ちる。

## 実行

```sh
.claude/skills/verify-document-spec/check.sh           # モデル + C++ 再生 + 同期コミットからの差分 (ビルド済みなら 30 秒ほど)
.claude/skills/verify-document-spec/check.sh --model   # モデルだけ (数秒。エンジンのビルドなし)
```

中身は次のコマンドと同じ。

```sh
scripts/check-specs.sh spec/document.qnt   # typecheck、current が holds を満たす、legacy が knobsKept と saveReloadsAsSeen を破る
./run.sh --sync-test "[quint]"             # トレースを C++ で再生
```

## 変更がこの検証にかかわるか

下の「カバー範囲」の関数を変えたら、`check.sh` を実行する。`check.sh` の 3 段目は、同期コミット以降にカバー範囲のファイルが変わったかを表示する。ファイルが変わっても、その関数が変わっていなければ関係ない。差分を見て判断する。

## 結果の読み方

- **モデルの `run` が失敗した (`current` で `holds` が破れた)**: モデルを変えたときにだけ起きる。`quint run spec/document.qnt --main=current --invariant=holds --max-steps=20 --max-samples=50000 --verbosity=3` で反例を出し、手順を、コードの言葉 (replace、つまみを回す、undo、保存、開き直す) で並べ直して報告する。
- **モデルの `violates` が「違反が見つからない」で失敗した**: モデルが昔のバグを見つけられなくなった。モデルを弱めてしまった変更を探す。`legacy` を直してはいけない。
- **C++ 再生が失敗した**: 出力の `with messages:` に `<トレース>.itf.json, state N after <操作>` と、比べた対象 (`the song`、`the file`、`the saved copy`、`holder i`) が出る。読み方は 2 通りある。
  - **コードのバグ**: コードの変更が、モデルの決めた振る舞いを変えた。例: `holders.size() 1 == 2` (`the song`、`after save`) は、保存のキャプチャが Instrument の状態を 1 つ消したということ (setInternalState が先頭の状態を抜いて末尾に足す、754e660 より前の書き方に戻すと、こうなる)。
  - **意図した変更**: モデルの方を直す。次の節を見る。
  - どちらか決められないときは、その操作列をアプリで手で再現できるかを考え、ユーザーに聞く。性質を弱めたりモデルを緩めたりして通してはいけない。プロダクトのコードも、頼まれない限り直さない。

## 振る舞いを意図して変えたとき

1. `spec/document.qnt` を、新しいコードに合わせて直す。冒頭の「Where each piece comes from」の対応も直す。
2. `scripts/check-specs.sh spec/document.qnt` を通す。
3. `python3 scripts/quint-traces.py` でトレースを作り直す (16 本 × 24 ステップ、seed 7。同じ仕様からは同じファイルができる)。`tests/traces/document/` の差分もコミットする。
4. `./run.sh --sync-test "[quint]"` を通す。
5. `tests/QuintTraceReplay.cpp` の `apply` が真似している MainComponent / GeneratorController の手順 (下の「再生が真似しているところ」) も、新しいコードと読み比べる。
6. 下の SYNC 行を、確かめたコミットに進める。モデルとコードが一致することを、そのコミットで確かめた後にだけ進める。

## カバー範囲

C++ 再生が実物を呼ぶ関数。ここを壊すと `check.sh` が落ちる。

| ファイル | 関数 |
|---|---|
| `src/model/SongModel.cpp` | `Generator::replaceInstrument`、`setInternalState`、`getInternalState (type)`、`dropInternalStatesOtherThan`、`isSameDocument`、`Song::fromXml`、`toXmlString` |
| `src/sync/EditSync.cpp` | `captureLivePluginState`、`dropStaleInstrumentStates`、`syncSongToEdit` |
| `src/sync/InstrumentSync.cpp` | `ensureInternalInstrument` (型ごとの保存済み状態から楽器を作る) |

再生が**真似している**ところ。テストは同じ手順をテスト自身の中で書いていて、このコードは呼ばない。ここを壊しても `check.sh` は落ちない。変えたら、`tests/QuintTraceReplay.cpp` の `apply` と `captured` を手で読み比べる。

| ファイル | 関数 | 再生のどこが真似しているか |
|---|---|---|
| `src/app/MainComponent.cpp` | `undoOrRedo` (undo・redo の前にキャプチャする。#153) | `apply` の `undo` / `redo` |
| `src/app/MainComponent.cpp` | `capturedDocument`、`markSaved`、`refreshUnsavedChanges`、`writeSongTo` | `captured()`、`apply` の `save` |
| `src/app/MainComponent.cpp` | `loadSong` (履歴を消し、使わない状態を落とす) | `apply` の `load` |
| `src/app/GeneratorController.cpp` | `replaceInstrument` (差し替えの前にキャプチャする) | `apply` の `replace` |

モデルとトレース: `spec/document.qnt`、`tests/traces/document/*.itf.json`、`scripts/quint-traces.py`。

SYNC: 578fe9452f5d98a403c42c25e5b3f11d9d062034 (2026-12-13。モデルの check と C++ 再生が通り、壊したコードを 2 つとも見つけることを確かめた)

## 範囲と限界

- **探索の範囲**: Quint のシミュレータでランダムに探索する。全部の場合を網羅する検査ではない。CI の設定は 20 ステップ × 5 万本。`spec/README.md` の記録では 20 ステップ × 20 万本で違反なし。`quint verify` (Apalache) は使えない。長さの変わるリストを `range(0, length)` で回しているため。
- **C++ 再生の範囲**: 固定のトレース 16 本 × 24 ステップ (400 状態)。モデルが通る道のうち、この 16 本にない道でコードがモデルと違っても見つからない。
- **モデルにないもの**: 複数の Generator とその複製・並べ替え、エフェクトとマスタリング、外部プラグインの状態、solo、sync の遅れ (モデルでは毎回すぐに追いつく)、Generator の type 以外の編集 (`other` という整数ひとつで代表させている)。
- **MainComponent の手順**は上のとおり、真似しているだけで実物は呼ばない。
- **ほかの仕様**: `spec/` には editsync・notes・utau・midiimport のモデルもある。こちらはコードとトレースでつながっておらず、コードを読んで対応を確かめるしかない (`spec/README.md`)。`./run.sh --check` が回すのはモデル側の検査だけ。

## 壊して確かめた記録 (2026-12-13)

| 壊したもの | どこで落ちたか |
|---|---|
| `Generator::setInternalState` を 754e660 より前の書き方に戻す (先頭の INSTRUMENT を履歴なしで抜き、末尾に足す) | `01.itf.json, state 2 after save`、`the song`: `holders.size() 1 == 2` |
| `sync::dropStaleInstrumentStates` を何もしないようにする (#151 の逆) | `00.itf.json, state 6 after save`、`the saved copy`: `holders.size() 1 == 0`。510 件の比較が失敗 |

どちらも元に戻した後、`check.sh` は通った。
